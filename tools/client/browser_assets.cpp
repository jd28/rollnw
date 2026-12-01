#include "browser_assets.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/resources/StaticDirectory.hpp>

#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace nw::toolset {
namespace {
void require(bool value, std::string_view diagnostic)
{
    if (!value) { throw std::runtime_error(std::string{diagnostic}); }
}

void check_session(const BrowserSession& session)
{
    require(session.phase == BrowserPhase::ready, "Asset acquisition requires a ready connection");
    require(session.dependencies.world && session.generation && !session.directory.empty()
            && session.catalog.size() <= server::browser_catalog_limit
            && session.complete.size() == session.catalog.size() && session.published.size() == session.catalog.size(),
        "Invalid asset catalog state");
}

void check_resources(const BrowserSession& session, const ResourceManager& resources)
{
    require(resources.is_frozen() && resources.module_container()
            && dynamic_cast<const StaticDirectory*>(resources.module_container())
            && std::filesystem::equivalent(resources.module_container()->path(), session.resources_path),
        "Asset acquisition requires the active session module registry");
}

void check_scope(const BrowserSession& session, const BrowserAssets& assets)
{
    check_session(session);
    require(assets.world == session.dependencies.world && assets.catalog_generation == session.generation
            && assets.service_generation == kernel::services().generation()
            && assets.session_directory == session.directory,
        "Stale asset acquisition scope");
    require(assets.resources.size() <= browser_asset_batch_limit && assets.module_bytes <= server::browser_resource_limit,
        "Invalid asset acquisition bounds");
    uint32_t previous = 0;
    uint64_t bytes = 0;
    for (const auto id : assets.resources) {
        require(id > previous && id <= session.catalog.size() && session.catalog[id - 1].id == id
                && session.catalog[id - 1].format != "tiles",
            "Invalid acquired catalog identity");
        previous = id;
        bytes += session.catalog[id - 1].size;
    }
    require(bytes == assets.module_bytes, "Asset acquisition size changed");
}
} // namespace

bool validate_browser_asset_index(const BrowserSession& session, const ResourceManager& resources,
    const BrowserAssetIndex& index, std::string& error)
{
    error.clear();
    try {
        check_scope(session, index.scope);
        check_resources(session, resources);
        require(index.scope.resource_generation == resources.generation(), "Resource registry changed during asset acquisition");
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool index_browser_assets(const BrowserSession& session, const ResourceManager& resources,
    BrowserAssetIndex& output, std::string& error)
{
    error.clear();
    try {
        check_session(session);
        check_resources(session, resources);
        BrowserAssetIndex next;
        next.scope = {session.dependencies.world, session.generation, kernel::services().generation(),
            resources.generation(), session.directory, {}, 0};
        next.entries.reserve(session.catalog.size());
        for (size_t i = 0; i < session.catalog.size(); ++i) {
            const auto& row = session.catalog[i];
            require(row.id == i + 1 && row.size <= server::browser_resource_limit
                    && server::valid_catalog_path(row.path),
                "Invalid asset catalog row");
            if (row.format == "tiles") { continue; }
            const auto key = Resource::from_path(row.path);
            require(key.valid() && row.type == static_cast<uint32_t>(key.type), "Asset catalog type does not match its resource key");
            next.entries.push_back({std::string{key.resref.view()}, key.type, row.id});
        }
        std::ranges::sort(next.entries, [](const auto& a, const auto& b) {
            return std::tie(a.name, a.type, a.catalog) < std::tie(b.name, b.type, b.catalog);
        });
        const auto duplicate = std::unique(next.entries.begin(), next.entries.end(), [](const auto& a, const auto& b) {
            return a.name == b.name && a.type == b.type;
        });
        next.entries.erase(duplicate, next.entries.end());
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool locate_browser_assets(const BrowserSession& session, const ResourceManager& resources,
    const BrowserAssetIndex& index, std::span<const Resource> keys,
    std::span<BrowserAssetLocation> output, std::string& error)
{
    if (!validate_browser_asset_index(session, resources, index, error)) { return false; }
    try {
        require(keys.size() <= browser_asset_batch_limit && keys.size() == output.size(), "Invalid asset lookup batch capacity");
        std::vector<BrowserAssetLocation> next;
        next.reserve(keys.size());
        for (const auto key : keys) {
            require(key.valid() && key.resref.length() <= Resref::maximum_size, "Invalid requested asset key");
            const auto found = std::lower_bound(index.entries.begin(), index.entries.end(), key, [](const auto& row, Resource value) {
                return std::tuple{std::string_view{row.name}, row.type} < std::tuple{value.resref.view(), value.type};
            });
            if (found != index.entries.end() && found->name == key.resref.view() && found->type == key.type
                && resources.module_can_override(key)) {
                next.push_back({found->catalog, true});
            } else {
                const auto* source = resources.resource_container(key);
                next.push_back({0, source && source != resources.module_container()});
            }
        }
        std::ranges::copy(next, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool read_browser_assets(const BrowserSession& session, const ResourceManager& resources,
    const BrowserAssetIndex& index, std::span<const Resource> keys,
    std::span<ResourceData> output, std::string& error)
{
    error.clear();
    try {
        require(keys.size() <= browser_asset_batch_limit && keys.size() == output.size(), "Invalid asset read batch capacity");
        std::vector<BrowserAssetLocation> locations(keys.size());
        if (!locate_browser_assets(session, resources, index, keys, locations, error)) { return false; }
        bool pending = false;
        uint64_t bytes = 0;
        for (size_t i = 0; i < keys.size(); ++i) {
            const auto location = locations[i];
            require(location.available, "Required asset is unavailable: " + keys[i].filename());
            if (!location.catalog) { continue; }
            const auto& row = session.catalog[location.catalog - 1];
            require(row.size <= server::browser_resource_limit - bytes, "Asset read batch exceeds 256 MiB");
            bytes += row.size;
            pending |= !session.complete[location.catalog - 1];
        }
        if (pending) { return false; }
        std::vector<ResourceData> next(keys.size());
        for (size_t i = 0; i < keys.size(); ++i) {
            if (locations[i].catalog) {
                const auto& row = session.catalog[locations[i].catalog - 1];
                const auto path = session.resources_path / row.path;
                require(std::filesystem::is_regular_file(path) && std::filesystem::file_size(path) == row.size,
                    "Completed asset cache file changed");
                next[i] = ResourceData::from_file(path);
                require(next[i].bytes.size() == row.size, "Cannot read completed asset cache file");
            } else {
                next[i] = resources.demand(keys[i]);
                require(next[i].bytes.size() <= server::browser_resource_limit - bytes, "Asset read batch exceeds 256 MiB");
                bytes += next[i].bytes.size();
            }
            next[i].name = keys[i];
        }
        std::move(next.begin(), next.end(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool queue_browser_assets(BrowserSession& session, const ResourceManager& resources,
    const BrowserAssetIndex& index, std::span<const Resource> keys, BrowserAssets& output, std::string& error)
{
    error.clear();
    try {
        require(keys.size() <= browser_asset_batch_limit, "Asset request batch exceeds 128 rows");
        std::vector<BrowserAssetLocation> locations(keys.size());
        if (!locate_browser_assets(session, resources, index, keys, locations, error)) { return false; }
        BrowserAssets next = index.scope;
        next.resources.reserve(keys.size());
        for (size_t i = 0; i < keys.size(); ++i) {
            require(locations[i].available, "Required asset is unavailable: " + keys[i].filename());
            if (locations[i].catalog) { next.resources.push_back(locations[i].catalog); }
        }
        std::ranges::sort(next.resources);
        next.resources.erase(std::unique(next.resources.begin(), next.resources.end()), next.resources.end());
        for (const auto id : next.resources) {
            const auto size = session.catalog[id - 1].size;
            require(size <= server::browser_resource_limit - next.module_bytes, "Asset batch exceeds 256 MiB; split the requested keys");
            next.module_bytes += size;
        }
        require(request_browser_resources(session, next.resources), "Cannot queue requested assets");
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool queue_browser_assets(BrowserSession& session, const ResourceManager& resources,
    std::span<const Resource> keys, BrowserAssets& output, std::string& error)
{
    BrowserAssetIndex index;
    return index_browser_assets(session, resources, index, error)
        && queue_browser_assets(session, resources, index, keys, output, error);
}

bool browser_assets_downloaded(const BrowserSession& session, const BrowserAssets& assets, std::string& error)
{
    error.clear();
    try {
        check_scope(session, assets);
        return std::ranges::all_of(assets.resources, [&](const auto id) { return session.complete[id - 1] != 0; });
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool publish_browser_assets(BrowserSession& session, ResourceManager& resources,
    BrowserAssets& assets, std::string& error)
{
    error.clear();
    try {
        check_scope(session, assets);
        check_resources(session, resources);
        require(assets.resource_generation == resources.generation(), "Resource registry changed during asset acquisition; request the batch again");
        require(std::ranges::all_of(assets.resources, [&](const auto id) { return session.complete[id - 1] != 0; }),
            "Requested assets are still loading");
        const bool unpublished = std::ranges::any_of(assets.resources, [&](const auto id) { return !session.published[id - 1]; });
        if (unpublished && !publish_browser_resources(session, resources, error)) { return false; }
        assets.resource_generation = resources.generation();
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace nw::toolset
