#include "navigation_bake.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/Rules.hpp"
#include "../kernel/TwoDACache.hpp"
#include "../log.hpp"
#include "../objects/Area.hpp"
#include "../objects/Door.hpp"
#include "../objects/Module.hpp"
#include "../resources/ResourceManager.hpp"
#include "../util/BatchWorkerPool.hpp"
#include "sim_navigation.hpp"

#include <fmt/core.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <limits>
#include <mutex>
#include <numeric>
#include <optional>
#include <thread>

#ifndef ROLLNW_OS_WINDOWS
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nw::server {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

// Native, little-endian local build output. Bump for any change to rasterization,
// door projection, or the byte protocol. Field-only records have no padding.
static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(glm::vec3) == 12 && sizeof(NavigationClearance) == 8);
constexpr uint32_t format_version = 2;
constexpr size_t max_asset_bytes = 1u << 30;
constexpr nav::NavTileBuildConfig settings{.erosion_cells = 1};

using Inputs = AreaNavigationInputs;

struct DoorOutput {
    glm::vec3 bounds_min;
    glm::vec3 bounds_max;
    std::array<glm::vec3, 2> approach;
    uint32_t valid;
};
static_assert(sizeof(Inputs::Door) == 40 && sizeof(DoorOutput) == 52);

template <typename T>
void append(std::string& bytes, const T& value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    bytes.append(reinterpret_cast<const char*>(&value), sizeof(T));
}

template <typename T>
bool append_rows(std::string& bytes, const Vector<T>& rows)
{
    static_assert(std::is_trivially_copyable_v<T>);
    if (rows.size() > UINT32_MAX || rows.size() > max_asset_bytes / sizeof(T)) { return false; }
    append(bytes, static_cast<uint32_t>(rows.size()));
    if (!rows.empty()) {
        bytes.append(reinterpret_cast<const char*>(rows.data()), rows.size() * sizeof(T));
    }
    return bytes.size() <= max_asset_bytes;
}

template <typename T>
bool read_rows(std::string_view& bytes, Vector<T>& rows)
{
    static_assert(std::is_trivially_copyable_v<T>);
    uint32_t count;
    if (bytes.size() < sizeof(count)) { return false; }
    std::memcpy(&count, bytes.data(), sizeof(count));
    bytes.remove_prefix(sizeof(count));
    if (count > bytes.size() / sizeof(T)) { return false; }
    rows.resize(count);
    if (count) { std::memcpy(rows.data(), bytes.data(), count * sizeof(T)); }
    bytes.remove_prefix(count * sizeof(T));
    return true;
}

bool append_header(const Area& area, std::string& bytes)
{
    const auto& limits = kernel::rules().navigation_clearances;
    if (limits.empty() || limits.size() > UINT16_MAX) { return false; }
    bytes.assign("RNAV");
    append(bytes, format_version);
    append(bytes, nav::nav_tile_payload_version());
    append(bytes, nav::nav_tile_size);
    append(bytes, settings.cell_size);
    append(bytes, settings.cell_height);
    append(bytes, settings.agent_max_climb);
    append(bytes, settings.max_simplification_error);
    append(bytes, settings.max_edge_length);
    append(bytes, settings.detail_sample_distance);
    append(bytes, settings.detail_sample_max_error);
    append(bytes, settings.verts_per_polygon);
    append(bytes, static_cast<uint32_t>(area.width));
    append(bytes, static_cast<uint32_t>(area.height));
    return append_rows(bytes, limits);
}

// Use only effective material bits. Unused surfacemat rows, render materials,
// lighting, scripts, actors and object handles do not affect this input.
bool gather_inputs(const Area& area, Inputs& in, bool require_complete)
{
    if (area.width < 0 || area.height < 0
        || uint64_t(area.width) * area.height != area.tiles.size()) { return false; }
    if (area.tiles.empty()) { return true; }
    auto& resources = kernel::resman();
    nav::NavGeometry geometry;
    // The cache key and Recast consume triangles only. Welding edges sorts three rows per triangle.
    const auto tiles = nav::build_area_tile_nav_geometry(area, resources, geometry, /*build_adjacency=*/false);
    if (!geometry.valid() || tiles.rejected_tile_count) { return false; }
    if (tiles.missing_tile_count) {
        // Legacy tilesets can include padding rows with no WOK or model.
        // Keep the gap unwalkable. Never invent a floor or accept an entirely
        // unresolved area, and keep editor placement strict about missing data.
        LOG_F(WARNING, "[navigation] '{}' has {} tile(s) with no walkmesh or model",
            area.resref.view(), tiles.missing_tile_count);
        if (require_complete || !geometry.triangle_count()) { return false; }
    }
    if (!geometry.triangle_count()) { return true; }
    auto& s = in.source;
    s.width = area.width;
    s.height = area.height;
    s.surface_vertices = std::move(geometry.vertices);
    s.surface_indices = std::move(geometry.indices);
    s.surface_ids = std::move(geometry.surface);
    nav::NavObjectObstacleSnapshot obstacles;
    const auto objects = nav::build_area_object_nav_obstacles(area, resources, obstacles);
    // Missing PWK/DWK means no authored obstacle. Placement must still reject
    // malformed walkmeshes and missing visuals before consulting a bake.
    if (require_complete) {
        const auto incomplete = [](const nav::NavGeometryAppendStats& stats) {
            return stats.rejected_input_count || stats.rejected_mesh_count || stats.dropped_triangle_count;
        };
        if (objects.missing_visual_count || objects.rejected_object_count
            || incomplete(tiles.append) || incomplete(objects.append)) { return false; }
    }
    if (!obstacles.geometry.valid() || obstacles.active.size() > UINT32_MAX) { return false; }
    s.obstacle_vertices = std::move(obstacles.geometry.vertices);
    s.obstacle_indices = std::move(obstacles.geometry.indices);
    s.obstacle_surface_ids = std::move(obstacles.geometry.surface);
    s.obstacle_owner = std::move(obstacles.geometry.owner);
    in.active = std::move(obstacles.active);
    s.obstacle_state_count = static_cast<uint32_t>(in.active.size());

    const auto* table = kernel::twodas().get("surfacemat");
    Vector<uint8_t> walkable;
    if (!table || !nav::build_nav_surface_walkability(*table, walkable).walkable_count) { return false; }
    for (auto* ids : {&s.surface_ids, &s.obstacle_surface_ids}) {
        for (auto& id : *ids) { id = id < walkable.size() && walkable[id] ? 1u : 0u; }
    }
    s.surface_walkable = {0, 1};

    size_t index = 0;
    for (const auto& door : obstacles.doors) {
        while (index < area.doors.size() && (!area.doors[index] || area.doors[index]->handle() != door.door)) { ++index; }
        if (index >= area.doors.size() || index > UINT32_MAX || uint64_t{door.closed_obstacle_state} + 2 >= in.active.size()
            || door.open1_obstacle_state != door.closed_obstacle_state + 1
            || door.open2_obstacle_state != door.closed_obstacle_state + 2) { return false; }
        in.doors.push_back({door.position, door.normal, door.closed_half_depth, door.closed_half_width,
            static_cast<uint32_t>(index++), door.closed_obstacle_state});
    }
    return true;
}

bool append_inputs(const Inputs& in, std::string& bytes)
{
    const auto& s = in.source;
    return append_rows(bytes, s.surface_vertices) && append_rows(bytes, s.surface_indices)
        && append_rows(bytes, s.surface_ids) && append_rows(bytes, s.obstacle_vertices)
        && append_rows(bytes, s.obstacle_indices) && append_rows(bytes, s.obstacle_surface_ids)
        && append_rows(bytes, s.obstacle_owner) && append_rows(bytes, in.active)
        && append_rows(bytes, in.doors);
}

bool read_inputs(std::string_view& bytes, Inputs& in)
{
    auto& s = in.source;
    if (!read_rows(bytes, s.surface_vertices) || !read_rows(bytes, s.surface_indices)
        || !read_rows(bytes, s.surface_ids) || !read_rows(bytes, s.obstacle_vertices)
        || !read_rows(bytes, s.obstacle_indices) || !read_rows(bytes, s.obstacle_surface_ids)
        || !read_rows(bytes, s.obstacle_owner) || !read_rows(bytes, in.active)
        || !read_rows(bytes, in.doors)) { return false; }
    s.obstacle_state_count = static_cast<uint32_t>(in.active.size());
    s.surface_walkable = {0, 1};
    return s.surface_indices.size() == 3 * s.surface_ids.size()
        && s.obstacle_indices.size() == 3 * s.obstacle_surface_ids.size();
}

bool project_doors(const Inputs& in, const NavigationClearance& limit, Vector<DoorOutput>& output)
{
    if (in.doors.empty()) { return true; }
    auto config = settings;
    if (!nav::configure_clearance(config, limit)) { return false; }
    auto active = in.active;
    Vector<nav::NavAgentRegistrationInput> points;
    Vector<uint32_t> closed_to_door(active.size(), UINT32_MAX);
    output.resize(in.doors.size());
    for (size_t i = 0; i < in.doors.size(); ++i) {
        const auto& door = in.doors[i];
        closed_to_door[door.closed] = static_cast<uint32_t>(i);
        active[door.closed] = 1;
        active[door.closed + 1] = active[door.closed + 2] = 0;
        const float offset = std::max(door.depth, 0.25f) + (config.erosion_cells + 1) * config.cell_size;
        points.push_back({door.position + door.normal * offset});
        points.push_back({door.position - door.normal * offset});
        output[i].bounds_min = glm::vec3{std::numeric_limits<float>::infinity()};
        output[i].bounds_max = -output[i].bounds_min;
    }
    const auto& s = in.source;
    for (size_t t = 0; t < s.obstacle_owner.size(); ++t) {
        if (s.obstacle_owner[t] >= closed_to_door.size()) { return false; }
        const auto idx = closed_to_door[s.obstacle_owner[t]];
        if (idx == UINT32_MAX) { continue; }
        for (size_t k = 0; k < 3; ++k) {
            const auto vertex = s.obstacle_indices[t * 3 + k];
            if (vertex >= s.obstacle_vertices.size()) { return false; }
            output[idx].bounds_min = glm::min(output[idx].bounds_min, s.obstacle_vertices[vertex]);
            output[idx].bounds_max = glm::max(output[idx].bounds_max, s.obstacle_vertices[vertex]);
        }
    }
    nav::NavWorldState projection;
    nav::NavTiledWorldBuildStats stats;
    if (nav::build_tiled_nav_world(s, active, config, projection, stats) != nav::NavStatus::ok) { return false; }
    Vector<nav::NavAgentRegistrationResult> projected(points.size());
    nav::register_nav_agents(projection, points, projected);
    for (size_t i = 0; i < output.size(); ++i) {
        auto& row = output[i];
        if (!std::isfinite(row.bounds_min.x)) {
            const float half = std::max(in.doors[i].depth, 0.5f);
            row.bounds_min = in.doors[i].position - glm::vec3{half, half, 0.5f};
            row.bounds_max = in.doors[i].position + glm::vec3{half, half, 2.5f};
        }
        row.valid = 0;
        for (unsigned side = 0; side < 2; ++side) {
            const auto& p = projected[2 * i + side];
            const bool valid = p.status == nav::NavStatus::ok || p.status == nav::NavStatus::clamped;
            row.approach[side] = valid ? p.position : glm::vec3{0};
            if (valid) { row.valid |= 1u << side; }
        }
    }
    return true;
}

void append_door_links(Inputs& in, const Vector<DoorOutput>& projected)
{
    for (uint32_t i = 0; i < projected.size(); ++i) {
        if (projected[i].valid != 3) { continue; }
        const auto& p = projected[i].approach;
        for (uint8_t side = 0; side < 2; ++side) {
            in.source.door_links.push_back({p[side], p[1 - side], 0.6f, i, side, in.doors[i].width});
        }
    }
}

bool append_surfaces(Inputs& in, std::span<const NavigationClearance> limits, std::string& bytes)
{
    Vector<DoorOutput> projected;
    if (!project_doors(in, limits.front(), projected) || !append_rows(bytes, projected)) { return false; }
    append_door_links(in, projected);
    for (const auto& limit : limits) {
        auto config = settings;
        if (!nav::configure_clearance(config, limit)
            || nav::bake_tiled_nav_world(in.source, in.active, config, bytes) != nav::NavStatus::ok
            || bytes.size() > max_asset_bytes - sizeof(ContentReceipt)) { return false; }
    }
    append(bytes, content_receipt(bytes));
    return true;
}

// Published files are immutable. A rebuild replaces the directory entry,
// so this read-only view pins one revision until all clearance jobs return.
struct NavigationFile {
    NavigationFile() = default;
    NavigationFile(const NavigationFile&) = delete;
    NavigationFile& operator=(const NavigationFile&) = delete;

    std::string_view bytes;
#ifdef ROLLNW_OS_WINDOWS
    std::string storage;

    bool open(const fs::path& path)
    {
        std::ifstream stream(path, std::ios::binary | std::ios::ate);
        const auto size = stream.tellg();
        if (size < static_cast<std::streamoff>(sizeof(ContentReceipt))
            || size > static_cast<std::streamoff>(max_asset_bytes)) { return false; }
        storage.resize(static_cast<size_t>(size));
        stream.seekg(0);
        if (!stream.read(storage.data(), static_cast<std::streamsize>(size))) { return false; }
        bytes = storage;
        return true;
    }
#else
    ~NavigationFile()
    {
        if (!bytes.empty()) { ::munmap(const_cast<char*>(bytes.data()), bytes.size()); }
    }

    bool open(const fs::path& path)
    {
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) { return false; }
        struct stat info {};
        void* data = MAP_FAILED;
        if (::fstat(fd, &info) == 0 && S_ISREG(info.st_mode)
            && info.st_size >= static_cast<off_t>(sizeof(ContentReceipt))
            && info.st_size <= static_cast<off_t>(max_asset_bytes)) {
            data = ::mmap(nullptr, static_cast<size_t>(info.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
        }
        ::close(fd);
        if (data == MAP_FAILED) { return false; }
        bytes = {static_cast<const char*>(data), static_cast<size_t>(info.st_size)};
        return true;
    }
#endif
};

bool verify(std::string_view bytes, ContentReceipt& receipt)
{
    static_assert(sizeof(ContentReceipt) == 24);
    if (bytes.size() < sizeof(receipt)) { return false; }
    bytes.remove_suffix(sizeof(receipt));
    std::memcpy(&receipt, bytes.data() + bytes.size(), sizeof(receipt));
    return content_receipt(bytes) == receipt;
}

bool publish(const fs::path& path, std::string_view bytes)
{
    auto temp = path;
    temp += fmt::format(".{}.tmp", Clock::now().time_since_epoch().count());
    std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
    if (!stream) { return false; }
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.close();
    std::error_code ec;
    if (stream) {
        fs::rename(temp, path, ec);
        if (!ec) { return true; }
    }
    fs::remove(temp, ec);
    return false;
}

fs::path area_filename(const Area& area)
{
    std::string name{"area-"};
    for (unsigned char c : area.resref.view()) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') {
            name += static_cast<char>(c);
        } else {
            name += fmt::format("%{:02x}", c);
        }
    }
    return name + ".rnav";
}
} // namespace

bool gather_placement_inputs(const Area& area, AreaNavigationInputs& inputs)
{
    inputs = {};
    return gather_inputs(area, inputs, true) && !inputs.source.surface_indices.empty();
}

bool load_placement_surfaces(const Area& area, const fs::path& project,
    AreaNavigationInputs& inputs, Vector<nav::NavWorldState>& surfaces)
{
    if (project.empty() || !inputs.source.door_links.empty() || !surfaces.empty()) { return false; }
    NavigationFile file;
    if (!file.open(project / ".rollnw" / "cache" / "navigation" / area_filename(area))) { return false; }
    std::string prefix;
    ContentReceipt receipt;
    if (!append_header(area, prefix) || !append_inputs(inputs, prefix)
        || !file.bytes.starts_with(prefix) || file.bytes.size() < prefix.size() + sizeof(receipt)
        || !verify(file.bytes, receipt)) { return false; }

    // The live inputs already own the geometry. Consume only the projected
    // links and the prelinked Detour payload from this pinned revision.
    auto bytes = file.bytes.substr(prefix.size());
    bytes.remove_suffix(sizeof(receipt));
    Vector<DoorOutput> projected;
    if (!read_rows(bytes, projected) || projected.size() != inputs.doors.size()
        || std::ranges::any_of(projected, [](const auto& door) { return door.valid > 3; })) { return false; }
    append_door_links(inputs, projected);
    if (nav::build_clearance_surfaces(inputs.source, inputs.active, settings,
            kernel::rules().navigation_clearances, surfaces, nullptr, &bytes)) { return true; }
    inputs.source.door_links.clear();
    return false;
}

bool bake_area_navigation(std::span<Area* const> areas, const std::filesystem::path& project,
    std::span<AreaNavAsset> assets, NavigationBakeStats& stats, std::string& diagnostic,
    const fs::path& progress_file)
{
    const auto started = Clock::now();
    stats = {};
    diagnostic.clear();
    if (areas.size() != assets.size()) {
        diagnostic = "Navigation area and output counts differ";
        return false;
    }
    const auto directory = project / ".rollnw" / "cache" / "navigation";
    if (!project.empty()) {
        std::error_code ec;
        fs::create_directories(directory, ec);
        if (ec) {
            diagnostic = "Cannot create navigation directory: " + ec.message();
            return false;
        }
    }
    // Report completed input rows, including cache hits and tileless areas.
    // Limit writes during warm startup and never touch the readiness file.
    auto next_report = started;
    auto next_log = started;
    auto report = [&] {
        const auto completed = stats.baked + stats.reused + stats.without_geometry;
        if (progress_file.empty() && areas.size() <= 1) { return; }
        const auto now = Clock::now();
        if (completed != areas.size() && now < next_report) { return; }
        next_report = now + std::chrono::milliseconds{250};
        if (now >= next_log || completed == areas.size()) {
            fmt::print(stderr, "[navigation] checked {}/{} areas, {} baked, {} reused\n",
                completed, areas.size(), stats.baked, stats.reused);
            next_log = now + std::chrono::seconds{2};
        }
        if (!progress_file.empty()) {
            publish(progress_file, fmt::format("{} {} {}\n", completed, areas.size(), stats.baked));
        }
    };

    // Only the owner resolves kernel resources and tests cache keys. Each
    // miss owns its geometry through the join, and each worker writes a
    // distinct output slot with the surfaces in profile order.
    struct Job {
        size_t index;
        Inputs inputs;
        std::string prefix;
        enum class Status { bake_failed,
            publish_failed,
            ready };
        Status status = Status::bake_failed;
        std::exception_ptr error{};
    };
    // Limit both row count and serialized input bytes. Scheduling more
    // than one row per worker lets small areas fill gaps between big grids.
    constexpr size_t prefix_budget = 32u << 20;
    constexpr size_t jobs_per_thread = 16;
    const size_t concurrency = std::clamp<size_t>(std::thread::hardware_concurrency(), 1, BatchWorkerPool::max_threads);
    std::optional<BatchWorkerPool> workers;
    std::vector<Job> jobs;
    size_t queued_bytes = 0;
    auto flush = [&] {
        if (jobs.empty()) { return true; }
        const std::span<const NavigationClearance> limits = kernel::rules().navigation_clearances;
        std::array<size_t, jobs_per_thread * BatchWorkerPool::max_threads> order;
        std::iota(order.begin(), order.begin() + jobs.size(), size_t{0});
        // Start the largest grids first. Leave diagnostics in authored order.
        std::sort(order.begin(), order.begin() + jobs.size(), [&](size_t a, size_t b) {
            const auto& x = jobs[a].inputs.source;
            const auto& y = jobs[b].inputs.source;
            return uint64_t{x.width} * x.height > uint64_t{y.width} * y.height;
        });
        std::mutex progress;
        auto bake = [&](size_t row) noexcept {
            auto& job = jobs[order[row]];
            auto& asset = assets[job.index];
            try {
                auto bytes = std::move(job.prefix);
                if (!append_surfaces(job.inputs, limits, bytes)) { return; }
                if (!asset.path.empty() && !publish(asset.path, bytes)) {
                    job.status = Job::Status::publish_failed;
                    return;
                }
                const size_t size = bytes.size();
                std::memcpy(&asset.receipt, bytes.data() + size - sizeof(ContentReceipt), sizeof(ContentReceipt));
                if (asset.path.empty()) { asset.bytes = std::move(bytes); }
                job.status = Job::Status::ready;

                // Count published files as they finish, including while a
                // slower area is still baking. Only the counters and report
                // file are shared across jobs.
                std::lock_guard lock(progress);
                ++stats.baked;
                stats.bytes += size;
                report();
            } catch (...) {
                job.error = std::current_exception();
            }
        };
        if (jobs.size() == 1) {
            bake(0);
        } else {
            const auto count = std::min(jobs.size(), concurrency);
            if (!workers || workers->thread_count() < count) { workers.emplace(count, "nav-bake"); }
            workers->run_batches(jobs.size(), [](void* ctx, size_t i) noexcept { (*static_cast<decltype(bake)*>(ctx))(i); }, &bake);
        }
        for (const auto& job : jobs) {
            if (job.error) { std::rethrow_exception(job.error); }
            if (job.status == Job::Status::ready) { continue; }
            const auto name = areas[job.index]->resref.view();
            diagnostic = job.status == Job::Status::publish_failed
                ? fmt::format("Cannot publish navigation for '{}' to '{}'", name, assets[job.index].path.string())
                : fmt::format("Navigation bake failed for '{}'", name);
            return false;
        }
        jobs.clear();
        queued_bytes = 0;
        return true;
    };

    report();
    std::string bytes;
    for (size_t i = 0; i < areas.size(); ++i) {
        auto& asset = assets[i];
        asset = {};
        if (!areas[i]) {
            diagnostic = fmt::format("Missing module area at index {}", i);
            break;
        }
        const auto& area = *areas[i];
        const auto gather = Clock::now();
        Inputs in;
        if (!gather_inputs(area, in, false)) {
            diagnostic = fmt::format("Invalid navigation geometry in '{}'", area.resref.view());
            break;
        }
        stats.gather_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - gather).count();
        if (in.source.surface_indices.empty()) {
            ++stats.without_geometry;
            report();
            continue;
        }
        if (!append_header(area, bytes) || !append_inputs(in, bytes)) {
            diagnostic = fmt::format("Invalid navigation inputs for '{}'", area.resref.view());
            break;
        }
        // The input prefix is the key. Compare it byte-for-byte before any
        // door projection or rasterization, including for shared dependencies.
        if (!project.empty()) {
            asset.path = directory / area_filename(area);
            NavigationFile previous;
            if (previous.open(asset.path) && previous.bytes.starts_with(bytes)
                && verify(previous.bytes, asset.receipt)) {
                ++stats.reused;
                stats.bytes += previous.bytes.size();
                report();
                continue;
            }
        }
        // An oversized row runs alone. A warm build starts no threads.
        if (queued_bytes + bytes.size() > prefix_budget && !flush()) { return false; }
        queued_bytes += bytes.size();
        jobs.push_back({i, std::move(in), std::move(bytes)});
        if ((jobs.size() == concurrency * jobs_per_thread || queued_bytes >= prefix_budget)
            && !flush()) { return false; }
    }
    // Finish valid rows preceding a bad input, as in a serial build.
    if (!flush() || !diagnostic.empty()) { return false; }
    stats.total_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - started).count();
    return true;
}

bool build_module_navigation(Module& module, const std::filesystem::path& project,
    std::vector<AreaNavAsset>& assets, NavigationBakeStats& stats, std::string& diagnostic,
    const fs::path& progress_file)
{
    if ((!module.instantiated_ && !module.instantiate()) || !module.area_count()) {
        diagnostic = "Cannot instantiate module areas for navigation";
        return false;
    }
    std::vector<Area*> areas(module.area_count());
    for (size_t i = 0; i < areas.size(); ++i) { areas[i] = module.get_area(i); }
    assets.resize(areas.size());
    return bake_area_navigation(areas, project, assets, stats, diagnostic, progress_file);
}

bool load_area_navigation(const Area& area, const AreaNavAsset& asset,
    AreaNavigationState& output, nav::NavTiledWorldBuildStats* first_stats)
{
    NavigationFile file;
    if (!asset.path.empty() && !file.open(asset.path)) { return false; }
    std::string_view bytes = asset.path.empty() ? std::string_view{asset.bytes} : file.bytes;
    ContentReceipt receipt;
    std::string header;
    if (!verify(bytes, receipt) || receipt != asset.receipt
        || !append_header(area, header) || !bytes.starts_with(header)) { return false; }
    bytes.remove_suffix(sizeof(receipt));
    bytes.remove_prefix(header.size());
    Inputs in;
    in.source.width = area.width;
    in.source.height = area.height;
    Vector<DoorOutput> projected;
    if (!read_inputs(bytes, in) || !read_rows(bytes, projected) || projected.size() != in.doors.size()) { return false; }
    Vector<AreaNavDoorSpec> specs;
    specs.reserve(in.doors.size());
    for (size_t i = 0; i < in.doors.size(); ++i) {
        const auto& d = in.doors[i];
        const auto& p = projected[i];
        if (d.area_index >= area.doors.size() || !area.doors[d.area_index]
            || uint64_t{d.closed} + 2 >= in.active.size() || p.valid > 3
            || in.active[d.closed] + in.active[d.closed + 1] + in.active[d.closed + 2] != 1) { return false; }
        specs.push_back({
            .door = area.doors[d.area_index]->handle(),
            .position = d.position,
            .normal = d.normal,
            .bounds_min = p.bounds_min,
            .bounds_max = p.bounds_max,
            .approach_positions = p.approach,
            .approach_valid = {static_cast<uint8_t>(p.valid & 1), static_cast<uint8_t>(p.valid >> 1)},
            .closed_obstacle_state = d.closed,
            .open1_obstacle_state = d.closed + 1,
            .open2_obstacle_state = d.closed + 2,
            .initial_state = static_cast<nav::NavDoorState>(in.active[d.closed + 1] + 2 * in.active[d.closed + 2]),
        });
    }
    append_door_links(in, projected);
    return initialize_area_navigation(output, std::move(in.source), std::move(in.active),
        settings, specs, kernel::rules().navigation_clearances.front().radius, first_stats, &bytes);
}

} // namespace nw::server
