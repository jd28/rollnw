#pragma once

#include "client_input_routes.hpp"
#include "inventory_drag.hpp"
#include "object_workbench.hpp"
#include "smalls_creature_inventory.hpp"

#include <optional>
#include <string>

namespace Rml {
class ElementDocument;
class Element;
class Event;
}

namespace nw::toolset {
class WorkspaceState;
class ToolsetBackend;
class ShellController;
struct CommandContext;
struct CommandInvocation;
struct CommandResult;

enum class InventoryWorkbenchClickKind : uint8_t {
    none,
    equipment,
    item,
    page,
    remove,
    placement,
};

// Schema 2: a selected UI edge owns its fixed semantic header and tab bytes.
// Source indices must still name these item identities in the same presentation.
struct InventoryWorkbenchClick {
    ObjectHandle object{};
    ObjectHandle inventory_item{};
    ObjectHandle equipped_item{};
    uint64_t module_generation = 0;
    uint64_t mutation_epoch = 0;
    uint64_t presentation_generation = 0;
    int32_t index = -1;
    int32_t selection = -1;
    int32_t page = 0;
    InventorySlot inventory_cell;
    InventoryWorkbenchClickKind kind = InventoryWorkbenchClickKind::none;
    ClientRmlForwardPhase release_phase = ClientRmlForwardPhase::none;
    std::string tab_id;
};

// One displayed inventory owns the validated SmallS row/text batches, selected
// source index/page and generated item textures. Clearing rows retains the icon
// cache. Texture binding borrows this collection until unbound before destruction.
// DOM and target facts are borrowed for one synchronous call. Invalid provider
// data renders its diagnostic; stale tabs render waiting. Rebuild clamps invalid
// pages to 0 and drops out-of-range selection to -1. Providers retain grid rules.
struct InventoryWorkbenchViewState {
    nw::toolset::ItemIconTextureCache item_icon_cache;
    nw::toolset::InventoryViewSnapshot creature_inventory;
    uint64_t presentation_generation = 0;
    bool creature_inventory_rendered = false;
    int32_t creature_inventory_page = 0;
    int32_t creature_inventory_selection = -1;
    // One pointer gesture. Retain identities/epochs, never borrowed DOM nodes.
    InventoryDragGeometry drag_geometry;
    std::optional<InventoryWorkbenchClick> drag_source;
    std::optional<InventoryWorkbenchClick> pending_drop;
};

inline constexpr const char* inventory_workbench_drag_events[]{"dragstart", "dragover", "dragmove", "dragout", "dragdrop", "dragend"};
void process_inventory_workbench_drag(Rml::Event& event, InventoryWorkbenchViewState& state,
    ObjectWorkbenchTarget target, const WorkspaceState& workspace, uint64_t module_generation);
void cancel_inventory_workbench_drag(Rml::ElementDocument* doc, InventoryWorkbenchViewState& state);

std::optional<InventoryWorkbenchClick> capture_inventory_workbench_click(
    Rml::Element* hit, const InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target,
    const WorkspaceState& workspace, uint64_t module_generation);
// True requests the existing window sync, including a rejected backend command
// whose result has been displayed. Stale/invalid protocol requests return false.
bool apply_inventory_workbench_click(InventoryWorkbenchClick& click,
    InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target,
    const WorkspaceState& workspace, ToolsetBackend& backend,
    ShellController& shell, const CommandContext& context);
CommandResult submit_inventory_workbench_commands(InventoryWorkbenchViewState& state,
    ObjectWorkbenchTarget target, const WorkspaceState& workspace, ToolsetBackend& backend,
    const CommandInvocation& invocation, CommandContext& context);

bool active_creature_inventory_matches_tab(const InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target);
// One active widget is a singleton consumer of the count-one batch assembler.
// Caller first correlates complete receipt with its current session/selection;
// publish before acknowledging installation. Failure preserves the old widget.
// Consumers borrow the same texture collection until unbound at teardown.
bool publish_selected_inventory_page(const server::InventoryPageSnapshot& pages,
    std::span<const NamedInspection> summaries, const server::ItemIconViewSnapshot& icons,
    InventoryWorkbenchViewState& state, std::string& error);
// Parent rows borrow the displayed widget's registered cache, which must outlive
// the rows. The publication retains no cache pointer.
bool publish_selected_inventory_page(const server::InventoryPageSnapshot& pages,
    std::span<const NamedInspection> summaries, const server::ItemIconViewSnapshot& icons,
    ItemIconTextureCache& cache, InventoryWorkbenchViewState& state, std::string& error);
// Server snapshots are never refreshed through native lookups. Explicitly clear
// before switching to a native source. Clear invalidates all captured clicks.
void rebuild_active_creature_inventory(InventoryWorkbenchViewState& state, nw::ObjectHandle object);
void clear_active_creature_inventory(InventoryWorkbenchViewState& state);
bool sync_creature_inventory_window(Rml::ElementDocument* doc, InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target, bool force);
void append_creature_inventory_markup(std::string& content_markup, const InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target);

} // namespace nw::toolset
