#include "browser_icons.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <stdexcept>

namespace nw::toolset {

// Exact format order from the existing icon compositor. Optional missing images
// remain missing; installed winners never enter the module transfer queue.
bool prepare_browser_icon_assets(const BrowserSession& session, const ResourceManager& resources,
    const server::ItemIconViewSnapshot& icons, BrowserIconAssets& demand, std::string& error)
{
    error.clear();
    if (!server::validate_item_icon_views({&icons, 1}, error)) { return false; }
    BrowserAssetIndex index;
    if (!index_browser_assets(session, resources, index, error)) { return false; }
    struct Candidate {
        std::string name;
        ResourceType::type type;
        uint32_t group;
    };
    std::vector<std::pair<std::string, bool>> images;
    const auto image = [&](const std::string& name, bool plt) {
        if (!name.empty()) { images.emplace_back(name, plt); }
    };
    for (const auto& item : icons.icons.items) {
        bool fallback = false;
        for (const auto& layer : std::span{icons.icons.layers}.subspan(item.layers.first, item.layers.count)) {
            image(layer.resource, (layer.flags & ObjectItemIconFlags::plt) != 0);
            if (!fallback && (layer.flags & ObjectItemIconFlags::allow_default) && !layer.fallback.empty()) {
                image(layer.fallback, false);
                fallback = true;
            }
        }
    }
    std::ranges::sort(images);
    images.erase(std::unique(images.begin(), images.end()), images.end());
    std::vector<Candidate> candidates;
    uint32_t group = 0;
    for (const auto& [name, plt] : images) {
        candidates.push_back({name, plt ? ResourceType::plt : ResourceType::dds, group});
        if (!plt) { candidates.push_back({name, ResourceType::tga, group}); }
        ++group;
    }
    std::vector<std::pair<std::string, ResourceType::type>> selected;
    uint32_t chosen = UINT32_MAX;
    for (size_t first = 0; first < candidates.size(); first += browser_asset_batch_limit) {
        const auto count = std::min(browser_asset_batch_limit, candidates.size() - first);
        std::vector<Resource> keys;
        keys.reserve(count);
        for (size_t i = first; i < first + count; ++i) {
            keys.emplace_back(candidates[i].name, candidates[i].type);
        }
        std::vector<BrowserAssetLocation> locations(count);
        if (!locate_browser_assets(session, resources, index, keys, locations, error)) { return false; }
        for (size_t i = 0; i < count; ++i) {
            if (!locations[i].available || chosen == candidates[first + i].group) { continue; }
            selected.emplace_back(keys[i].resref.view(), keys[i].type);
            // Only DDS has a later format candidate to suppress. No image bytes
            // need reading here for PLT or the final TGA candidate.
            if (keys[i].type != ResourceType::dds) { continue; }
            // demand_in_order skips empty data. Publish even empty module winners
            // so a lower-precedence local file cannot accidentally replace them.
            bool nonempty = false;
            if (locations[i].catalog) {
                nonempty = session.catalog[locations[i].catalog - 1].size != 0;
            } else {
                ResourceData data;
                if (!read_browser_assets(session, resources, index, {&keys[i], 1}, {&data, 1}, error)) { return false; }
                nonempty = data.bytes.size() != 0;
            }
            if (nonempty) { chosen = candidates[first + i].group; }
        }
    }
    std::ranges::sort(selected);
    selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
    demand = {};
    demand.index = std::move(index);
    demand.keys = std::move(selected);
    return true;
}

bool acquire_browser_icon_assets(BrowserSession& session, ResourceManager& resources, BrowserIconAssets& demand, std::string& error)
{
    error.clear();
    if (!validate_browser_asset_index(session, resources, demand.index, error)) { return false; }
    if (demand.batch.world && !browser_assets_downloaded(session, demand.batch, error)) { return false; }
    if (demand.offset < demand.keys.size()) {
        const auto count = std::min(browser_asset_batch_limit, demand.keys.size() - demand.offset);
        std::vector<Resource> keys;
        keys.reserve(count);
        for (size_t i = demand.offset; i < demand.offset + count; ++i) {
            keys.emplace_back(demand.keys[i].first, demand.keys[i].second);
        }
        if (!queue_browser_assets(session, resources, demand.index, keys, demand.batch, error)) { return false; }
        demand.offset += count;
        return false;
    }
    return true;
}

namespace {
using Phase = BrowserIconsPhase;
using Kind = server::ViewKind;

bool same_session(const BrowserSession& session, const BrowserViews& views, const BrowserIcons& demand)
{
    return session.dependencies.world == demand.context.world && views.world == demand.context.world
        && session.generation == demand.generation && views.generation == demand.generation
        && session.directory == demand.directory;
}

bool matches(const BrowserView& row, const BrowserIcons& demand)
{
    return row.kind == Kind::item_icons && row.parent == demand.area_request
        && row.inventory_request == demand.source && row.requested_scope == demand.area
        && row.icon_variant == demand.variant && row.icon_items == demand.items;
}

bool release(const BrowserSession& session, BrowserViews& views,
    uint64_t now, BrowserIcons& demand, std::string& error)
{
    demand.images = {};
    demand.icons = {};
    demand.assets = {};
    if (!demand.request || !same_session(session, views, demand)) { return true; }
    const auto row = std::ranges::find(views.rows, demand.request, &BrowserView::request);
    if (row == views.rows.end()) { return true; }
    require_with_context(matches(*row, demand), "Icon cleanup request belongs to another consumer");
    return close_browser_views(views, {&demand.request, 1}, now, error);
}
} // namespace

bool begin_browser_icons(const BrowserSession& session, BrowserViews& views,
    uint64_t source, uint8_t variant, std::span<const ObjectHandle> items,
    uint64_t now, BrowserIcons& output, std::string& error)
{
    ERRARE("[client/icons] begin source={} items={} variant={}", source, items.size(), uint32_t(variant));
    error.clear();
    try {
        require_with_context(output.phase != Phase::reset_required, "Icons require a connection reset");
        require_with_context(session.phase == BrowserPhase::ready && session.dependencies.world == views.world
                && session.generation == views.generation && views.discovered
                && (views.capabilities & server::read_item_icons),
            "Selected icon connection or capability is unavailable");
        require_with_context(!items.empty() && items.size() <= object_list_page_limit
                && variant < ObjectItemIconState::variant_count,
            "Invalid selected icon count or variant");
        std::vector<ObjectHandle> owners(items.size());
        if (!build_browser_inventory_owners(views, source, items, owners, error)) { return false; }
        const auto row = std::ranges::find(views.rows, source, &BrowserView::request);
        require_with_context(row != views.rows.end() && row->phase == BrowserViewPhase::live && !row->cancelled,
            "Selected icon source is not installed");
        BrowserIcons next{.phase = Phase::loading, .context = row->accepted.key.context, .generation = session.generation, .service_generation = kernel::services().generation(), .directory = session.directory, .source = source, .area_request = row->parent, .started_ms = now, .area = row->requested_scope, .variant = variant, .items = {items.begin(), items.end()}};
        if (!cancel_browser_icons(session, views, now, output, error)) { return false; }
        output = std::move(next);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

BrowserIconsPhase advance_browser_icons(BrowserSession& session, BrowserViews& views,
    ItemIconTextureCache& cache, uint64_t now, BrowserIcons& output)
{
    if (output.phase != Phase::loading && output.phase != Phase::installed) { return output.phase; }
    ERRARE("[client/icons] advance source={} request={} world={}", output.source, output.request, output.context.world);
    std::string error;
    try {
        require_with_context(session.phase == BrowserPhase::ready && same_session(session, views, output)
                && kernel::services().generation() == output.service_generation,
            "Selected icon session or services changed");
        const auto source = std::ranges::find(views.rows, output.source, &BrowserView::request);
        const auto area = std::ranges::find(views.rows, output.area_request, &BrowserView::request);
        require_with_context(source != views.rows.end() && source->phase == BrowserViewPhase::live && !source->cancelled
                && (source->kind == Kind::lists || source->kind == Kind::inventory_pages)
                && source->parent == output.area_request && source->requested_scope == output.area
                && source->accepted.key.context == output.context
                && area != views.rows.end() && area->kind == Kind::area && area->phase == BrowserViewPhase::live && !area->cancelled
                && area->accepted.area == output.area && area->accepted.key.context.world == output.context.world
                && area->accepted.key.context.sequence == output.context.sequence,
            "Selected icon source or Area is no longer installed");
        if (!output.request) {
            if (output.phase == Phase::installed) { return output.phase; }
            require_with_context(now >= output.started_ms && now - output.started_ms < server::view_transfer_lease_ms,
                "Selected icons timed out waiting for capacity");
            if (browser_views_waiting(views, Kind::item_icons)) { return output.phase; }
            if (!open_browser_item_icons(session, views, output.source, output.variant, output.items, now, output.request, error)) {
                throw std::runtime_error(error_with_context(error));
            }
            return output.phase;
        }
        const auto row = std::ranges::find(views.rows, output.request, &BrowserView::request);
        require_with_context(row != views.rows.end() && matches(*row, output) && !row->cancelled,
            "Selected icon request was replaced or cancelled");
        require_with_context(row->phase == BrowserViewPhase::opening || row->phase == BrowserViewPhase::receiving
                || row->phase == BrowserViewPhase::ready || row->phase == BrowserViewPhase::applying || row->phase == BrowserViewPhase::live,
            "Selected icon request was rejected, closed or invalidated");
        require_with_context(row->phase == BrowserViewPhase::live
                || (now >= row->progress_ms && now - row->progress_ms < server::view_transfer_lease_ms),
            "Selected icon receipt or installation timed out");
        require_with_context(row->phase == BrowserViewPhase::opening
                || (row->accepted.key.context.world == output.context.world && row->accepted.key.context.sequence == output.context.sequence),
            "Selected icon source sequence changed");
        if (output.phase == Phase::installed) {
            if (row->phase == BrowserViewPhase::live && views.outgoing.size() < views.rows.size()) {
                if (!close_browser_views(views, {&output.request, 1}, now, error)) { throw std::runtime_error(error_with_context(error)); }
                output.request = 0;
            }
            return output.phase;
        }
        if (row->phase != BrowserViewPhase::ready) { return output.phase; }
        if (!output.assets.index.scope.world) {
            if (!build_browser_item_icons(views, output.request, output.icons.icons, error)) { throw std::runtime_error(error_with_context(error)); }
            output.icons.context = row->accepted.key.context;
            output.icons.scope = output.area;
            if (!prepare_browser_icon_assets(session, kernel::resman(), output.icons, output.assets, error)) { throw std::runtime_error(error_with_context(error)); }
            return output.phase;
        }
        if (!acquire_browser_icon_assets(session, kernel::resman(), output.assets, error)) {
            require_with_context(error.empty(), error);
            return output.phase;
        }
        if (!views.outgoing.empty()) { return output.phase; }
        if (!publish_browser_resources(session, kernel::resman(), error)
            || !build_item_icon_images(output.icons.icons, cache, output.images, error)
            || !install_browser_views(views, {&output.request, 1}, now, error)) {
            throw std::runtime_error(error_with_context(error));
        }
        output.icons = {};
        output.assets = {};
        output.phase = Phase::installed;
        return output.phase;
    } catch (const std::exception& ex) {
        output.diagnostic = error_with_context(ex.what());
        bool reset = false;
        try {
            if (!release(session, views, now, output, error)) { reset = true; }
        } catch (const std::exception& cleanup) {
            error = error_with_context(cleanup.what());
            reset = true;
        }
        if (reset && !error.empty()) { output.diagnostic += "\n" + error; }
        output.phase = reset ? Phase::reset_required : Phase::failed;
        return output.phase;
    }
}

bool cancel_browser_icons(const BrowserSession& session, BrowserViews& views,
    uint64_t now, BrowserIcons& output, std::string& error)
{
    error.clear();
    if (output.phase == Phase::idle) { return true; }
    ERRARE("[client/icons] cancel source={} request={}", output.source, output.request);
    try {
        require_with_context(output.phase != Phase::reset_required, "Icons require a connection reset");
        if (!release(session, views, now, output, error)) { throw std::runtime_error(error_with_context(error)); }
        output = {};
        return true;
    } catch (const std::exception& ex) {
        output.phase = Phase::reset_required;
        output.diagnostic = error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset
