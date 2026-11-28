#pragma once

#include "browser_area_presentation.hpp"
#include "browser_metadata.hpp"
#include "nwn_item_scene.hpp"
#include "nwn_object_scene.hpp"

namespace nw::toolset {

enum class BrowserObjectLoadingPhase { idle,
    loading,
    installed,
    failed,
    reset_required };

struct BrowserObjectSceneReuse {
    ObjectHandle owner{};
    uint32_t resource = 0;
    uint64_t world = 0, catalog_generation = 0, service_generation = 0, scene_generation = 0;
    std::filesystem::path session_directory;
    uint64_t resource_generation = 0, manifest_generation = 0, rules_generation = 0;
    std::vector<server::InformationRecordValues> records;
};

// One active catalog tab, not an inactive-tab cache. Root/record requests belong
// to BrowserViews; this value owns only the selected bindings and asset staging.
// Cancel before root, session, service or renderer replacement.
struct BrowserObjectLoading {
    BrowserObjectLoadingPhase phase = BrowserObjectLoadingPhase::idle;
    ObjectType type = ObjectType::invalid;
    ObjectHandle owner{};
    uint32_t resource = 0;
    uint64_t world = 0, catalog_generation = 0, service_generation = 0, started_ms = 0;
    uint64_t root_request = 0, request = 0, installed_scene = 0;
    uint64_t manifest_request = 0, rules_request = 0, manifest_generation = 0, rules_generation = 0;
    server::ViewContext information_context{}, rules_context{}, root_context{};
    std::optional<uint64_t> viewport_generation;
    std::optional<BrowserObjectSceneReuse> retained_scene;
    std::filesystem::path session_directory;
    std::vector<PreviewRecordBinding> bindings;
    std::vector<server::InformationRecordSelection> selections;
    std::vector<server::InformationRecordValues> records;
    uint64_t installed_resource_generation = 0;
    std::variant<NwnObjectAssets, NwnHelperAssets, NwnItemAssets> assets;
    WorkbenchGalleryPreviews gallery;
    bool decoded = false;
    bool reuse_visuals = false;
    std::string diagnostic;
};

// Installed data bindings for the existing native preview family. Trigger has
// the same empty scene as the native path and needs no display records.
bool load_browser_object_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    ObjectType type, std::vector<PreviewRecordBinding>& output, std::string& error);

// One explicit viewport demand over batch record/asset APIs. No authored-file
// acquisition or native object access; preflight failure preserves output.
bool begin_browser_object_loading(const BrowserSession& session, const BrowserViews& views,
    const BrowserMetadata& metadata, uint32_t resource, std::span<const PreviewRecordBinding> bindings,
    uint64_t now_ms, BrowserObjectLoading& output, std::string& error);

// Render-owner boundary: one paced step, publish before build, install before
// applied. Ready root identity can serve workbench consumers while models load.
// Failure/cancellation releases only this demand's matching requests and scene;
// failed cleanup or acknowledgement after handoff requires a connection reset.
// Loading resync discards staging and reopens within the original wait lease;
// server rejection/closure never retries. A valid retained scene survives resync.
BrowserObjectLoadingPhase advance_browser_object_loading(BrowserSession& session, BrowserViews& views,
    BrowserObjectLoading& loading, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& presentation, uint64_t now_ms);
bool cancel_browser_object_loading(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    uint64_t now_ms, BrowserObjectLoading& output, std::string& error, bool retain_scene = false);

// Capture the one installed or retained external viewport's lifetime fence before refresh.
// Invalid/session-replaced demands return no retained scene.
std::optional<BrowserObjectSceneReuse> capture_browser_object_scene(const BrowserSession& session,
    const BrowserViews& views, const render::viewer::ViewerSession& viewer, const BrowserObjectLoading& demand);
bool retained_browser_object_scene_current(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserObjectLoading& demand);

} // namespace nw::toolset
