#pragma once

#include "browser_appearance.hpp"
#include "browser_body_preview.hpp"
#include "browser_classes.hpp"
#include "browser_details.hpp"
#include "browser_feats.hpp"
#include "browser_inventory.hpp"
#include "browser_item_preview.hpp"
#include "browser_lists.hpp"
#include "browser_metadata.hpp"
#include "browser_sheet.hpp"
#include "browser_spells.hpp"
#include "browser_variables.hpp"

namespace nw::toolset {

// Owned installed-UI declarations. Reload as a complete batch after service/UI
// replacement, after cancelling consumers. No VM borrows or received code.
struct BrowserWorkbenchBindings {
    std::vector<WorkbenchTitleBinding> titles;
    std::vector<WorkbenchTextBinding> text;
    std::vector<WorkbenchInformationBinding> information;
    std::vector<WorkbenchCatalogueBinding> catalogues;
    std::vector<WorkbenchSpellBinding> spells;
    std::vector<WorkbenchListBinding> lists;
    std::vector<WorkbenchAppearanceBinding> appearances;
    std::vector<BodyPreviewBinding> bodies;
    std::vector<PreviewRecordBinding> items;
};

bool load_browser_workbench_bindings(smalls::Runtime& runtime, std::string_view module,
    BrowserWorkbenchBindings& output, std::string& error);

// Reserve a grid slot for the displayed page and one for its replacement.
inline constexpr size_t browser_workbench_parent_limit = 12;
struct BrowserWorkbenchParent {
    BrowserInventory inventory;
    InventoryWorkbenchViewState widget; // Rows only; its icon cache stays empty.
    std::string title;
};

// Store membership is a placed root, never an Item's nested grid. Its host owns
// the displayed rows in place while this frame keeps the admitted source alive.
struct BrowserWorkbenchStore {
    BrowserLists lists;
    std::string title;
    BrowserIcons icons;
};

// One displayed inspector, composing existing request lifecycles. Only the
// selected section is active; Appearance also owns its body-only scene. Failed
// demands stay failed until explicit selection/section change. No native objects.
struct BrowserWorkbench {
    BrowserAreaSelection target;
    std::optional<ObjectWorkbenchSurface> surface;
    BrowserDetails details;
    BrowserSheet sheet;
    BrowserClasses classes;
    BrowserVariables variables;
    BrowserFeats feats;
    BrowserSpells spells;
    BrowserLists lists;
    BrowserInventory inventory;
    // Inactive rows only: its icon cache stays empty. The displayed widget's
    // registered cache owns textures throughout Item inspection and Back.
    std::vector<BrowserWorkbenchParent> parents;
    std::optional<BrowserWorkbenchStore> store;
    bool store_pending = false; // Explicit gesture only; cleared before handoff.
    BrowserAppearances appearances;
    BrowserBodyPreviews bodies;
    BrowserItemPreviews items;
    bool reset_required = false;
    std::string diagnostic;
};

// Cold same-session navigation intent, never a retained grant/publication.
struct BrowserWorkbenchRestoreEdge {
    ObjectHandle owner{}, item{};
    uint8_t page = 0;
    std::string title;
};
struct BrowserWorkbenchRestore {
    BrowserAreaSelection source;
    std::string tab, resource;
    std::array<BrowserWorkbenchRestoreEdge, browser_workbench_parent_limit> edges;
    size_t count = 0, next = 0;
    ObjectHandle owner{}, selected{};
    ObjectHandle store_item{};
    std::string store_title;
    ObjectWorkbenchSurface surface = ObjectWorkbenchSurface::details;
    int page = 0, expected_page = 0;
    std::optional<CreatureSpellSelection> spells;
    bool configured = false;
    bool reacquiring = false;
};
// The shell has one active workbench. Capture installed Store/grid ancestry as
// intent only; restoration must reacquire current membership for each edge.
std::optional<BrowserWorkbenchRestore> capture_browser_workbench_restore(
    const BrowserWorkbench& current, const ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    const BrowserWorkbenchRestore* pending = nullptr);
// Call immediately before normal workbench advancement. Replays one current
// page edge through ordinary navigation; missing membership/user input cancels.
bool advance_browser_workbench_restore(std::optional<BrowserWorkbenchRestore>& restore,
    const BrowserWorkbench& current, ObjectWorkbenchViewState& widget, const WorkspaceState& workspace);

// Owner-thread frame boundary over the existing batch protocols. Selection is
// the Area or a picked server member; it is never published as a local object.
// Returns whether controller/publication state changed (UI hydration demand).
bool advance_browser_workbench(BrowserSession& session, BrowserViews& views,
    const BrowserMetadata& metadata, render::viewer::ViewerSession& viewer,
    BrowserAreaPresentation& presentation, ObjectWorkbenchViewState& widget,
    const WorkspaceState& workspace, RmlSmallsBridge& bridge, VirtualListHost& lists,
    const BrowserWorkbenchBindings& bindings, ObjectHandle selection,
    uint64_t now_ms, BrowserWorkbench& output, render::viewer::ViewerSession* item_viewer = nullptr,
    BrowserWorkbenchRestore* restore = nullptr);

// Before scene/root/resource replacement. Attempts every child cleanup even if
// one fails; false requires connection reset. Does not close the Area itself.
// Refresh may retain suspended, non-editable Details; navigation/disconnect clear.
bool cancel_browser_workbench(const BrowserSession& session, BrowserViews& views,
    render::viewer::ViewerSession& viewer, BrowserAreaPresentation& presentation,
    ObjectWorkbenchViewState& widget, const WorkspaceState& workspace,
    RmlSmallsBridge& bridge, VirtualListHost& lists, uint64_t now_ms,
    BrowserWorkbench& output, std::string& error, render::viewer::ViewerSession* item_viewer = nullptr,
    bool retain_details = false);

} // namespace nw::toolset
