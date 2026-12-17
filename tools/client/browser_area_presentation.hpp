#pragma once

#include "../ui/object_list_presentation.hpp"
#include "../ui/smalls_object_properties.hpp"
#include "browser_views.hpp"
#include "nwn_area_scene.hpp"
#include "workbench_information.hpp"

#include <nw/render/viewer/session.hpp>
#include <nw/server/workspace_store.hpp>

#include <optional>
#include <string_view>

namespace nw::toolset {

struct BrowserAuthoring;

struct BrowserAreaObjectChange {
    uint32_t index = 0; // Same object index in both validated snapshots.
    bool spatial = false, visual = false;
    bool operator==(const BrowserAreaObjectChange&) const = default;
};
struct BrowserAreaChanges {
    bool structural = false;
    std::vector<BrowserAreaObjectChange> objects;
    bool operator==(const BrowserAreaChanges&) const = default;
};

// <=16 paired snapshots from one world/area, monotonically increasing sequence.
// Pure display-data comparison: no native lookup or asset acquisition. Packed
// offsets are not identity; compare their payloads. Changed membership/order,
// tiles or non-color weather require structural replacement. Atomic owned outputs;
// malformed/stale inputs reject without changing any output.
bool compare_browser_area_views(std::span<const server::AreaViewSnapshot> previous,
    std::span<const server::AreaViewSnapshot> replacement,
    std::span<BrowserAreaChanges> output, std::string& error);

// One active Area/standalone inspector binding. The Area-oriented field names
// denote its root request/scope; standalone roots have scene_generation == 0.
// Area scenes belong to its dedicated ViewerSession;
// Details/Classes and list pages are owned here. No native object ownership or local script publication.
struct BrowserAreaSceneReuse {
    server::ViewArea source;
    uint64_t scene_generation = 0, resource_generation = 0;
    uint64_t world = 0, catalog_generation = 0, service_generation = 0;
    uint32_t resource = 0;
    std::filesystem::path session_directory;
    server::ViewContext context; // Exact displayed render description, including spatial updates.
};

struct BrowserAreaPresentation {
    uint64_t area_request = 0, inspection_request = 0, list_request = 0;
    server::ViewContext context;
    uint64_t catalog_generation = 0, service_generation = 0, scene_generation = 0;
    std::filesystem::path session_directory;
    ObjectHandle area{};
    std::vector<ObjectDetailsSnapshot> details;
    std::vector<ObjectListPresentation> lists;
    std::vector<CreatureClassPresentationSnapshot> classes; // Inspection variant; same selection order.
    std::optional<BrowserAreaSceneReuse> scene_source;
};

// Called before entering F9 or after its native objects have been released.
// Publish downloaded documents or release a pending document-only revision.
bool sync_browser_preview_documents(BrowserSession& session, BrowserAreaPresentation& presentation, std::string& error);

// Rebind a ready, identical or color-only replacement without acquiring assets or
// replacing its scene. False with empty error means ordinary rebuilding is needed.
bool browser_area_scene_current(const BrowserSession& session, uint32_t resource,
    const BrowserAreaSceneReuse& retained, const render::viewer::ViewerSession& viewer);
bool reuse_browser_area_scene(const BrowserSession& session, BrowserViews& views,
    uint64_t request, BrowserAreaSceneReuse& retained, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& output, uint64_t now_ms, std::string& error);

// Singleton active Area handoff, transforming <=16 spatial rows in place.
// No asset acquisition or scene replacement. Validation failure preserves the
// scene; failure after handoff clears it and requires connection reset.
bool install_browser_area_spatial_presentation(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output,
    uint64_t now_ms, std::string& error);

// Singleton active Area handoff after changed-cell asset acquisition. The caller
// restores transient tile previews before entry. Publishes assets, scene, then
// snapshot/applied control; publication failure clears the scene for reacquisition.
bool install_browser_area_tile_presentation(BrowserSession& session, BrowserViews& views,
    NwnTileAssets& assets, const Tileset& tileset, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& output, uint64_t now_ms, std::string& error);

// Optional borrowed tile preparation for this synchronous render-owner handoff.
struct BrowserMembershipTilePreparation {
    NwnTileAssets& assets;
    const Tileset& tileset;
};

// Singleton Area handoff for a complete prepared membership batch. Key and
// resource/publication generations are captured by acquisition, not at install.
// Inserted scenes match delta order; success consumes them. False with an empty
// error waits for control queue space. Failure after scene publication clears it.
bool install_browser_area_membership_presentation(BrowserSession& session, BrowserViews& views,
    const server::ViewTransferKey& prepared_key, uint64_t resource_generation, uint64_t publication,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> inserted,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output,
    uint64_t now_ms, std::string& error,
    std::optional<BrowserMembershipTilePreparation> tiles = std::nullopt);

// One active root's captured selection intent. No native ownership or local ID
// translation. The copied session path distinguishes reconnects to the same world.
struct BrowserAreaSelection {
    server::ViewContext context;
    uint64_t area_request = 0, catalog_generation = 0, service_generation = 0, scene_generation = 0;
    uint32_t resource = 0;
    ObjectHandle object{};
    std::filesystem::path session_directory;
};

struct BrowserCreationSelection {
    BrowserAreaSelection source;
    server::WorkspaceRequest request;
};
// Singleton active selection intent for a batch creation result. Waits for all
// hinted members to be installed; consumes once and returns the primary target.
// Stale scope, changed selection, rejection or hintless receipt drops the intent.
std::optional<BrowserAreaSelection> take_browser_creation_selection(
    const BrowserSession&, const BrowserViews&, const render::viewer::ViewerSession&,
    const BrowserAreaPresentation&, std::string_view active_resource,
    const BrowserAuthoring&, std::optional<BrowserCreationSelection>&);

// Singleton active terrain surface; queued rows still use the batch capture path.
// Current scene/connection/grid proof is required at every advance. Stale proof
// drops unsent rows only; submitted intents keep normal reconnect reconciliation.
bool advance_browser_area_tile_edits(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, std::optional<BrowserAreaSelection>& selection,
    BrowserAuthoring& authoring, uint64_t now, std::string& error);

// A placed selection, optionally inspecting an Item in its installed inventory
// page. The page remains caller-owned throughout the nested consumer's lifetime.
struct BrowserObjectTarget {
    BrowserAreaSelection selection;
    uint64_t inventory_request = 0;
    ObjectHandle item{};
};

// Current selection intent only, not an authority check. Area bindings use their
// picked member (or root when none); standalone bindings use their root without
// consulting the viewer. Callers still validate scope/session/path before use.
ObjectHandle browser_selected_object(const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation);

// Singleton event capture: active_resource is the active tab's exact catalog
// path; object is the standalone root, root Area or full placed member handle.
// Missing/currently unavailable or foreign input yields no intent. No native reads.
std::optional<BrowserAreaSelection> capture_browser_area_selection(
    const BrowserSession& session, const BrowserViews& views, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, std::string_view active_resource, ObjectHandle object);
// Revalidate retained intent without copying its cold session path. No mutation.
bool browser_area_selection_current(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, const BrowserAreaSelection& selection);
// Rebind retained selection intent after a same-session scene refresh. Old
// subscription/sequence/scene IDs are not reused; new membership is checked.
std::optional<BrowserAreaSelection> rebind_browser_area_selection(
    const BrowserSession& session, const BrowserViews& views, const render::viewer::ViewerSession& viewer,
    const BrowserAreaPresentation& presentation, std::string_view active_resource,
    const BrowserAreaSelection& selection);
// Consumes the intent once, including on rejection. Rechecks scope before any
// mutation. Success clears previous inspection/list interests, preserving scene,
// including when a pointer picker has already updated the highlight.
// A control failure after selection clears consumers and requires connection reset.
bool apply_browser_area_selection(BrowserAreaSelection& selection,
    const BrowserSession& session, BrowserViews& views, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& presentation, std::string_view active_resource, uint64_t now_ms, std::string& error);

// Explicit widget demand uses local UI bindings and only the current standalone
// root or Area members at the active catalog path. 1..16 owners; no local object lookup,
// automatic manifest opening or consumer mutation. Failure queues nothing.
bool open_browser_workbench_presentations(BrowserSession& session, BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, uint64_t manifest_request,
    std::span<const WorkbenchInformationBinding> bindings, ObjectWorkbenchSurface surface,
    std::span<const ObjectHandle> objects, LanguageID language,
    uint64_t now_ms, uint64_t& request, std::string& error);

// One displayed inspection: borrow only after installation, at the current
// area/path/member and exact surface/language. Null means release the previous
// widget presentation before drawing. No native lookup; borrow ends before any
// mutation of views/presentation or scene replacement.
const ObjectInspection* browser_area_inspection(const BrowserSession& session, const BrowserViews& views,
    const render::viewer::ViewerSession& viewer, const BrowserAreaPresentation& presentation,
    std::string_view active_resource, const ObjectInspectionSelection& selection);

// Singleton consumer transitions over existing batch scene/Details/list builders.
// Call at a render-safe frame boundary after asset publication; no network waits.
// False + empty error means drain queued controls first. Preflight/build failures
// preserve the old consumer. Failure after handoff clears it and requires the
// caller to close/reset the connection. Applied follows actual installation.
bool install_browser_area_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, const NwnAreaAssets& assets, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& output, uint64_t now_ms, std::string& error);
// Bind one standalone root into an empty active presentation, without a scene.
// Ready identities publish before applied; retained live identities rebind without
// controls. False + empty error means drain controls first. Consumers must release
// the previous binding before calling; failure after publication clears output.
bool install_browser_object_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, BrowserAreaPresentation& output, uint64_t now_ms, std::string& error);
bool install_browser_inspection_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output,
    uint64_t now_ms, std::string& error);

// One viewport handoff of a complete named batch through the existing read-only
// Classes adapter. No local Runtime or object lookup; caller explicitly selects
// the declared information view. Classes and Details share inspection slots.
bool install_browser_class_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output,
    uint64_t now_ms, std::string& error);

// Selection change: release Details/Classes before closing current and pending
// inspections belonging to this area. Keep the scene and unrelated list pages.
bool close_browser_inspection_presentation(BrowserViews& views, BrowserAreaPresentation& output,
    uint64_t now_ms, std::string& error);

bool install_browser_list_presentation(const BrowserSession& session, BrowserViews& views,
    uint64_t request, render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output,
    uint64_t now_ms, std::string& error);

// Selection change: release installed pages and cancel both current/pending list
// interests for this area. Keep scene/Details. Caller closes/resets on failure.
bool close_browser_list_presentation(BrowserViews& views, BrowserAreaPresentation& output,
    uint64_t now_ms, std::string& error);

// Call before drawing/using Details/Classes/lists and before cache or resource-service teardown.
// Area/scope invalidation clears all consumers; inspection/list invalidation
// clears only its corresponding presentation. Returns true if presentation changed. No automatic reopen.
bool reconcile_browser_area_presentation(const BrowserSession& session, const BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& output);
// Release consumers before sending closes. Standalone bindings do not own or
// clear a viewer scene. On control failure close/reset the
// connection. This is also valid after disconnect has reset BrowserViews.
bool close_browser_area_presentation(BrowserViews& views, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& output, uint64_t now_ms, std::string& error);

} // namespace nw::toolset
