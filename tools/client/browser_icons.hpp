#pragma once

#include "../ui/smalls_item_icons.hpp"
#include "browser_assets.hpp"
#include "browser_views.hpp"

namespace nw::toolset {

// Shared inventory/selected-icon acquisition. Owned keys and catalog indices;
// no resource-service borrows survive a call. Publication belongs to the caller.
struct BrowserIconAssets {
    BrowserAssetIndex index;
    std::vector<std::pair<std::string, ResourceType::type>> keys;
    BrowserAssets batch;
    size_t offset = 0;
};

bool prepare_browser_icon_assets(const BrowserSession& session, const ResourceManager& resources,
    const server::ItemIconViewSnapshot& icons, BrowserIconAssets& output, std::string& error);
// False with empty error is pending; at most one bounded asset batch per call.
bool acquire_browser_icon_assets(BrowserSession& session, ResourceManager& resources,
    BrowserIconAssets& output, std::string& error);

enum class BrowserIconsPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

// Explicit selected Item batch, fenced by an installed inventory/list source.
// Cache owns pixels; this demand owns aligned source names, never native Items.
struct BrowserIcons {
    BrowserIconsPhase phase = BrowserIconsPhase::idle;
    server::ViewContext context;
    uint64_t generation = 0, service_generation = 0;
    std::filesystem::path directory;
    uint64_t source = 0, area_request = 0, request = 0, started_ms = 0;
    ObjectHandle area{};
    uint8_t variant = 0;
    std::vector<ObjectHandle> items;
    server::ItemIconViewSnapshot icons;
    BrowserIconAssets assets;
    ItemIconBatch images;
    std::string diagnostic;
};

// Preflight preserves the previous demand. Batch size 1..128; variant 0..1.
bool begin_browser_icons(const BrowserSession& session, BrowserViews& views,
    uint64_t source, uint8_t variant, std::span<const ObjectHandle> items,
    uint64_t now_ms, BrowserIcons& output, std::string& error);
// Owner-thread consumer-safe boundary. Caller retains all other visible cache
// sources before composition, then retains these sources while source stays live.
BrowserIconsPhase advance_browser_icons(BrowserSession& session, BrowserViews& views,
    ItemIconTextureCache& cache, uint64_t now_ms, BrowserIcons& output);
// Caller releases visible references first; closing never destroys cache pixels.
bool cancel_browser_icons(const BrowserSession& session, BrowserViews& views,
    uint64_t now_ms, BrowserIcons& output, std::string& error);

} // namespace nw::toolset
