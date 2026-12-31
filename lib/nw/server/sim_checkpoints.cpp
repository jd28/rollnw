#include "sim_checkpoints.hpp"

#include "../objects/scale.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/AreaSpatialIndex.hpp"
#include "../objects/LocalData.hpp"
#include "../objects/ObjectBase.hpp"
#include "../objects/ObjectComponentSystem.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/scale.hpp"
#include "../util/platform.hpp"

#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>
#include <fmt/core.h>
#include <xxhash/xxh3.h>

#include <algorithm>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <system_error>
#include <tuple>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nw::server {
namespace {

constexpr size_t rnlc_header_bytes = 20;
constexpr char rnlc_magic[4] = {'R', 'N', 'L', 'C'};

bool finite_vec3(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool valid_door_state(uint8_t raw) noexcept
{
    return raw <= static_cast<uint8_t>(nav::NavDoorState::open2);
}

bool valid_local_type(uint8_t raw) noexcept
{
    return raw == static_cast<uint8_t>(LiveCheckpointLocalType::integer)
        || raw == static_cast<uint8_t>(LiveCheckpointLocalType::floating)
        || raw == static_cast<uint8_t>(LiveCheckpointLocalType::string);
}

uint64_t elapsed_ns(std::chrono::steady_clock::time_point start,
    std::chrono::steady_clock::time_point end) noexcept
{
    if (end <= start) {
        return 0;
    }
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
}

void write_u8(std::string& out, uint8_t value)
{
    out.push_back(static_cast<char>(value));
}

void write_u16(std::string& out, uint16_t value)
{
    out.push_back(static_cast<char>(value & 0xFFu));
    out.push_back(static_cast<char>((value >> 8) & 0xFFu));
}

void write_u32(std::string& out, uint32_t value)
{
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFu));
    }
}

void write_i32(std::string& out, int32_t value)
{
    write_u32(out, std::bit_cast<uint32_t>(value));
}

void write_u64(std::string& out, uint64_t value)
{
    for (int shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFu));
    }
}

void write_f32(std::string& out, float value)
{
    write_u32(out, std::bit_cast<uint32_t>(value));
}

bool check_payload_budget(const std::string& payload, size_t additional, std::string& error)
{
    if (additional > live_checkpoint_max_payload_bytes
        || payload.size() > live_checkpoint_max_payload_bytes - additional) {
        error = "live checkpoint payload exceeds maximum byte limit";
        return false;
    }
    return true;
}

bool write_string_u16(std::string& payload, std::string_view value, uint32_t max_len, std::string& error)
{
    if (value.size() > max_len || value.size() > UINT16_MAX) {
        error = "live checkpoint string exceeds length cap";
        return false;
    }
    if (!check_payload_budget(payload, 2u + value.size(), error)) {
        return false;
    }
    write_u16(payload, static_cast<uint16_t>(value.size()));
    payload.append(value.data(), value.size());
    return true;
}

bool write_string_u32(std::string& payload, std::string_view value, uint32_t max_len, std::string& error)
{
    if (value.size() > max_len) {
        error = "live checkpoint string exceeds length cap";
        return false;
    }
    if (!check_payload_budget(payload, 4u + value.size(), error)) {
        return false;
    }
    write_u32(payload, static_cast<uint32_t>(value.size()));
    payload.append(value.data(), value.size());
    return true;
}

struct Reader {
    std::string_view data;
    size_t pos = 0;

    bool read_bytes(char* dst, size_t n) noexcept
    {
        if (n > data.size() - pos) {
            return false;
        }
        std::memcpy(dst, data.data() + pos, n);
        pos += n;
        return true;
    }

    bool read_u8(uint8_t& out) noexcept
    {
        if (pos >= data.size()) {
            return false;
        }
        out = static_cast<uint8_t>(data[pos++]);
        return true;
    }

    bool read_u16(uint16_t& out) noexcept
    {
        if (2u > data.size() - pos) {
            return false;
        }
        const auto b0 = static_cast<uint16_t>(static_cast<uint8_t>(data[pos]));
        const auto b1 = static_cast<uint16_t>(static_cast<uint8_t>(data[pos + 1]));
        pos += 2;
        out = static_cast<uint16_t>(b0 | (b1 << 8));
        return true;
    }

    bool read_u32(uint32_t& out) noexcept
    {
        if (4u > data.size() - pos) {
            return false;
        }
        uint32_t v = 0;
        for (size_t i = 0; i < 4; ++i) {
            v |= static_cast<uint32_t>(static_cast<uint8_t>(data[pos + i])) << (i * 8u);
        }
        pos += 4;
        out = v;
        return true;
    }

    bool read_i32(int32_t& out) noexcept
    {
        uint32_t raw = 0;
        if (!read_u32(raw)) {
            return false;
        }
        out = std::bit_cast<int32_t>(raw);
        return true;
    }

    bool read_u64(uint64_t& out) noexcept
    {
        if (8u > data.size() - pos) {
            return false;
        }
        uint64_t v = 0;
        for (size_t i = 0; i < 8; ++i) {
            v |= static_cast<uint64_t>(static_cast<uint8_t>(data[pos + i])) << (i * 8u);
        }
        pos += 8;
        out = v;
        return true;
    }

    bool read_f32(float& out) noexcept
    {
        uint32_t raw = 0;
        if (!read_u32(raw)) {
            return false;
        }
        out = std::bit_cast<float>(raw);
        return true;
    }

    bool read_string_u16(std::string& out, uint32_t min_len, uint32_t max_len)
    {
        uint16_t len = 0;
        if (!read_u16(len) || len < min_len || len > max_len || len > data.size() - pos) {
            return false;
        }
        out.assign(data.data() + pos, len);
        pos += len;
        return true;
    }

    bool read_string_u32(std::string& out, uint32_t max_len)
    {
        uint32_t len = 0;
        if (!read_u32(len) || len > max_len || len > data.size() - pos) {
            return false;
        }
        out.assign(data.data() + pos, len);
        pos += len;
        return true;
    }
};

struct AreaKey {
    std::string template_resref;
    uint32_t occurrence = 0;

    bool operator==(const AreaKey&) const = default;
    template <typename H>
    friend H AbslHashValue(H h, const AreaKey& k)
    {
        return H::combine(std::move(h), k.template_resref, k.occurrence);
    }
};

bool valid_journal_row(const LiveCheckpointJournalRow& row)
{
    if (row.quest_tag.empty() || !row.objective.valid()) { return false; }
    if (row.objective.name.empty()) { return true; }
    if (row.quest_tag.size() > gameplay::journal_objective_limit || row.entry_id || row.xp_awarded
        || row.completed != (row.objective.outcome == gameplay::JournalOutcome::completed)) { return false; }
    return row.objective.scope == gameplay::JournalScope::actor
        || (row.area_template_resref.empty() && !row.area_occurrence && !row.actor_slot
            && row.actor_resref.empty() && row.actor_tag.empty());
}

struct CapturedActorIdentity {
    std::string area_template_resref;
    uint32_t area_occurrence = 0;
    uint32_t actor_slot = 0;
    std::string resref;
    std::string tag;
};

std::string system_error_message(int code, std::string_view action, const std::filesystem::path& path)
{
#ifdef _WIN32
    const std::error_code ec(code, std::system_category());
#else
    const std::error_code ec(code, std::generic_category());
#endif
    return fmt::format("{} '{}': {}", action, path_to_string(path), ec.message());
}

bool write_bytes_atomically(std::string_view bytes,
    const std::filesystem::path& target_path,
    uint64_t temp_seq,
    std::string& error)
{
    error.clear();
    if (target_path.empty()) {
        error = "checkpoint target path is empty";
        return false;
    }

    std::error_code ec;
    const auto target_status = std::filesystem::symlink_status(target_path, ec);
    if (!ec && std::filesystem::is_directory(target_status)) {
        error = fmt::format("checkpoint target '{}' is a directory", path_to_string(target_path));
        return false;
    }

    const auto parent = target_path.parent_path();
    if (!parent.empty()) {
        const auto parent_status = std::filesystem::status(parent, ec);
        if (ec || !std::filesystem::exists(parent_status)) {
            std::filesystem::create_directories(parent, ec);
            if (ec) {
                error = fmt::format("cannot create checkpoint directory '{}': {}",
                    path_to_string(parent), ec.message());
                return false;
            }
        } else if (!std::filesystem::is_directory(parent_status)) {
            error = fmt::format("checkpoint parent '{}' is not a directory", path_to_string(parent));
            return false;
        }
    }

    std::filesystem::path temp_path = target_path;
    temp_path += fmt::format(".tmp.{}", temp_seq);

    auto cleanup_temp = [&]() noexcept {
        std::error_code rm_ec;
        std::filesystem::remove(temp_path, rm_ec);
    };

#ifdef _WIN32
    const HANDLE handle = CreateFileW(temp_path.c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        error = system_error_message(static_cast<int>(GetLastError()), "create checkpoint temp file", temp_path);
        return false;
    }
    std::string_view remaining = bytes;
    while (!remaining.empty()) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining.size(), 1024u * 1024u));
        DWORD written = 0;
        if (!WriteFile(handle, remaining.data(), chunk, &written, nullptr) || written == 0) {
            const int err_code = static_cast<int>(GetLastError());
            CloseHandle(handle);
            cleanup_temp();
            error = system_error_message(err_code, "write checkpoint temp file", temp_path);
            return false;
        }
        remaining.remove_prefix(written);
    }
    if (!FlushFileBuffers(handle)) {
        const int err_code = static_cast<int>(GetLastError());
        CloseHandle(handle);
        cleanup_temp();
        error = system_error_message(err_code, "flush checkpoint temp file", temp_path);
        return false;
    }
    if (!CloseHandle(handle)) {
        const int err_code = static_cast<int>(GetLastError());
        cleanup_temp();
        error = system_error_message(err_code, "close checkpoint temp file", temp_path);
        return false;
    }
    if (!MoveFileExW(temp_path.c_str(), target_path.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const int err_code = static_cast<int>(GetLastError());
        cleanup_temp();
        error = system_error_message(err_code, "rename checkpoint file", target_path);
        return false;
    }
#else
    const int fd = ::open(temp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        error = system_error_message(errno, "create checkpoint temp file", temp_path);
        return false;
    }
    std::string_view remaining = bytes;
    while (!remaining.empty()) {
        const ssize_t written = ::write(fd, remaining.data(), remaining.size());
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written <= 0) {
            const int saved = errno;
            ::close(fd);
            cleanup_temp();
            error = system_error_message(saved, "write checkpoint temp file", temp_path);
            return false;
        }
        remaining.remove_prefix(static_cast<size_t>(written));
    }
    if (::fsync(fd) != 0) {
        const int saved = errno;
        ::close(fd);
        cleanup_temp();
        error = system_error_message(saved, "fsync checkpoint temp file", temp_path);
        return false;
    }
    if (::close(fd) != 0) {
        const int saved = errno;
        cleanup_temp();
        error = system_error_message(saved, "close checkpoint temp file", temp_path);
        return false;
    }
    if (::rename(temp_path.c_str(), target_path.c_str()) != 0) {
        const int saved = errno;
        cleanup_temp();
        error = system_error_message(saved, "rename checkpoint file", target_path);
        return false;
    }
    // Best-effort directory sync so rename metadata is durable on supporting filesystems.
    const auto dir_path = parent.empty() ? std::filesystem::path{"."} : parent;
    const int dir_fd = ::open(dir_path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir_fd >= 0) {
        (void)::fsync(dir_fd);
        ::close(dir_fd);
    }
#endif
    return true;
}

bool encode_and_write_checkpoint(const LiveCheckpointSnapshot& snapshot,
    const std::filesystem::path& target_path,
    uint64_t temp_seq,
    uint64_t& out_bytes_written,
    uint64_t& out_write_ns,
    std::string& error)
{
    out_bytes_written = 0;
    out_write_ns = 0;
    error.clear();

    const auto start = std::chrono::steady_clock::now();
    std::string encoded;
    if (!encode_live_checkpoints(std::span{&snapshot, 1}, std::span{&encoded, 1}, error)) {
        out_write_ns = elapsed_ns(start, std::chrono::steady_clock::now());
        return false;
    }
    if (!write_bytes_atomically(encoded, target_path, temp_seq, error)) {
        out_write_ns = elapsed_ns(start, std::chrono::steady_clock::now());
        return false;
    }
    out_bytes_written = encoded.size();
    out_write_ns = elapsed_ns(start, std::chrono::steady_clock::now());
    return true;
}

void checkpoint_writer_thread_main(LiveCheckpointWriter* writer)
{
    for (;;) {
        LiveCheckpointSnapshot snapshot;
        std::filesystem::path target_path;
        uint64_t seq = 0;
        {
            std::unique_lock<std::mutex> lock(writer->mutex);
            writer->cv.wait(lock, [&]() {
                return writer->has_pending || writer->stop_requested;
            });
            if (!writer->has_pending && writer->stop_requested) {
                break;
            }
            snapshot = std::move(writer->pending_snapshot);
            target_path = std::move(writer->pending_target);
            writer->pending_snapshot = {};
            writer->pending_target.clear();
            writer->has_pending = false;
            writer->working = true;
            seq = ++writer->temp_seq;
        }

        uint64_t bytes_written = 0;
        uint64_t write_ns = 0;
        std::string err;
        const bool ok = encode_and_write_checkpoint(snapshot, target_path, seq,
            bytes_written, write_ns, err);

        {
            std::lock_guard<std::mutex> lock(writer->mutex);
            writer->working = false;
            writer->stats.in_flight = writer->has_pending;
            writer->stats.last_write_ns = write_ns;
            if (ok) {
                ++writer->stats.completed_count;
                writer->stats.last_completed_tick = snapshot.current_tick;
                writer->stats.last_bytes_written = bytes_written;
                writer->stats.last_error.clear();
            } else {
                ++writer->stats.failed_count;
                writer->stats.last_error = std::move(err);
            }
        }
    }
}

} // namespace

LiveCheckpointWriter::~LiveCheckpointWriter()
{
    stop_live_checkpoint_writer(*this);
}

bool encode_live_checkpoints(std::span<const LiveCheckpointSnapshot> inputs,
    std::span<std::string> outputs, std::string& error)
{
    error.clear();
    if (inputs.size() != outputs.size()) {
        error = "live checkpoint encode batch size mismatch";
        return false;
    }

    std::vector<std::string> staged(inputs.size());
    for (size_t i = 0; i < inputs.size(); ++i) {
        const auto& snap = inputs[i];
        if (snap.ticks_per_second < sim_min_ticks_per_second
            || snap.ticks_per_second > sim_max_ticks_per_second) {
            error = "live checkpoint ticks_per_second out of range";
            return false;
        }
        DiceRng world_rng_check;
        if (!DiceRng::from_state(snap.world_rng_state, world_rng_check)) {
            error = "live checkpoint world_rng_state is invalid (all-zero)";
            return false;
        }
        if (snap.areas.size() > live_checkpoint_max_areas) {
            error = "live checkpoint area count exceeds cap";
            return false;
        }
        if (snap.journal_rows.size() > live_checkpoint_max_journal_rows) {
            error = "live checkpoint journal row count exceeds cap";
            return false;
        }

        std::string payload;
        payload.reserve(256u + snap.areas.size() * 128u + snap.journal_rows.size() * 64u);

        constexpr size_t world_fixed_bytes = 8u * 3u + 8u * 4u + 4u * 2u;
        if (!check_payload_budget(payload, world_fixed_bytes, error)) {
            return false;
        }
        write_u64(payload, snap.seed);
        write_u64(payload, snap.current_tick);
        write_u64(payload, snap.ticks_per_second);
        for (const uint64_t word : snap.world_rng_state) {
            write_u64(payload, word);
        }
        write_u32(payload, static_cast<uint32_t>(snap.areas.size()));
        write_u32(payload, static_cast<uint32_t>(snap.journal_rows.size()));

        const bool scaled = std::ranges::any_of(snap.areas, [](const auto& area) {
            return std::ranges::any_of(area.actors, [](const auto& actor) { return actor.scale != glm::vec3{1.0f}; });
        });
        for (const auto& area : snap.areas) {
            DiceRng area_rng_check;
            if (!DiceRng::from_state(area.area_rng_state, area_rng_check)) {
                error = "live checkpoint area_rng_state is invalid (all-zero)";
                return false;
            }
            if (area.doors.size() > live_checkpoint_max_doors_per_area) {
                error = "live checkpoint area door count exceeds cap";
                return false;
            }
            if (area.actors.size() > live_checkpoint_max_actors_per_area) {
                error = "live checkpoint area actor count exceeds cap";
                return false;
            }
            if (!write_string_u16(payload, area.template_resref, live_checkpoint_max_name_bytes, error)) {
                return false;
            }
            constexpr size_t area_fixed_bytes = 4u + 8u * 4u + 4u * 2u;
            if (!check_payload_budget(payload, area_fixed_bytes, error)) {
                return false;
            }
            write_u32(payload, area.occurrence);
            for (const uint64_t word : area.area_rng_state) {
                write_u64(payload, word);
            }
            write_u32(payload, static_cast<uint32_t>(area.doors.size()));
            write_u32(payload, static_cast<uint32_t>(area.actors.size()));

            for (const auto& door : area.doors) {
                const auto raw_state = static_cast<uint8_t>(door.state);
                if (!valid_door_state(raw_state) || door.side > 1u) {
                    error = "live checkpoint door row has invalid state or side";
                    return false;
                }
                if (!check_payload_budget(payload, 8u, error)) {
                    return false;
                }
                write_u32(payload, door.door_index);
                write_u8(payload, raw_state);
                write_u8(payload, door.side);
                write_u16(payload, 0u);
            }

            for (const auto& actor : area.actors) {
                if (!is_valid_scale(actor.scale) || !finite_vec3(actor.position) || !std::isfinite(actor.yaw)) {
                    error = "live checkpoint actor row has invalid pose or scale";
                    return false;
                }
                if (actor.locals.size() > live_checkpoint_max_locals_per_actor) {
                    error = "live checkpoint actor local variable count exceeds cap";
                    return false;
                }
                if (!check_payload_budget(payload, 4u, error)) {
                    return false;
                }
                write_u32(payload, actor.authored_slot);
                if (!write_string_u16(payload, actor.resref, live_checkpoint_max_name_bytes, error)
                    || !write_string_u16(payload, actor.tag, live_checkpoint_max_name_bytes, error)) {
                    return false;
                }
                const size_t actor_fixed_bytes = (scaled ? 12u : 0u) + 4u * 4u + 2u + 1u + 1u + 4u * 2u + 4u;
                if (!check_payload_budget(payload, actor_fixed_bytes, error)) {
                    return false;
                }
                write_f32(payload, actor.position.x);
                write_f32(payload, actor.position.y);
                write_f32(payload, actor.position.z);
                write_f32(payload, actor.yaw);
                if (scaled) {
                    write_f32(payload, actor.scale.x);
                    write_f32(payload, actor.scale.y);
                    write_f32(payload, actor.scale.z);
                }
                write_u16(payload, actor.pose_flags);
                write_u8(payload, actor.has_vitals ? 1u : 0u);
                write_u8(payload, 0u);
                write_i32(payload, actor.hp_current);
                write_i32(payload, actor.hp_max);
                write_u32(payload, static_cast<uint32_t>(actor.locals.size()));

                for (const auto& lv : actor.locals) {
                    if (lv.name.empty()) {
                        error = "live checkpoint local variable has empty name";
                        return false;
                    }
                    const auto raw_type = static_cast<uint8_t>(lv.type);
                    if (!valid_local_type(raw_type)) {
                        error = "live checkpoint local variable has invalid type";
                        return false;
                    }
                    if (!write_string_u16(payload, lv.name, live_checkpoint_max_name_bytes, error)) {
                        return false;
                    }
                    if (!check_payload_budget(payload, 2u, error)) {
                        return false;
                    }
                    write_u8(payload, raw_type);
                    write_u8(payload, 0u);
                    switch (lv.type) {
                    case LiveCheckpointLocalType::integer:
                        if (!check_payload_budget(payload, 4u, error)) {
                            return false;
                        }
                        write_i32(payload, lv.integer);
                        break;
                    case LiveCheckpointLocalType::floating:
                        if (!std::isfinite(lv.floating)) {
                            error = "live checkpoint float local variable is non-finite";
                            return false;
                        }
                        if (!check_payload_budget(payload, 4u, error)) {
                            return false;
                        }
                        write_f32(payload, lv.floating);
                        break;
                    case LiveCheckpointLocalType::string:
                        if (!write_string_u32(payload, lv.string, live_checkpoint_max_string_bytes, error)) {
                            return false;
                        }
                        break;
                    }
                }
            }
        }

        const bool objectives = scaled || std::ranges::any_of(snap.journal_rows, [](const auto& row) { return !row.objective.name.empty(); });
        for (const auto& jrow : snap.journal_rows) {
            if (!valid_journal_row(jrow)) {
                error = "invalid live checkpoint journal row";
                return false;
            }
            if (!write_string_u16(payload, jrow.area_template_resref, live_checkpoint_max_name_bytes, error)) {
                return false;
            }
            if (!check_payload_budget(payload, 8u, error)) {
                return false;
            }
            write_u32(payload, jrow.area_occurrence);
            write_u32(payload, jrow.actor_slot);
            if (!write_string_u16(payload, jrow.actor_resref, live_checkpoint_max_name_bytes, error)
                || !write_string_u16(payload, jrow.actor_tag, live_checkpoint_max_name_bytes, error)
                || !write_string_u16(payload, jrow.quest_tag, live_checkpoint_max_name_bytes, error)) {
                return false;
            }
            constexpr size_t journal_fixed_bytes = 4u + 4u + 8u + 2u;
            const auto suffix = objectives ? journal_objective_wire_bytes(jrow.objective) : 0;
            if (!check_payload_budget(payload, journal_fixed_bytes + suffix, error)) {
                return false;
            }
            write_u32(payload, jrow.entry_id);
            write_u32(payload, jrow.xp_awarded);
            write_u64(payload, jrow.updated_tick);
            write_u8(payload, jrow.completed ? 1u : 0u);
            write_u8(payload, 0u);
            if (objectives) { append_journal_objective(payload, jrow.objective); }
        }

        const uint64_t checksum = XXH3_64bits(payload.data(), payload.size());
        auto& out = staged[i];
        out.reserve(rnlc_header_bytes + payload.size());
        out.append(rnlc_magic, sizeof(rnlc_magic));
        write_u16(out, scaled ? live_checkpoint_format_version : (objectives ? 2 : 1));
        write_u16(out, 0u);
        write_u32(out, static_cast<uint32_t>(payload.size()));
        write_u64(out, checksum);
        out.append(payload);
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        outputs[i] = std::move(staged[i]);
    }
    return true;
}

bool decode_live_checkpoints(std::span<const std::string_view> inputs,
    std::span<LiveCheckpointSnapshot> outputs, std::string& error)
{
    error.clear();
    if (inputs.size() != outputs.size()) {
        error = "live checkpoint decode batch size mismatch";
        return false;
    }

    std::vector<LiveCheckpointSnapshot> staged(inputs.size());
    for (size_t i = 0; i < inputs.size(); ++i) {
        const std::string_view raw = inputs[i];
        if (raw.size() < rnlc_header_bytes) {
            error = "live checkpoint input is truncated (smaller than RNLC header)";
            return false;
        }
        Reader hdr{raw};
        char magic[4]{};
        uint16_t version = 0;
        uint16_t flags = 0;
        uint32_t payload_bytes = 0;
        uint64_t expected_checksum = 0;
        if (!hdr.read_bytes(magic, sizeof(magic))
            || !hdr.read_u16(version)
            || !hdr.read_u16(flags)
            || !hdr.read_u32(payload_bytes)
            || !hdr.read_u64(expected_checksum)) {
            error = "live checkpoint header read failed";
            return false;
        }
        if (std::memcmp(magic, rnlc_magic, sizeof(rnlc_magic)) != 0) {
            error = "live checkpoint has invalid magic (expected RNLC)";
            return false;
        }
        if (version < 1 || version > live_checkpoint_format_version) {
            error = fmt::format("live checkpoint unsupported version {} (expected 1..{})",
                version, live_checkpoint_format_version);
            return false;
        }
        if (flags != 0u) {
            error = "live checkpoint header has non-zero reserved flags";
            return false;
        }
        if (payload_bytes > live_checkpoint_max_payload_bytes) {
            error = "live checkpoint payload length exceeds maximum cap";
            return false;
        }
        if (static_cast<size_t>(payload_bytes) != raw.size() - rnlc_header_bytes) {
            error = "live checkpoint byte length does not match header payload_bytes";
            return false;
        }

        const std::string_view payload_view = raw.substr(rnlc_header_bytes, payload_bytes);
        const uint64_t actual_checksum = XXH3_64bits(payload_view.data(), payload_view.size());
        if (actual_checksum != expected_checksum) {
            error = "live checkpoint checksum mismatch (corrupted payload)";
            return false;
        }

        Reader r{payload_view};
        auto& snap = staged[i];
        uint32_t area_count = 0;
        uint32_t journal_count = 0;
        if (!r.read_u64(snap.seed)
            || !r.read_u64(snap.current_tick)
            || !r.read_u64(snap.ticks_per_second)) {
            error = "live checkpoint world header truncated";
            return false;
        }
        if (snap.ticks_per_second < sim_min_ticks_per_second
            || snap.ticks_per_second > sim_max_ticks_per_second) {
            error = "live checkpoint ticks_per_second out of range";
            return false;
        }
        for (uint64_t& word : snap.world_rng_state) {
            if (!r.read_u64(word)) {
                error = "live checkpoint world RNG state truncated";
                return false;
            }
        }
        DiceRng world_rng_check;
        if (!DiceRng::from_state(snap.world_rng_state, world_rng_check)) {
            error = "live checkpoint world RNG state is all-zero";
            return false;
        }
        if (!r.read_u32(area_count) || !r.read_u32(journal_count)) {
            error = "live checkpoint section counts truncated";
            return false;
        }
        if (area_count > live_checkpoint_max_areas) {
            error = "live checkpoint area count exceeds cap";
            return false;
        }
        if (journal_count > live_checkpoint_max_journal_rows) {
            error = "live checkpoint journal row count exceeds cap";
            return false;
        }

        snap.areas.resize(area_count);
        for (uint32_t a = 0; a < area_count; ++a) {
            auto& area = snap.areas[a];
            if (!r.read_string_u16(area.template_resref, 0u, live_checkpoint_max_name_bytes)
                || !r.read_u32(area.occurrence)) {
                error = "live checkpoint area header truncated";
                return false;
            }
            for (uint64_t& word : area.area_rng_state) {
                if (!r.read_u64(word)) {
                    error = "live checkpoint area RNG state truncated";
                    return false;
                }
            }
            DiceRng area_rng_check;
            if (!DiceRng::from_state(area.area_rng_state, area_rng_check)) {
                error = "live checkpoint area RNG state is all-zero";
                return false;
            }
            uint32_t door_count = 0;
            uint32_t actor_count = 0;
            if (!r.read_u32(door_count) || !r.read_u32(actor_count)) {
                error = "live checkpoint area counts truncated";
                return false;
            }
            if (door_count > live_checkpoint_max_doors_per_area) {
                error = "live checkpoint door count exceeds cap";
                return false;
            }
            if (actor_count > live_checkpoint_max_actors_per_area) {
                error = "live checkpoint actor count exceeds cap";
                return false;
            }

            area.doors.resize(door_count);
            for (uint32_t d = 0; d < door_count; ++d) {
                auto& door = area.doors[d];
                uint8_t raw_state = 0;
                uint8_t side = 0;
                uint16_t pad = 0;
                if (!r.read_u32(door.door_index)
                    || !r.read_u8(raw_state)
                    || !r.read_u8(side)
                    || !r.read_u16(pad)) {
                    error = "live checkpoint door row truncated";
                    return false;
                }
                if (!valid_door_state(raw_state) || side > 1u || pad != 0u) {
                    error = "live checkpoint door row has invalid state, side, or padding";
                    return false;
                }
                door.state = static_cast<nav::NavDoorState>(raw_state);
                door.side = side;
            }

            area.actors.resize(actor_count);
            for (uint32_t c = 0; c < actor_count; ++c) {
                auto& actor = area.actors[c];
                uint8_t has_vitals = 0;
                uint8_t pad = 0;
                uint32_t local_count = 0;
                if (!r.read_u32(actor.authored_slot)
                    || !r.read_string_u16(actor.resref, 0u, live_checkpoint_max_name_bytes)
                    || !r.read_string_u16(actor.tag, 0u, live_checkpoint_max_name_bytes)
                    || !r.read_f32(actor.position.x)
                    || !r.read_f32(actor.position.y)
                    || !r.read_f32(actor.position.z)
                    || !r.read_f32(actor.yaw)
                    || (version >= 3 && (!r.read_f32(actor.scale.x) || !r.read_f32(actor.scale.y) || !r.read_f32(actor.scale.z)))
                    || !r.read_u16(actor.pose_flags)
                    || !r.read_u8(has_vitals)
                    || !r.read_u8(pad)
                    || !r.read_i32(actor.hp_current)
                    || !r.read_i32(actor.hp_max)
                    || !r.read_u32(local_count)) {
                    error = "live checkpoint actor row truncated";
                    return false;
                }
                if (!is_valid_scale(actor.scale) || !finite_vec3(actor.position) || !std::isfinite(actor.yaw)
                    || has_vitals > 1u || pad != 0u) {
                    error = "live checkpoint actor row has invalid pose, scale, flags, or padding";
                    return false;
                }
                if (local_count > live_checkpoint_max_locals_per_actor) {
                    error = "live checkpoint actor local variable count exceeds cap";
                    return false;
                }
                actor.has_vitals = has_vitals != 0u;
                actor.locals.resize(local_count);
                for (uint32_t l = 0; l < local_count; ++l) {
                    auto& lv = actor.locals[l];
                    uint8_t raw_type = 0;
                    uint8_t lpad = 0;
                    if (!r.read_string_u16(lv.name, 1u, live_checkpoint_max_name_bytes)
                        || !r.read_u8(raw_type)
                        || !r.read_u8(lpad)) {
                        error = "live checkpoint local variable header truncated";
                        return false;
                    }
                    if (!valid_local_type(raw_type) || lpad != 0u) {
                        error = "live checkpoint local variable has invalid type or padding";
                        return false;
                    }
                    lv.type = static_cast<LiveCheckpointLocalType>(raw_type);
                    switch (lv.type) {
                    case LiveCheckpointLocalType::integer:
                        if (!r.read_i32(lv.integer)) {
                            error = "live checkpoint integer local variable truncated";
                            return false;
                        }
                        break;
                    case LiveCheckpointLocalType::floating:
                        if (!r.read_f32(lv.floating) || !std::isfinite(lv.floating)) {
                            error = "live checkpoint float local variable truncated or non-finite";
                            return false;
                        }
                        break;
                    case LiveCheckpointLocalType::string:
                        if (!r.read_string_u32(lv.string, live_checkpoint_max_string_bytes)) {
                            error = "live checkpoint string local variable truncated or oversized";
                            return false;
                        }
                        break;
                    }
                }
            }
        }

        snap.journal_rows.resize(journal_count);
        for (uint32_t j = 0; j < journal_count; ++j) {
            auto& jrow = snap.journal_rows[j];
            uint8_t completed = 0;
            uint8_t jpad = 0;
            if (!r.read_string_u16(jrow.area_template_resref, 0u, live_checkpoint_max_name_bytes)
                || !r.read_u32(jrow.area_occurrence)
                || !r.read_u32(jrow.actor_slot)
                || !r.read_string_u16(jrow.actor_resref, 0u, live_checkpoint_max_name_bytes)
                || !r.read_string_u16(jrow.actor_tag, 0u, live_checkpoint_max_name_bytes)
                || !r.read_string_u16(jrow.quest_tag, 1u, live_checkpoint_max_name_bytes)
                || !r.read_u32(jrow.entry_id)
                || !r.read_u32(jrow.xp_awarded)
                || !r.read_u64(jrow.updated_tick)
                || !r.read_u8(completed)
                || !r.read_u8(jpad)) {
                error = "live checkpoint journal row truncated";
                return false;
            }
            if (completed > 1u || jpad != 0u) {
                error = "live checkpoint journal row has invalid completed flag or padding";
                return false;
            }
            jrow.completed = completed != 0u;
            if (version >= 2 && (!read_journal_objective(r.data, r.pos, jrow.objective) || !valid_journal_row(jrow))) {
                error = "invalid live checkpoint journal objective";
                return false;
            }
        }

        if (r.pos != payload_view.size()) {
            error = "live checkpoint contains trailing unparsed bytes";
            return false;
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        outputs[i] = std::move(staged[i]);
    }
    return true;
}

bool capture_live_checkpoint(const SimRuntime& runtime,
    LiveCheckpointSnapshot& out_snapshot,
    uint64_t* out_capture_ns)
{
    if (out_capture_ns) {
        *out_capture_ns = 0;
    }
    if (!runtime.initialized || !runtime.world.initialized) {
        return false;
    }

    const auto start = out_capture_ns ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

    // Exclude transient join-spawned player session actors so restarts without
    // connected clients never fail actor matching.
    absl::flat_hash_set<uint64_t> transient_session_actors;
    const size_t session_count = std::min(runtime.sessions.size(), runtime.world.session_controls.size());
    for (size_t s = 0; s < session_count; ++s) {
        if (runtime.sessions[s].owns_spawned_actor && runtime.world.session_controls[s].bound()) {
            transient_session_actors.insert(runtime.world.session_controls[s].actor.to_ull());
        }
    }

    const bool has_game_objects = kernel::services().mode() == kernel::ServiceMode::game
        && kernel::services().generation() != 0;
    const ObjectManager* objects = has_game_objects ? &kernel::objects() : nullptr;
    const ObjectComponentSystem* components = objects ? &objects->components() : nullptr;

    LiveCheckpointSnapshot staged;
    staged.seed = runtime.world.seed;
    staged.current_tick = runtime.world.clock.current_tick;
    staged.ticks_per_second = runtime.world.clock.ticks_per_second;
    staged.world_rng_state = runtime.world.world_rng.state_words();
    staged.areas.reserve(runtime.world.active_area_count);

    absl::flat_hash_map<std::string, uint32_t> area_occurrences;
    absl::flat_hash_map<uint64_t, CapturedActorIdentity> actor_identities;
    actor_identities.reserve(runtime.world.active_actor_count);

    for (size_t slot = 0; slot < runtime.world.areas.size(); ++slot) {
        const auto& area = runtime.world.areas[slot];
        if (!area.occupied) {
            continue;
        }
        if (staged.areas.size() >= live_checkpoint_max_areas) {
            return false;
        }

        LiveCheckpointAreaRow area_row;
        area_row.template_resref = std::string(area.template_resref.view());
        area_row.occurrence = area_occurrences[area_row.template_resref]++;
        area_row.area_rng_state = area.rng.state_words();

        if (slot < runtime.area_nav.size() && runtime.area_nav[slot].initialized) {
            const auto& doors = runtime.area_nav[slot].doors;
            if (doors.size() > live_checkpoint_max_doors_per_area) {
                return false;
            }
            area_row.doors.reserve(doors.size());
            for (uint32_t d = 0; d < doors.size(); ++d) {
                area_row.doors.push_back(LiveCheckpointDoorRow{
                    .door_index = d,
                    .state = doors[d].state,
                    .side = doors[d].side,
                });
            }
        }

        area_row.actors.reserve(area.actor_handles.size());
        uint32_t authored_slot = 0;
        for (size_t i = 0; i < area.actor_handles.size(); ++i) {
            const ObjectHandle handle = area.actor_handles[i];
            if (transient_session_actors.contains(handle.to_ull())) {
                continue;
            }
            if (area_row.actors.size() >= live_checkpoint_max_actors_per_area) {
                return false;
            }

            const auto& pose = area.poses[i];
            if (!finite_vec3(pose.position) || !std::isfinite(pose.yaw)) {
                return false;
            }

            LiveCheckpointActorRow actor_row;
            actor_row.authored_slot = authored_slot++;
            if (objects) {
                if (const ObjectBase* obj = objects->get_object_base(handle)) {
                    actor_row.resref = std::string(obj->resref.view());
                    actor_row.tag = std::string(obj->tag.view());
                }
            }
            actor_row.position = pose.position;
            actor_row.yaw = pose.yaw;
            actor_row.pose_flags = static_cast<uint16_t>(
                pose.flags & ~(pose_flag_dirty | pose_flag_moving));

            if (components) {
                if (const auto* spatial = components->find_spatial(handle)) { actor_row.scale = spatial->scale; }
                if (const auto* vitals = components->find_vitals(handle)) {
                    actor_row.has_vitals = true;
                    actor_row.hp_current = vitals->hp_current;
                    actor_row.hp_max = vitals->hp_max;
                }
                if (const auto* locals = components->find_locals(handle)) {
                    for (const auto& [name, var] : *locals) {
                        if (name.empty() || name.size() > live_checkpoint_max_name_bytes) {
                            continue;
                        }
                        if (var.flags.test(LocalVarType::integer)) {
                            if (actor_row.locals.size() >= live_checkpoint_max_locals_per_actor) {
                                return false;
                            }
                            actor_row.locals.push_back(LiveCheckpointLocalVar{
                                .name = std::string(name),
                                .type = LiveCheckpointLocalType::integer,
                                .integer = var.integer,
                            });
                        }
                        if (var.flags.test(LocalVarType::float_)) {
                            if (!std::isfinite(var.float_)
                                || actor_row.locals.size() >= live_checkpoint_max_locals_per_actor) {
                                return false;
                            }
                            actor_row.locals.push_back(LiveCheckpointLocalVar{
                                .name = std::string(name),
                                .type = LiveCheckpointLocalType::floating,
                                .floating = var.float_,
                            });
                        }
                        if (var.flags.test(LocalVarType::string)) {
                            if (var.string.size() > live_checkpoint_max_string_bytes
                                || actor_row.locals.size() >= live_checkpoint_max_locals_per_actor) {
                                return false;
                            }
                            actor_row.locals.push_back(LiveCheckpointLocalVar{
                                .name = std::string(name),
                                .type = LiveCheckpointLocalType::string,
                                .string = std::string(var.string),
                            });
                        }
                    }
                    std::sort(actor_row.locals.begin(), actor_row.locals.end(),
                        [](const LiveCheckpointLocalVar& a, const LiveCheckpointLocalVar& b) {
                            return std::tie(a.name, a.type) < std::tie(b.name, b.type);
                        });
                }
            }

            actor_identities.emplace(handle.to_ull(), CapturedActorIdentity{
                                                          .area_template_resref = area_row.template_resref,
                                                          .area_occurrence = area_row.occurrence,
                                                          .actor_slot = actor_row.authored_slot,
                                                          .resref = actor_row.resref,
                                                          .tag = actor_row.tag,
                                                      });
            area_row.actors.push_back(std::move(actor_row));
        }

        staged.areas.push_back(std::move(area_row));
    }

    const CapturedActorIdentity shared{};
    staged.journal_rows.reserve(runtime.journal.rows.size());
    for (const auto& jrow : runtime.journal.rows) {
        const auto it = actor_identities.find(jrow.actor.to_ull());
        if (it == actor_identities.end() && jrow.objective.scope == gameplay::JournalScope::actor) {
            continue;
        }
        if (staged.journal_rows.size() >= live_checkpoint_max_journal_rows) {
            return false;
        }
        const auto& ident = jrow.objective.scope == gameplay::JournalScope::actor ? it->second : shared;
        staged.journal_rows.push_back(LiveCheckpointJournalRow{
            .area_template_resref = ident.area_template_resref,
            .area_occurrence = ident.area_occurrence,
            .actor_slot = ident.actor_slot,
            .actor_resref = ident.resref,
            .actor_tag = ident.tag,
            .quest_tag = jrow.quest_tag,
            .entry_id = jrow.entry_id,
            .xp_awarded = jrow.xp_awarded,
            .updated_tick = jrow.updated_tick,
            .completed = jrow.completed,
            .objective = jrow.objective,
        });
    }
    std::sort(staged.journal_rows.begin(), staged.journal_rows.end(),
        [](const LiveCheckpointJournalRow& a, const LiveCheckpointJournalRow& b) {
            return std::tie(a.area_template_resref, a.area_occurrence, a.actor_slot, a.quest_tag, a.objective.scope, a.objective.party, a.objective.name)
                < std::tie(b.area_template_resref, b.area_occurrence, b.actor_slot, b.quest_tag, b.objective.scope, b.objective.party, b.objective.name);
        });

    out_snapshot = std::move(staged);
    if (out_capture_ns) {
        *out_capture_ns = elapsed_ns(start, std::chrono::steady_clock::now());
    }
    return true;
}

bool restore_live_checkpoint(SimRuntime& runtime,
    const LiveCheckpointSnapshot& snapshot,
    std::string& diagnostic)
{
    diagnostic.clear();
    if (!runtime.initialized || !runtime.world.initialized) {
        diagnostic = "SimRuntime must be initialized before restoring a live checkpoint";
        return false;
    }
    if (snapshot.ticks_per_second < sim_min_ticks_per_second
        || snapshot.ticks_per_second > sim_max_ticks_per_second) {
        diagnostic = "Checkpoint ticks_per_second is out of range";
        return false;
    }
    DiceRng restored_world_rng;
    if (!DiceRng::from_state(snapshot.world_rng_state, restored_world_rng)) {
        diagnostic = "Checkpoint world RNG state is invalid";
        return false;
    }

    const bool has_game_objects = kernel::services().mode() == kernel::ServiceMode::game
        && kernel::services().generation() != 0;
    ObjectManager* objects = has_game_objects ? &kernel::objects() : nullptr;
    ObjectComponentSystem* components = objects ? &objects->components() : nullptr;

    // Index currently occupied runtime areas by (template_resref, occurrence).
    absl::flat_hash_map<std::string, uint32_t> runtime_occurrences;
    absl::flat_hash_map<AreaKey, size_t> area_slot_by_key;
    for (size_t slot = 0; slot < runtime.world.areas.size(); ++slot) {
        const auto& area = runtime.world.areas[slot];
        if (!area.occupied) {
            continue;
        }
        std::string resref{area.template_resref.view()};
        const uint32_t occ = runtime_occurrences[resref]++;
        area_slot_by_key.emplace(AreaKey{.template_resref = std::move(resref), .occurrence = occ}, slot);
    }

    struct ResolvedAreaPlan {
        size_t runtime_slot = 0;
        DiceRng rng;
        std::vector<uint32_t> actor_runtime_indices; // Parallel to snapshot.areas[i].actors
    };
    std::vector<ResolvedAreaPlan> area_plans;
    area_plans.reserve(snapshot.areas.size());
    absl::flat_hash_set<AreaKey> seen_snapshot_areas;
    absl::flat_hash_map<AreaKey, size_t> snap_area_index_by_key;

    auto read_actor_identity = [&](ObjectHandle handle, std::string& out_resref, std::string& out_tag) {
        out_resref.clear();
        out_tag.clear();
        if (!objects) {
            return;
        }
        if (const ObjectBase* obj = objects->get_object_base(handle)) {
            out_resref.assign(obj->resref.view().data(), obj->resref.view().size());
            out_tag.assign(obj->tag.view().data(), obj->tag.view().size());
        }
    };

    // Phase 1: Complete atomic pre-validation before mutating runtime.
    for (size_t a = 0; a < snapshot.areas.size(); ++a) {
        const auto& snap_area = snapshot.areas[a];
        const AreaKey key{.template_resref = snap_area.template_resref, .occurrence = snap_area.occurrence};
        if (!seen_snapshot_areas.insert(key).second) {
            diagnostic = fmt::format("Duplicate area '{}' (occurrence {}) in checkpoint",
                snap_area.template_resref, snap_area.occurrence);
            return false;
        }
        const auto slot_it = area_slot_by_key.find(key);
        if (slot_it == area_slot_by_key.end()) {
            diagnostic = fmt::format("Checkpoint area '{}' (occurrence {}) does not match any active runtime area",
                snap_area.template_resref, snap_area.occurrence);
            return false;
        }
        const size_t runtime_slot = slot_it->second;
        const auto& live_area = runtime.world.areas[runtime_slot];

        DiceRng restored_area_rng;
        if (!DiceRng::from_state(snap_area.area_rng_state, restored_area_rng)) {
            diagnostic = fmt::format("Checkpoint area '{}' has invalid RNG state", snap_area.template_resref);
            return false;
        }

        if (!snap_area.doors.empty()) {
            ensure_sim_areas_nav_initialized(runtime, std::span{&live_area.instance_id, 1});
            if (runtime_slot >= runtime.area_nav.size() || !runtime.area_nav[runtime_slot].initialized) {
                diagnostic = fmt::format("Checkpoint area '{}' contains {} doors but runtime area navigation is not initialized",
                    snap_area.template_resref, snap_area.doors.size());
                return false;
            }
            const auto& live_doors = runtime.area_nav[runtime_slot].doors;
            absl::flat_hash_set<uint32_t> seen_doors;
            for (const auto& door : snap_area.doors) {
                if (door.door_index >= live_doors.size()) {
                    diagnostic = fmt::format("Checkpoint door index {} out of range for area '{}' (count {})",
                        door.door_index, snap_area.template_resref, live_doors.size());
                    return false;
                }
                if (!valid_door_state(static_cast<uint8_t>(door.state)) || door.side > 1u) {
                    diagnostic = fmt::format("Checkpoint door {} in area '{}' has invalid state or side",
                        door.door_index, snap_area.template_resref);
                    return false;
                }
                if (!seen_doors.insert(door.door_index).second) {
                    diagnostic = fmt::format("Duplicate door index {} in checkpoint area '{}'",
                        door.door_index, snap_area.template_resref);
                    return false;
                }
            }
        }

        // Pre-fetch live actor identities in this area once for O(1)/linear matching.
        const size_t live_actor_count = live_area.actor_handles.size();
        std::vector<std::string> live_resrefs(live_actor_count);
        std::vector<std::string> live_tags(live_actor_count);
        for (size_t k = 0; k < live_actor_count; ++k) {
            read_actor_identity(live_area.actor_handles[k], live_resrefs[k], live_tags[k]);
        }

        std::vector<uint8_t> matched(live_actor_count, 0u);
        std::vector<uint32_t> resolved_indices;
        resolved_indices.reserve(snap_area.actors.size());

        for (const auto& snap_actor : snap_area.actors) {
            if (!is_valid_scale(snap_actor.scale) || !finite_vec3(snap_actor.position) || !std::isfinite(snap_actor.yaw)) {
                diagnostic = fmt::format("Checkpoint actor slot {} in area '{}' has invalid pose or scale",
                    snap_actor.authored_slot, snap_area.template_resref);
                return false;
            }
            for (const auto& lv : snap_actor.locals) {
                if (lv.name.empty()) {
                    diagnostic = fmt::format("Checkpoint actor slot {} in area '{}' has empty local var name",
                        snap_actor.authored_slot, snap_area.template_resref);
                    return false;
                }
                if (lv.type == LiveCheckpointLocalType::floating && !std::isfinite(lv.floating)) {
                    diagnostic = fmt::format("Checkpoint actor slot {} in area '{}' has non-finite float local '{}'",
                        snap_actor.authored_slot, snap_area.template_resref, lv.name);
                    return false;
                }
            }

            uint32_t match_idx = sim_invalid_slot;
            if (snap_actor.authored_slot < live_actor_count
                && !matched[snap_actor.authored_slot]
                && live_resrefs[snap_actor.authored_slot] == snap_actor.resref
                && live_tags[snap_actor.authored_slot] == snap_actor.tag) {
                match_idx = snap_actor.authored_slot;
            } else {
                for (uint32_t k = 0; k < live_actor_count; ++k) {
                    if (!matched[k]
                        && live_resrefs[k] == snap_actor.resref
                        && live_tags[k] == snap_actor.tag) {
                        match_idx = k;
                        break;
                    }
                }
            }

            if (match_idx == sim_invalid_slot) {
                diagnostic = fmt::format("Checkpoint actor slot {} (resref='{}', tag='{}') not found in area '{}'",
                    snap_actor.authored_slot, snap_actor.resref, snap_actor.tag, snap_area.template_resref);
                return false;
            }
            const auto& nav = runtime.area_nav[runtime_slot];
            if (nav.initialized && !fits_area_clearance(nav, live_area.actor_handles[match_idx], snap_actor.scale)) {
                diagnostic = fmt::format("Checkpoint actor slot {} in area '{}' exceeds navigation clearance",
                    snap_actor.authored_slot, snap_area.template_resref);
                return false;
            }
            matched[match_idx] = 1u;
            resolved_indices.push_back(match_idx);
        }

        snap_area_index_by_key.emplace(key, a);
        area_plans.push_back(ResolvedAreaPlan{
            .runtime_slot = runtime_slot,
            .rng = restored_area_rng,
            .actor_runtime_indices = std::move(resolved_indices),
        });
    }

    // Resolve all journal rows to live actor handles before mutating state.
    std::vector<gameplay::ActorJournalRow> restored_journal_rows;
    restored_journal_rows.reserve(snapshot.journal_rows.size());
    for (const auto& jrow : snapshot.journal_rows) {
        if (!valid_journal_row(jrow)) {
            diagnostic = "Invalid checkpoint journal row";
            return false;
        }
        if (jrow.objective.scope != gameplay::JournalScope::actor) {
            restored_journal_rows.push_back({.quest_tag = jrow.quest_tag, .updated_tick = jrow.updated_tick, .completed = jrow.completed, .objective = jrow.objective});
            continue;
        }
        const AreaKey key{.template_resref = jrow.area_template_resref, .occurrence = jrow.area_occurrence};
        const auto area_it = snap_area_index_by_key.find(key);
        if (area_it == snap_area_index_by_key.end()) {
            diagnostic = fmt::format("Checkpoint journal row references missing area '{}' (occurrence {})",
                jrow.area_template_resref, jrow.area_occurrence);
            return false;
        }
        const size_t snap_area_idx = area_it->second;
        const auto& snap_area = snapshot.areas[snap_area_idx];
        const auto& plan = area_plans[snap_area_idx];
        const auto& live_area = runtime.world.areas[plan.runtime_slot];

        ObjectHandle resolved_actor{};
        for (size_t k = 0; k < snap_area.actors.size(); ++k) {
            const auto& sa = snap_area.actors[k];
            if (sa.authored_slot == jrow.actor_slot
                && sa.resref == jrow.actor_resref
                && sa.tag == jrow.actor_tag) {
                resolved_actor = live_area.actor_handles[plan.actor_runtime_indices[k]];
                break;
            }
        }
        if (resolved_actor == ObjectHandle{}) {
            diagnostic = fmt::format("Checkpoint journal row for quest '{}' references missing actor slot {} in area '{}'",
                jrow.quest_tag, jrow.actor_slot, jrow.area_template_resref);
            return false;
        }

        uint32_t cat_idx = UINT32_MAX;
        if (jrow.objective.name.empty() && runtime.journal.has_catalog) {
            if (const auto cit = runtime.journal.category_by_tag.find(jrow.quest_tag);
                cit != runtime.journal.category_by_tag.end()) {
                cat_idx = cit->second;
            }
        }
        restored_journal_rows.push_back(gameplay::ActorJournalRow{
            .actor = resolved_actor,
            .quest_tag = jrow.quest_tag,
            .category_index = cat_idx,
            .entry_id = jrow.entry_id,
            .xp_awarded = jrow.xp_awarded,
            .updated_tick = jrow.updated_tick,
            .completed = jrow.completed,
            .objective = jrow.objective,
        });
    }

    // Phase 2: Commit validated checkpoint state into runtime.
    runtime.world.seed = snapshot.seed;
    runtime.world.clock.ticks_per_second = snapshot.ticks_per_second;
    runtime.world.clock.current_tick = snapshot.current_tick;
    runtime.world.clock.accumulator = 0;
    runtime.world.world_rng = restored_world_rng;

    // Reset transient execution state cleanly.
    runtime.world.combat_scheduler.clear();
    runtime.world.delayed_commands->clear();
    runtime.world.visual_cues.clear();
    runtime.conversations.active.clear();
    runtime.game_events.clear();
    runtime.last_tick_trigger_crossings.clear();
    clear_sim_tick_events(runtime);
    for (auto& session : runtime.sessions) {
        session.pending_commands.clear();
        session.has_coalesced_move_axis = false;
        session.pending_reliable_events.clear();
        session.pending_conversation_snapshots.clear();
        session.needs_pose_baseline = true;
        session.journal_snapshot_dirty = true;
        session.journal_snapshot_baseline = true;
    }

    std::vector<ObjectID> spatial_area_ids;
    spatial_area_ids.reserve(area_plans.size());

    for (size_t a = 0; a < snapshot.areas.size(); ++a) {
        const auto& snap_area = snapshot.areas[a];
        const auto& plan = area_plans[a];
        auto& live_area = runtime.world.areas[plan.runtime_slot];
        auto& live_nav = runtime.area_nav[plan.runtime_slot];

        live_area.rng = plan.rng;

        // Clear active routes and release existing nav agents before mutating
        // poses and rebuilding door obstacles.
        std::vector<uint32_t> all_actor_indices;
        all_actor_indices.reserve(live_area.actor_handles.size());
        for (uint32_t idx = 0; idx < live_area.actor_handles.size(); ++idx) {
            all_actor_indices.push_back(idx);
            live_area.actions[idx] = gameplay::ActorActionState{.actor = live_area.actor_handles[idx]};
            live_area.announced_impacts[idx] = 0;
        }
        if (live_nav.initialized) {
            release_area_nav_actors(live_area, live_nav, all_actor_indices);
            live_nav.pending_paths.clear();
        } else {
            for (auto& route : live_area.routes) {
                route = AreaRouteState{};
            }
        }

        // RNLC saves poses but no inventory deltas or decay deadlines. Rebuild
        // active remains against the loaded grids. Finished decay stays hidden.
        live_area.remains.clear();
        std::vector<ObjectHandle> deaths;
        // Restore actor poses, vitals, scalar local variables, and spatial components.
        for (size_t k = 0; k < snap_area.actors.size(); ++k) {
            const auto& snap_actor = snap_area.actors[k];
            const uint32_t idx = plan.actor_runtime_indices[k];
            const ObjectHandle handle = live_area.actor_handles[idx];

            auto& pose = live_area.poses[idx];
            pose.position = snap_actor.position;
            pose.yaw = snap_actor.yaw;
            pose.speed = 0.0f;
            pose.locomotion = 0;
            pose.flags = static_cast<uint16_t>(
                (snap_actor.pose_flags & ~(pose_flag_moving | pose_remains_mask)) | pose_flag_dirty);
            if (pose.flags & pose_flag_dead) {
                const bool decayed = (snap_actor.pose_flags & pose_flag_decayed) != 0;
                if (decayed) { pose.flags |= pose_flag_decayed; }
                if (!decayed || lootable_remains(snap_actor.pose_flags)) { deaths.push_back(handle); }
            }

            if (components) {
                components->set_area(handle, live_area.area_handle.id);
                components->set_position(handle, pose.position);
                components->set_scale(handle, snap_actor.scale);
                components->set_orientation(handle,
                    glm::vec3{std::cos(pose.yaw), std::sin(pose.yaw), 0.0f});
                components->set_velocity(handle, glm::vec3{0.0f});

                if (snap_actor.has_vitals) {
                    components->set_vitals(handle, snap_actor.hp_current, snap_actor.hp_max);
                }

                LocalData* locals = snap_actor.locals.empty()
                    ? components->find_locals(handle)
                    : components->get_or_create_locals(handle);
                if (locals) {
                    locals->clear_all(LocalVarType::integer);
                    locals->clear_all(LocalVarType::float_);
                    locals->clear_all(LocalVarType::string);
                    for (const auto& lv : snap_actor.locals) {
                        switch (lv.type) {
                        case LiveCheckpointLocalType::integer:
                            locals->set_int(lv.name, lv.integer);
                            break;
                        case LiveCheckpointLocalType::floating:
                            locals->set_float(lv.name, lv.floating);
                            break;
                        case LiveCheckpointLocalType::string:
                            locals->set_string(lv.name, lv.string);
                            break;
                        }
                    }
                }
            }

            mark_sim_actor_pose_dirty(live_area, idx);
        }

        update_area_remains(live_area, deaths, snapshot.current_tick, static_cast<uint32_t>(snapshot.ticks_per_second));

        // Apply door states in a single nav tile rebuild batch.
        if (live_nav.initialized && !snap_area.doors.empty()) {
            std::vector<AreaDoorToggleRequest> toggles;
            toggles.reserve(snap_area.doors.size());
            for (const auto& door : snap_area.doors) {
                if (live_nav.doors[door.door_index].state != door.state) {
                    toggles.push_back(AreaDoorToggleRequest{
                        .door_index = door.door_index,
                        .target_state = door.state,
                        .side = door.side,
                    });
                } else {
                    live_nav.doors[door.door_index].side = door.side;
                }
            }
            if (!toggles.empty()) {
                std::vector<Status> toggle_results(toggles.size(), Status::invalid_input);
                AreaNavigationStepStats nav_stats{};
                if (!apply_area_door_toggles(live_area, live_nav, toggles, toggle_results, nav_stats)) {
                    diagnostic = fmt::format("Failed to apply door toggles while restoring area '{}'",
                        snap_area.template_resref);
                    return false;
                }
                for (size_t t = 0; t < toggle_results.size(); ++t) {
                    if (toggle_results[t] != Status::ok) {
                        diagnostic = fmt::format("Door {} restore failed in area '{}' (status {})",
                            toggles[t].door_index, snap_area.template_resref,
                            static_cast<uint32_t>(toggle_results[t]));
                        return false;
                    }
                }
            }
            for (auto& door : live_nav.doors) {
                door.transitioned_this_tick = false;
            }
        }

        // Re-register nav agents at restored positions against updated door obstacles.
        if (live_nav.initialized && !all_actor_indices.empty()) {
            std::vector<nav::NavStatus> reg_results(all_actor_indices.size());
            register_area_nav_actors(live_area, live_nav, all_actor_indices, reg_results);
            for (size_t i = 0; i < reg_results.size(); ++i) {
                if (reg_results[i] != nav::NavStatus::ok && reg_results[i] != nav::NavStatus::clamped) {
                    diagnostic = fmt::format("Cannot place restored actor {} in area '{}' at its saved size", i, snap_area.template_resref);
                    return false;
                }
            }
        } else {
            refresh_area_actor_dimensions(live_area, live_nav);
        }

        live_area.spatial_dirty = true;
        if (live_area.area_handle.id != object_invalid) {
            spatial_area_ids.push_back(live_area.area_handle.id);
        }
    }

    // Restore journal rows while preserving the loaded journal catalog.
    runtime.journal.rows = std::move(restored_journal_rows);
    runtime.journal.dirty_actors.clear();
    runtime.journal.shared_dirty = false;
    for (const auto& row : runtime.journal.rows) {
        if (row.objective.scope == gameplay::JournalScope::actor) {
            runtime.journal.dirty_actors.insert(row.actor.to_ull());
        } else {
            runtime.journal.shared_dirty = true;
        }
    }

    // Reindex spatial buckets in one batch.
    if (components && !spatial_area_ids.empty()) {
        nw::reindex_area_spatials(*components, spatial_area_ids);
        for (const auto& plan : area_plans) {
            runtime.world.areas[plan.runtime_slot].spatial_dirty = false;
        }
    }

    return true;
}

bool write_live_checkpoint_file_sync(const LiveCheckpointSnapshot& snapshot,
    const std::filesystem::path& target_path,
    std::string& error,
    uint64_t* out_bytes_written,
    uint64_t* out_write_ns)
{
    uint64_t bytes_written = 0;
    uint64_t write_ns = 0;
    const bool ok = encode_and_write_checkpoint(snapshot, target_path, 0u,
        bytes_written, write_ns, error);
    if (out_bytes_written) {
        *out_bytes_written = bytes_written;
    }
    if (out_write_ns) {
        *out_write_ns = write_ns;
    }
    return ok;
}

bool read_live_checkpoint_file(const std::filesystem::path& path,
    LiveCheckpointSnapshot& out_snapshot,
    std::string& error)
{
    error.clear();
    if (path.empty()) {
        error = "checkpoint path is empty";
        return false;
    }

    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::exists(status) || !std::filesystem::is_regular_file(status)) {
        error = fmt::format("checkpoint file '{}' does not exist or is not a regular file",
            path_to_string(path));
        return false;
    }

    const uint64_t file_size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = fmt::format("cannot stat checkpoint file '{}': {}", path_to_string(path), ec.message());
        return false;
    }
    constexpr uint64_t max_file_bytes = rnlc_header_bytes + live_checkpoint_max_payload_bytes;
    if (file_size < rnlc_header_bytes || file_size > max_file_bytes
        || file_size > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max())) {
        error = fmt::format("checkpoint file '{}' size ({} bytes) is out of range",
            path_to_string(path), file_size);
        return false;
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = fmt::format("cannot open checkpoint file '{}'", path_to_string(path));
        return false;
    }
    std::string bytes(static_cast<size_t>(file_size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))
        || input.peek() != std::char_traits<char>::eof()
        || input.bad()) {
        error = fmt::format("failed reading checkpoint file '{}'", path_to_string(path));
        return false;
    }

    const std::string_view view{bytes};
    return decode_live_checkpoints(std::span{&view, 1}, std::span{&out_snapshot, 1}, error);
}

bool start_live_checkpoint_writer(LiveCheckpointWriter& writer)
{
    std::lock_guard<std::mutex> lock(writer.mutex);
    if (writer.running) {
        return false;
    }
    writer.stop_requested = false;
    writer.has_pending = false;
    writer.working = false;
    writer.pending_snapshot = {};
    writer.pending_target.clear();
    writer.running = true;
    writer.stats.running = true;
    writer.stats.in_flight = false;
    writer.worker = std::thread(checkpoint_writer_thread_main, &writer);
    return true;
}

void stop_live_checkpoint_writer(LiveCheckpointWriter& writer) noexcept
{
    std::thread to_join;
    {
        std::lock_guard<std::mutex> lock(writer.mutex);
        if (!writer.running) {
            return;
        }
        writer.stop_requested = true;
        to_join = std::move(writer.worker);
    }
    writer.cv.notify_all();
    if (to_join.joinable()) {
        to_join.join();
    }
    {
        std::lock_guard<std::mutex> lock(writer.mutex);
        writer.running = false;
        writer.stop_requested = false;
        writer.has_pending = false;
        writer.working = false;
        writer.stats.running = false;
        writer.stats.in_flight = false;
    }
}

bool try_submit_live_checkpoint(LiveCheckpointWriter& writer,
    LiveCheckpointSnapshot&& snapshot,
    std::filesystem::path target_path)
{
    if (target_path.empty()) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(writer.mutex);
        if (!writer.running || writer.stop_requested) {
            return false;
        }
        if (writer.has_pending || writer.working) {
            ++writer.stats.busy_rejected_count;
            return false;
        }
        writer.pending_snapshot = std::move(snapshot);
        writer.pending_target = std::move(target_path);
        writer.has_pending = true;
        ++writer.stats.submitted_count;
        writer.stats.in_flight = true;
    }
    writer.cv.notify_one();
    return true;
}

void poll_live_checkpoint_writer(const LiveCheckpointWriter& writer,
    LiveCheckpointWriterStats& out_stats)
{
    std::lock_guard<std::mutex> lock(writer.mutex);
    out_stats = writer.stats;
}

void configure_live_checkpoint_scheduler(LiveCheckpointScheduler& scheduler,
    std::filesystem::path target_path,
    uint64_t interval_ticks,
    uint64_t current_tick)
{
    scheduler = LiveCheckpointScheduler{};
    scheduler.target_path = std::move(target_path);
    scheduler.interval_ticks = interval_ticks;
    scheduler.last_checkpoint_tick = current_tick;
    scheduler.enabled = !scheduler.target_path.empty();
}

void request_live_checkpoint(LiveCheckpointScheduler& scheduler) noexcept
{
    scheduler.manual_requested = true;
    scheduler.dirty = true;
}

void mark_live_checkpoint_dirty(LiveCheckpointScheduler& scheduler) noexcept
{
    scheduler.dirty = true;
}

LiveCheckpointTickStatus tick_live_checkpoint_scheduler(LiveCheckpointScheduler& scheduler,
    const SimRuntime& runtime,
    LiveCheckpointWriter& writer,
    std::string& diagnostic)
{
    diagnostic.clear();
    if (!scheduler.enabled
        || scheduler.target_path.empty()
        || !runtime.initialized
        || !runtime.world.initialized
        || runtime.world.mode != RunMode::live_game) {
        return LiveCheckpointTickStatus::disabled;
    }

    const uint64_t tick = runtime.world.clock.current_tick;
    const bool tick_advanced = tick > scheduler.last_checkpoint_tick;
    const bool periodic_due = scheduler.interval_ticks > 0
        && tick >= scheduler.last_checkpoint_tick
        && (tick - scheduler.last_checkpoint_tick) >= scheduler.interval_ticks
        && (scheduler.dirty || tick_advanced);

    if (!periodic_due && !scheduler.manual_requested) {
        return LiveCheckpointTickStatus::idle;
    }

    // Fast path: check writer availability BEFORE paying owner-thread capture cost.
    {
        std::lock_guard<std::mutex> lock(writer.mutex);
        if (!writer.running || writer.stop_requested || writer.has_pending || writer.working) {
            if (writer.running && !writer.stop_requested && (writer.has_pending || writer.working)) {
                ++writer.stats.busy_rejected_count;
            }
            return LiveCheckpointTickStatus::deferred_busy;
        }
    }

    LiveCheckpointSnapshot snapshot;
    uint64_t capture_ns = 0;
    if (!capture_live_checkpoint(runtime, snapshot, &capture_ns)) {
        diagnostic = "Failed to capture live checkpoint snapshot (world state exceeds checkpoint caps)";
        return LiveCheckpointTickStatus::capture_failed;
    }
    scheduler.last_capture_ns = capture_ns;

    if (!try_submit_live_checkpoint(writer, std::move(snapshot), scheduler.target_path)) {
        return LiveCheckpointTickStatus::deferred_busy;
    }

    scheduler.last_checkpoint_tick = tick;
    scheduler.has_checkpointed = true;
    scheduler.manual_requested = false;
    scheduler.dirty = false;
    return LiveCheckpointTickStatus::submitted;
}

bool flush_live_checkpoint_shutdown(LiveCheckpointScheduler& scheduler,
    const SimRuntime& runtime,
    LiveCheckpointWriter& writer,
    std::string& diagnostic,
    uint64_t* out_bytes_written,
    uint64_t* out_write_ns)
{
    diagnostic.clear();
    // Always drain and stop the background writer first so two writers never overlap.
    stop_live_checkpoint_writer(writer);

    if (!scheduler.enabled
        || scheduler.target_path.empty()
        || !runtime.initialized
        || !runtime.world.initialized
        || runtime.world.mode != RunMode::live_game) {
        diagnostic = "Live checkpoint shutdown flush requires an enabled live_game scheduler";
        return false;
    }

    LiveCheckpointSnapshot snapshot;
    uint64_t capture_ns = 0;
    if (!capture_live_checkpoint(runtime, snapshot, &capture_ns)) {
        diagnostic = "Failed to capture final live checkpoint snapshot on shutdown";
        return false;
    }
    scheduler.last_capture_ns = capture_ns;

    if (!write_live_checkpoint_file_sync(snapshot, scheduler.target_path, diagnostic,
            out_bytes_written, out_write_ns)) {
        return false;
    }

    scheduler.last_checkpoint_tick = runtime.world.clock.current_tick;
    scheduler.has_checkpointed = true;
    scheduler.manual_requested = false;
    scheduler.dirty = false;
    return true;
}

} // namespace nw::server
