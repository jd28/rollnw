#include "browser_catalog.hpp"

#include "../kernel/Strings.hpp"
#include "../objects/Area.hpp"
#include "../objects/Creature.hpp"
#include "../objects/Door.hpp"
#include "../objects/Encounter.hpp"
#include "../objects/Item.hpp"
#include "../objects/Placeable.hpp"
#include "../objects/Sound.hpp"
#include "../objects/Store.hpp"
#include "../objects/Trigger.hpp"
#include "../objects/Waypoint.hpp"
#include "../resources/ResourceManager.hpp"
#include "../resources/StaticDirectory.hpp"
#include "../util/error_context.hpp"
#include "../util/platform.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace nw::server {
namespace {
using Json = nlohmann::json;
bool startup_resource(ResourceType::type type)
{
    switch (type) {
    case ResourceType::caf:
    case ResourceType::are:
    case ResourceType::git:
    case ResourceType::gic:
    case ResourceType::utc:
    case ResourceType::uti:
    case ResourceType::utd:
    case ResourceType::ute:
    case ResourceType::utp:
    case ResourceType::uts:
    case ResourceType::utm:
    case ResourceType::utt:
    case ResourceType::utw:
    case ResourceType::dlg:
    case ResourceType::bic:
    case ResourceType::jrl:
    case ResourceType::nss:
    case ResourceType::ncs:
    case ResourceType::ndb:
    case ResourceType::wav:
    case ResourceType::bmu:
        return false;
    default:
        return true;
    }
}
std::string label(const std::filesystem::path& path, ResourceType::type type)
{
    switch (type) {
    case ResourceType::caf:
    case ResourceType::are:
        return Area::get_name_from_file(path);
    case ResourceType::utc:
        return Creature::get_name_from_file(path);
    case ResourceType::uti:
        return Item::get_name_from_file(path);
    case ResourceType::utd:
        return Door::get_name_from_file(path);
    case ResourceType::ute:
        return Encounter::get_name_from_file(path);
    case ResourceType::utp:
        return Placeable::get_name_from_file(path);
    case ResourceType::uts:
        return Sound::get_name_from_file(path);
    case ResourceType::utm:
        return Store::get_name_from_file(path);
    case ResourceType::utt:
        return Trigger::get_name_from_file(path);
    case ResourceType::utw:
        return Waypoint::get_name_from_file(path);
    default:
        return {};
    }
}

std::string tiles(ResourceData data)
{
    ERRARE("[server/catalog] map resource='{}' bytes={}", data.name.resref.view(), data.bytes.size());
    try {
        const auto j = Json::parse(data.bytes.string_view());
        const Json out = {{"width", j.at("width")}, {"height", j.at("height")}, {"tileset", j.at("tileset")}, {"tiles", j.at("tiles")}};
        return out.dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}
std::string source_bytes(const BrowserCatalog& catalog, uint32_t id, uint32_t offset, uint32_t count)
{
    ERRARE("[server/catalog] read id={} offset={} count={} resources={}", id, offset, count, catalog.resources.size());
    try {
        if (!id || id > catalog.resources.size() || catalog.sources.size() != catalog.resources.size()) {
            throw std::runtime_error(error_with_context("Unknown catalog resource"));
        }
        const auto& row = catalog.resources[id - 1];
        ERRARE("[server/catalog] resource='{}' size={}", std::string_view{row.path}, row.size);
        if (row.format == "deleted") {
            throw std::runtime_error(error_with_context("Catalog resource was deleted"));
        }
        if (row.format == "gff") {
            throw std::runtime_error(error_with_context("Native JSON project resource required; import this resource before opening it"));
        }
        const auto& source = catalog.sources[id - 1];
        if (offset > row.size || count > row.size - offset) { throw std::runtime_error(error_with_context("Invalid catalog extent")); }
        if (!source.path.empty()) {
            const auto unchanged = [&] {
                return std::filesystem::last_write_time(source.path) == source.modified && std::filesystem::file_size(source.path) == row.size;
            };
            if (!unchanged()) { throw std::runtime_error(error_with_context("Module changed; restart server to refresh catalog")); }
            std::string bytes(count, '\0');
            std::ifstream file{source.path, std::ios::binary};
            file.seekg(offset);
            if (!file.read(bytes.data(), count) || !unchanged()) { throw std::runtime_error(error_with_context("Cannot read unchanged module resource")); }
            return bytes;
        }
        if (row.format == "tiles") { return source.derived.substr(offset, count); }
        if (!catalog.container || !source.key) { throw std::runtime_error(error_with_context("Catalog source unavailable")); }
        const auto data = catalog.container->demand(source.key, row.size);
        if (data.bytes.size() != row.size) { throw std::runtime_error(error_with_context("Module resource size changed")); }
        return std::string{data.bytes.string_view().substr(offset, count)};
    } catch (const std::filesystem::filesystem_error& ex) {
        const std::string_view message = ex.what();
        throw std::runtime_error(error_with_context(
            message.starts_with("filesystem error") ? std::string{message} : std::string{"filesystem error: "} + ex.what()));
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}
} // namespace

PreparedCatalogUpdates::PreparedCatalogUpdates(PreparedCatalogUpdates&& other) noexcept { *this = std::move(other); }
PreparedCatalogUpdates& PreparedCatalogUpdates::operator=(PreparedCatalogUpdates&& other) noexcept
{
    if (this != &other) {
        owner_ = std::exchange(other.owner_, nullptr);
        resources_ = other.resources_;
        sources_ = other.sources_;
        container_ = other.container_;
        size_ = other.size_;
        epoch_ = other.epoch_;
        patch_ = std::move(other.patch_);
        wire_ = std::move(other.wire_);
        rows_ = std::move(other.rows_);
    }
    return *this;
}

bool PreparedCatalogUpdates::belongs_to(const BrowserCatalog& catalog) const noexcept
{
    return ready() && owner_ == &catalog && catalog.lifetime.value && epoch_ == catalog.lifetime.value
        && patch_.world == catalog.world && patch_.generation == catalog.generation
        && patch_.previous_revision == catalog.content_revision
        && resources_ == catalog.resources.data() && sources_ == catalog.sources.data()
        && size_ == catalog.resources.size() && size_ == catalog.sources.size() && container_ == catalog.container;
}

bool prepare_catalog_updates(const BrowserCatalog& catalog, std::span<const ResourcePatchRow> input,
    PreparedCatalogUpdates& output, std::string& error, std::span<const CatalogDerivedUpdate> derived)
{
    ERRARE("[server/catalog] prepare metadata world={} namespace={} revision={} rows={}",
        catalog.world, catalog.generation, catalog.content_revision, input.size());
    error.clear();
    try {
        require_with_context(catalog.world && catalog.generation && catalog.lifetime.value && catalog.content_revision
                && catalog.content_revision != UINT64_MAX && !catalog.resources.empty()
                && catalog.resources.size() <= browser_catalog_limit && catalog.sources.size() == catalog.resources.size()
                && valid_resource_patches(input),
            "Invalid catalog metadata publication batch/epoch");
        require_with_context(derived.size() <= input.size(), "Too many derived catalog replacements");
        size_t replacement_bytes = 0;
        for (size_t i = 0; i < derived.size(); ++i) {
            const auto& replacement = derived[i];
            ERRARE("[server/catalog] replacement resource={} bytes={}", replacement.id, replacement.bytes.size());
            const auto update = std::ranges::find(input, replacement.id, &ResourcePatchRow::id);
            require_with_context(update != input.end() && update->content_changed
                    && !replacement.bytes.empty() && replacement.bytes.size() == update->size
                    && replacement.bytes.size() <= catalog_read_bytes_limit - replacement_bytes,
                "Invalid derived catalog replacement size or target");
            for (size_t prior = 0; prior < i; ++prior) {
                require_with_context(derived[prior].id != replacement.id, "Duplicate derived catalog replacement");
            }
            replacement_bytes += replacement.bytes.size();
        }
        PreparedCatalogUpdates staged;
        staged.patch_.kind = BrowserMessageKind::resource_patch;
        staged.patch_.world = catalog.world;
        staged.patch_.generation = catalog.generation;
        staged.patch_.previous_revision = catalog.content_revision;
        staged.patch_.content_revision = catalog.content_revision + 1;
        staged.patch_.patches.assign(input.begin(), input.end());
        const bool encoded = encode_browser_messages({&staged.patch_, 1}, {&staged.wire_, 1});
        require_with_context(encoded, "Invalid or oversized catalog metadata patch");
        staged.rows_.reserve(input.size());
        for (const auto& update : input) {
            ERRARE("[server/catalog] prepare resource={} size={} changed={}", update.id, update.size, update.content_changed);
            require_with_context(update.id && update.id <= catalog.resources.size(), "Catalog patch names an unknown resource");
            const auto& before = catalog.resources[update.id - 1];
            const auto& source = catalog.sources[update.id - 1];
            require_with_context(before.id == update.id && valid_catalog_path(before.path), "Catalog patch resource identity is invalid");
            const auto replacement = std::ranges::find(derived, update.id, &CatalogDerivedUpdate::id);
            if (replacement != derived.end()) {
                require_with_context(before.format == "tiles" && source.path.empty() && !source.derived.empty(),
                    "Derived catalog replacement requires an existing synthetic tile source");
            } else if (update.content_changed) {
                require_with_context(!source.path.empty(), "Catalog content publication requires a path-backed resource");
                if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(source.path))) {
                    require_with_context(false, fmt::format("Catalog source '{}' is not a regular file before metadata preparation", before.path));
                }
                const auto size = std::filesystem::file_size(source.path);
                if (size != before.size) {
                    require_with_context(false, fmt::format("Catalog source '{}' changed before metadata preparation: expected {} bytes, found {}", before.path, before.size, size));
                }
                if (std::filesystem::last_write_time(source.path) != source.modified) {
                    require_with_context(false, fmt::format("Catalog source '{}' modification time changed before metadata preparation", before.path));
                }
            } else {
                require_with_context(update.size == before.size, "Label-only catalog publication cannot change resource size");
            }
            staged.rows_.push_back({before, source.path, source.modified, source.key, source.derived.size()});
            if (replacement != derived.end()) { staged.rows_.back().replacement.assign(replacement->bytes); }
        }
        staged.owner_ = &catalog;
        staged.resources_ = catalog.resources.data();
        staged.sources_ = catalog.sources.data();
        staged.container_ = catalog.container;
        staged.size_ = catalog.resources.size();
        staged.epoch_ = catalog.lifetime.value;
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_catalog_updates(BrowserCatalog& catalog, PreparedCatalogUpdates&& prepared, std::string& error)
{
    ERRARE("[server/catalog] publish metadata world={} namespace={} revision={}",
        catalog.world, catalog.generation, catalog.content_revision);
    error.clear();
    try {
        require_with_context(prepared.belongs_to(catalog),
            "Stale catalog metadata publication receiver/epoch");
        std::array<std::filesystem::file_time_type, browser_patch_limit> modified;
        for (size_t i = 0; i < prepared.rows_.size(); ++i) {
            const auto& update = prepared.patch_.patches[i];
            const auto& saved = prepared.rows_[i];
            const auto& row = catalog.resources[update.id - 1];
            const auto& source = catalog.sources[update.id - 1];
            ERRARE("[server/catalog] finish resource={} bytes={} changed={}", update.id, update.size, update.content_changed);
            const auto& before = saved.before;
            require_with_context(row.id == before.id && row.size == before.size && row.type == before.type && row.path == before.path
                    && row.name == before.name && row.format == before.format && row.startup == before.startup
                    && source.path == saved.path && source.modified == saved.modified && source.key == saved.key
                    && source.derived.size() == saved.derived_bytes,
                "Catalog metadata changed during prepared publication");
            modified[i] = source.modified;
            if (update.content_changed && saved.replacement.empty()) {
                require_with_context(std::filesystem::is_regular_file(std::filesystem::symlink_status(source.path))
                        && std::filesystem::file_size(source.path) == update.size,
                    "Published catalog source does not match prepared size");
                modified[i] = std::filesystem::last_write_time(source.path);
            }
        }
        // All fallible filesystem observations precede this fixed metadata pass.
        // Strings already own their storage; the namespace and key borrows stay.
        for (size_t i = 0; i < prepared.rows_.size(); ++i) {
            auto& update = prepared.patch_.patches[i];
            auto& row = catalog.resources[update.id - 1];
            row.name.swap(update.name);
            row.size = update.size;
            catalog.sources[update.id - 1].modified = modified[i];
            if (!prepared.rows_[i].replacement.empty()) {
                catalog.sources[update.id - 1].derived.swap(prepared.rows_[i].replacement);
            }
        }
        catalog.content_revision = prepared.patch_.content_revision;
        prepared.owner_ = nullptr;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool rebind_browser_catalog_container(BrowserCatalog& catalog, std::string& error)
{
    ERRARE("[server/catalog] rebind container world={} resources={}", catalog.world, catalog.resources.size());
    error.clear();
    try {
        auto* container = kernel::resman().module_container();
        const auto* directory = dynamic_cast<const StaticDirectory*>(container);
        require_with_context(catalog.world && catalog.generation && directory && catalog.sources.size() == catalog.resources.size(),
            "Catalog container rebind requires a live directory-backed module");
        std::unordered_map<std::string, const ContainerKey*> keys;
        keys.reserve(directory->size());
        container->visit([&](Resource, const ContainerKey* key) {
            const auto* entry = static_cast<const nw::detail::StaticDirectoryKey*>(key);
            if (entry) { keys.emplace(entry->path, key); }
        });
        std::vector<const ContainerKey*> rebound(catalog.sources.size(), nullptr);
        for (size_t i = 0; i < catalog.sources.size(); ++i) {
            if (catalog.resources[i].format == "deleted" || catalog.sources[i].path.empty()) { continue; }
            auto found = keys.find(path_to_string(catalog.sources[i].path));
            if (found == keys.end()) {
                found = keys.find(path_to_string(std::filesystem::weakly_canonical(catalog.sources[i].path)));
            }
            if (found != keys.end()) { rebound[i] = found->second; }
        }
        catalog.container = container;
        for (size_t i = 0; i < catalog.sources.size(); ++i) {
            catalog.sources[i].key = rebound[i];
        }
        catalog.lifetime.advance();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_catalog_topology(BrowserCatalog& catalog, std::span<const ResourcePatchRow> patches,
    std::span<const CatalogResource> added_meta, std::span<const CatalogSource> added_sources,
    std::span<const uint32_t> removed_ids, std::span<const CatalogDerivedUpdate> derived,
    std::string& wire_out, std::string& error)
{
    ERRARE("[server/catalog] publish topology world={} rev={} patches={} added={} removed={}",
        catalog.world, catalog.content_revision, patches.size(), added_meta.size(), removed_ids.size());
    error.clear();
    wire_out.clear();
    try {
        const size_t total_changes = patches.size() + added_meta.size() + removed_ids.size();
        require_with_context(catalog.world && catalog.generation && catalog.lifetime.value
                && catalog.content_revision && catalog.content_revision != UINT64_MAX
                && catalog.sources.size() == catalog.resources.size()
                && added_meta.size() == added_sources.size()
                && total_changes > 0 && total_changes <= browser_patch_limit
                && catalog.resources.size() + added_meta.size() <= browser_catalog_limit,
            "Invalid catalog topology publication batch or limits");
        if (!patches.empty()) {
            require_with_context(valid_resource_patches(patches), "Invalid catalog patch rows");
        }
        require_with_context(derived.size() <= patches.size(), "Too many derived catalog replacements");
        for (size_t i = 0; i < derived.size(); ++i) {
            const auto& rep = derived[i];
            const auto found = std::ranges::find(patches, rep.id, &ResourcePatchRow::id);
            require_with_context(found != patches.end() && found->content_changed && !rep.bytes.empty()
                    && rep.bytes.size() == found->size && rep.bytes.size() <= catalog_read_bytes_limit,
                "Invalid derived catalog replacement");
            for (size_t prior = 0; prior < i; ++prior) {
                require_with_context(derived[prior].id != rep.id, "Duplicate derived catalog replacement");
            }
        }
        std::vector<std::filesystem::file_time_type> patch_mtimes(patches.size());
        for (size_t i = 0; i < patches.size(); ++i) {
            const auto& row = patches[i];
            require_with_context(row.id && row.id <= catalog.resources.size(), "Patch names unknown resource");
            const auto& current = catalog.resources[row.id - 1];
            const auto& src = catalog.sources[row.id - 1];
            require_with_context(current.format != "deleted", "Cannot patch deleted resource");
            const auto rep = std::ranges::find(derived, row.id, &CatalogDerivedUpdate::id);
            if (rep != derived.end()) {
                require_with_context(current.format == "tiles" && src.path.empty(), "Derived replacement requires synthetic tile resource");
                patch_mtimes[i] = src.modified;
            } else if (row.content_changed) {
                require_with_context(!src.path.empty() && std::filesystem::is_regular_file(std::filesystem::symlink_status(src.path))
                        && std::filesystem::file_size(src.path) == row.size,
                    "Patched catalog file missing or size mismatch");
                patch_mtimes[i] = std::filesystem::last_write_time(src.path);
            } else {
                require_with_context(row.size == current.size, "Label-only patch cannot change size");
                patch_mtimes[i] = src.modified;
            }
        }
        for (size_t i = 0; i < removed_ids.size(); ++i) {
            const auto id = removed_ids[i];
            require_with_context(id && id <= catalog.resources.size() && catalog.resources[id - 1].format != "deleted"
                    && std::ranges::find(removed_ids.first(i), id) == removed_ids.begin() + i
                    && std::ranges::none_of(patches, [&](const auto& p) { return p.id == id; }),
                "Invalid or duplicate removed catalog ID");
        }
        BrowserMessage msg;
        msg.kind = BrowserMessageKind::resource_patch;
        msg.world = catalog.world;
        msg.generation = catalog.generation;
        msg.previous_revision = catalog.content_revision;
        msg.content_revision = catalog.content_revision + 1;
        msg.patches.assign(patches.begin(), patches.end());
        msg.added.reserve(added_meta.size());
        const uint32_t base_id = static_cast<uint32_t>(catalog.resources.size());
        for (size_t i = 0; i < added_meta.size(); ++i) {
            CatalogResource r = added_meta[i];
            r.id = base_id + static_cast<uint32_t>(i) + 1;
            require_with_context(r.format != "deleted" && valid_catalog_path(r.path), "Invalid added catalog row");
            msg.added.push_back(std::move(r));
        }
        msg.removed.assign(removed_ids.begin(), removed_ids.end());
        std::string encoded;
        require_with_context(encode_browser_messages({&msg, 1}, {&encoded, 1}), "Failed to encode catalog topology patch");

        // All validation and encoding succeeded; commit atomically to catalog.
        std::vector<CatalogResource> next_added = msg.added;
        std::vector<CatalogSource> next_sources(added_sources.begin(), added_sources.end());
        catalog.resources.reserve(catalog.resources.size() + next_added.size());
        catalog.sources.reserve(catalog.sources.size() + next_sources.size());
        for (size_t i = 0; i < patches.size(); ++i) {
            const auto& row = patches[i];
            auto& target = catalog.resources[row.id - 1];
            target.name = row.name;
            target.size = row.size;
            catalog.sources[row.id - 1].modified = patch_mtimes[i];
            const auto rep = std::ranges::find(derived, row.id, &CatalogDerivedUpdate::id);
            if (rep != derived.end()) { catalog.sources[row.id - 1].derived.assign(rep->bytes); }
        }
        for (auto id : removed_ids) {
            auto& target = catalog.resources[id - 1];
            target.format = "deleted";
            target.size = 0;
            target.startup = false;
            catalog.sources[id - 1] = {};
        }
        for (size_t i = 0; i < next_added.size(); ++i) {
            catalog.resources.push_back(std::move(next_added[i]));
            catalog.sources.push_back(std::move(next_sources[i]));
        }
        catalog.content_revision = msg.content_revision;
        catalog.lifetime.advance();
        wire_out = std::move(encoded);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_browser_catalog(BrowserCatalog& catalog, uint64_t world, std::string& error)
{
    ERRARE("[server/catalog] build world={}", world);
    error.clear();
    BrowserCatalog next;
    next.world = world;
    next.container = kernel::resman().module_container();
    if (!world || !next.container) {
        error = error_with_context("Module container unavailable");
        return false;
    }
    try {
        const auto* directory = dynamic_cast<const StaticDirectory*>(next.container);
        next.container->visit([&](Resource resource, const ContainerKey* key) {
            if (next.resources.size() >= browser_catalog_limit) { throw std::runtime_error(error_with_context("Module catalog exceeds resource limit")); }
            CatalogSource source;
            source.key = key;
            CatalogResource row;
            row.id = static_cast<uint32_t>(next.resources.size() + 1);
            row.type = static_cast<uint32_t>(resource.type);
            row.startup = startup_resource(resource.type);
            row.path = resource.filename();
            ERRARE("[server/catalog] enumerate resource='{}' id={}", resource.resref.view(), row.id);
            try {
                if (directory) {
                    // StaticDirectory exposes keys for duplicate resource names, too.
                    source.path = static_cast<const nw::detail::StaticDirectoryKey*>(key)->path;
                    row.path = std::filesystem::relative(source.path, directory->path()).generic_string();
                    ERRARE("[server/catalog] resource path='{}'", std::string_view{row.path});
                    if (!valid_catalog_path(row.path)) { throw std::runtime_error(error_with_context("Module resource is outside its container")); }
                    source.modified = std::filesystem::last_write_time(source.path);
                    const auto size = std::filesystem::file_size(source.path);
                    ERRARE("[server/catalog] actual_bytes={} limit={}", size, browser_resource_limit);
                    if (size > browser_resource_limit) { throw std::runtime_error(error_with_context("Module resource exceeds 256 MiB transfer limit")); }
                    row.size = static_cast<uint32_t>(size);
                    if (row.path.ends_with(".json")) { row.name = label(source.path, resource.type); }
                } else {
                    auto data = next.container->demand(key);
                    ERRARE("[server/catalog] actual_bytes={} limit={}", data.bytes.size(), browser_resource_limit);
                    if (data.bytes.size() > browser_resource_limit) { throw std::runtime_error(error_with_context("Module resource exceeds transfer limit")); }
                    row.size = static_cast<uint32_t>(data.bytes.size());
                }
                if (row.name.empty()) { row.name = std::string{resource.resref.view()}; }
                std::replace_if(row.name.begin(), row.name.end(), [](unsigned char c) { return c < 32 || c == 127; }, ' ');
                if (row.name.size() > 512) {
                    size_t end = 512;
                    while (end && (static_cast<unsigned char>(row.name[end]) & 0xc0) == 0x80) {
                        --end;
                    }
                    row.name.resize(end);
                }
                row.format = row.path.ends_with(".json") ? "json"
                                                         : (ResourceType::check_category(ResourceType::gff_archive, resource.type) ? "gff" : "binary");
                if (row.format == "gff") { row.startup = false; }
                next.resources.push_back(row);
                next.sources.push_back(std::move(source));
                if (resource.type == ResourceType::caf && row.format == "json") {
                    CatalogSource map;
                    map.derived = tiles(next.container->demand(key));
                    CatalogResource map_row{static_cast<uint32_t>(next.resources.size() + 1), static_cast<uint32_t>(map.derived.size()),
                        row.type, row.path + ".tiles", row.name, "tiles", false};
                    next.resources.push_back(std::move(map_row));
                    next.sources.push_back(std::move(map));
                }
            } catch (const std::exception& ex) {
                throw std::runtime_error(error_with_context(ex.what()));
            }
        });
        if (next.resources.empty() || next.resources.size() > browser_catalog_limit) { throw std::runtime_error(error_with_context("Invalid catalog size")); }
        catalog = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool read_catalog_resources(const BrowserCatalog& catalog, std::span<const uint32_t> ids,
    std::span<std::string> output, std::string& error)
{
    ERRARE("[server/catalog] native read count={} output={} limit={}", ids.size(), output.size(), browser_request_limit);
    error.clear();
    try {
        if (ids.size() != output.size() || ids.size() > browser_request_limit) { throw std::runtime_error(error_with_context("Invalid catalog read batch")); }
        size_t total = 0;
        for (auto id : ids) {
            if (!id || id > catalog.resources.size()) { throw std::runtime_error(error_with_context("Unknown catalog resource")); }
            const auto& row = catalog.resources[id - 1];
            ERRARE("[server/catalog] resource='{}' size={}", std::string_view{row.path}, row.size);
            if (row.format == "tiles" || row.size > catalog_read_bytes_limit - total) { throw std::runtime_error(error_with_context("Catalog native read exceeds 16 MiB or names synthetic data")); }
            total += row.size;
        }
        std::array<std::string, browser_request_limit> staged;
        for (size_t i = 0; i < ids.size(); ++i) {
            staged[i] = source_bytes(catalog, ids[i], 0, catalog.resources[ids[i] - 1].size);
        }
        for (size_t i = 0; i < ids.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool serve_browser_requests(const BrowserCatalog& catalog, std::span<const BrowserMessage> input,
    std::span<BrowserMessage> output, std::string& error)
{
    ERRARE("[server/catalog] serve count={} output={} world={} generation={}", input.size(), output.size(), catalog.world, catalog.generation);
    error.clear();
    if (input.size() != output.size()) {
        error = error_with_context("Browser batch capacity mismatch");
        return false;
    }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        output[i] = {};
        try {
            const auto& request = input[i];
            ERRARE("[server/catalog] batch={} request={} kind={} world={} generation={} offset={}", i, request.request, static_cast<int>(request.kind), request.world, request.generation, request.offset);
            if (!request.request || request.world != catalog.world || request.generation != catalog.generation
                || !request.content_revision || request.content_revision > catalog.content_revision
                || (request.kind != BrowserMessageKind::catalog_request && request.kind != BrowserMessageKind::resources_request)) {
                throw std::runtime_error(error_with_context("Stale catalog namespace or invalid content revision/direction"));
            }
            BrowserMessage reply;
            reply.world = catalog.world;
            reply.generation = catalog.generation;
            reply.request = request.request;
            reply.content_revision = catalog.content_revision;
            if (request.content_revision < catalog.content_revision) {
                reply.kind = BrowserMessageKind::resource_retry;
                reply.previous_revision = request.content_revision;
                output[i] = std::move(reply);
                continue;
            }
            if (request.kind == BrowserMessageKind::catalog_request) {
                if (request.offset >= catalog.resources.size()) { throw std::runtime_error(error_with_context("Catalog offset out of range")); }
                reply.kind = BrowserMessageKind::catalog;
                reply.offset = request.offset;
                reply.total = static_cast<uint32_t>(catalog.resources.size());
                const auto end = std::min(catalog.resources.size(), size_t{request.offset} + browser_page_size);
                reply.catalog.reserve(end - request.offset);
                for (size_t row = request.offset; row < end; ++row) {
                    reply.catalog.push_back(catalog.resources[row]);
                }
            } else if (request.kind == BrowserMessageKind::resources_request && !request.resources.empty() && request.resources.size() <= browser_request_limit) {
                reply.kind = BrowserMessageKind::chunks;
                for (const auto& r : request.resources) {
                    ERRARE("[server/catalog] resource id={} offset={}", r.id, r.offset);
                    if (!r.id || r.id > catalog.resources.size()) { throw std::runtime_error(error_with_context("Unknown catalog resource")); }
                    const auto& row = catalog.resources[r.id - 1];
                    ERRARE("[server/catalog] resource='{}' size={}", std::string_view{row.path}, row.size);
                    if (r.offset > row.size || (r.offset == row.size && row.size)) { throw std::runtime_error(error_with_context("Resource offset out of range")); }
                    const auto count = std::min(row.size - r.offset, browser_chunk_size / static_cast<uint32_t>(request.resources.size()));
                    ResourceChunk chunk{r.id, r.offset, source_bytes(catalog, r.id, r.offset, count)};
                    reply.chunks.push_back(std::move(chunk));
                }
            } else {
                throw std::runtime_error(error_with_context("Invalid browser request"));
            }
            output[i] = std::move(reply);
        } catch (const std::exception& ex) {
            error = error_with_context(ex.what());
            valid = false;
        }
    }
    return valid;
}
} // namespace nw::server
