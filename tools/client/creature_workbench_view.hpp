#pragma once
#include "browser_authoring.hpp"
#include "client_input_routes.hpp"
#include "object_workbench.hpp"
#include "smalls_creature_feats.hpp"
#include "smalls_creature_spells.hpp"
#include "smalls_object_properties.hpp"
#include "virtual_combobox.hpp"
#include "virtual_list.hpp"
#include <RmlUi/Core/Types.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace Rml {
class Context;
class ElementDocument;
class Element;
}
struct SDL_KeyboardEvent;
namespace nw::toolset {
class WorkspaceState;
class ToolsetBackend;
class ShellController;
struct CommandContext;
struct CommandInvocation;
struct CommandResult;

enum class CreatureWorkbenchCommandKind : uint8_t {
    none,
    class_level,
    add_class,
    remove_class,
    feat,
    known_spell,
    memorized_spell,
};

// Schema 1: one selected UI edge; the fixed header owns semantic IDs/current
// values, followed by the owned tab identity. No DOM or provider-row borrow.
struct CreatureWorkbenchCommandClick {
    ObjectHandle object{};
    uint64_t module_generation = 0;
    uint64_t mutation_epoch = 0;
    uint64_t publication = 0;
    int32_t key = -1;
    int32_t current = 0;
    int32_t delta = 0;
    int32_t class_id = -1;
    int32_t metamagic = -1;
    CreatureWorkbenchCommandKind kind = CreatureWorkbenchCommandKind::none;
    ClientRmlForwardPhase release_phase = ClientRmlForwardPhase::none;
    std::string tab_id;
};
enum class CreatureSpellFilterField : uint8_t {
    none,
    class_,
    level,
    metamagic,
};
struct CreatureSpellSelection {
    int32_t class_id = -1, modifier = -1;
    bool operator==(const CreatureSpellSelection&) const = default;
};

// One displayed creature workbench owns copied SmallS presentation batches,
// query/match indices and cached visible ranges. DOM borrows last one call.
// Target facts are recaptured per call; unavailable/stale tabs render waiting.
struct CreatureWorkbenchViewState {
    nw::toolset::CreatureClassPresentationSnapshot creature_class_presentation;
    uint64_t creature_class_publication = 0; // External demand ownership; persists across clear, never wraps.
    nw::toolset::CreatureFeatViewSnapshot creature_feats;
    std::optional<server::PropsetArrayAssignmentBatch> creature_feat_baseline;
    nw::toolset::VirtualListController creature_feat_list;
    nw::toolset::CreatureSpellViewSnapshot creature_spells;
    std::vector<uint32_t> creature_spell_matches;
    nw::toolset::VirtualListController creature_spell_list;
    nw::toolset::VirtualComboBox creature_spell_combobox;
    std::string creature_feat_query;
    uint64_t creature_feat_generation = 0;
    std::string creature_spell_query;
    uint64_t creature_spell_generation = 0;
    std::optional<CreatureSpellSelection> creature_spell_selection;
    int32_t creature_spell_level = -1;
    std::optional<nw::toolset::VirtualComboBoxPopupPlacement> creature_spell_popup_placement;
    CreatureSpellFilterField creature_spell_filter_field = CreatureSpellFilterField::none;
    bool creature_feat_list_configured = false;
    bool creature_feat_rendered = false;
    bool creature_spell_list_configured = false;
    bool creature_spell_rendered = false;
    nw::toolset::VirtualListRange rendered_creature_feat_range{};
    int rendered_creature_feat_row_count = 0;
    nw::toolset::VirtualListRange rendered_creature_spell_range{};
    int rendered_creature_spell_row_count = 0;
};

std::optional<CreatureWorkbenchCommandClick> capture_creature_workbench_command_click(
    Rml::Element* hit, const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target,
    const WorkspaceState& workspace, uint64_t module_generation);
bool execute_creature_workbench_command_click(CreatureWorkbenchCommandClick& click,
    const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target,
    const WorkspaceState& workspace, ToolsetBackend& backend,
    ShellController& shell, const CommandContext& context);
// Level is -1 (all) or 0..9. Class/metamagic must exist in current choices;
// invalid choices reject without rebuilding. SmallS retains rule ownership.
void configure_creature_feat_list(CreatureWorkbenchViewState& state);
void configure_creature_spell_list(CreatureWorkbenchViewState& state);
bool active_creature_feats_match_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target);
bool active_creature_feat_object_matches_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target);
void rebuild_active_creature_feats(CreatureWorkbenchViewState& state, nw::ObjectHandle object);
void clear_active_creature_feats(CreatureWorkbenchViewState& state);
// Publish one validated, owned widget snapshot and invalidate cached markup,
// including equal-count replacements. Revision changes also on native rebuild/clear.
void publish_creature_feats(CreatureWorkbenchViewState& state, CreatureFeatViewSnapshot snapshot);
bool sync_creature_feat_window(Rml::ElementDocument* doc, CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target, bool force);
bool active_creature_spells_match_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target);
bool active_creature_spell_object_matches_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target);
bool active_creature_spell_filter_matches_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target);
void clear_creature_spell_filter(CreatureWorkbenchViewState& state);
void filter_active_creature_spells(CreatureWorkbenchViewState& state);
void rebuild_active_creature_spells(CreatureWorkbenchViewState& state,
    nw::ObjectHandle object,
    int32_t selected_class = -1,
    int32_t selected_metamagic = -1);
void clear_active_creature_spells(CreatureWorkbenchViewState& state);
// Owned publication clears pending selection and invalidates equal-count markup.
// Native refresh cannot overwrite a read-only snapshot.
void publish_creature_spells(CreatureWorkbenchViewState& state, CreatureSpellViewSnapshot snapshot);
std::optional<CreatureSpellFilterField> creature_spell_filter_field_from_name(
    std::string_view value) noexcept;
bool open_creature_spell_filter(CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target, CreatureSpellFilterField field);
bool commit_creature_spell_filter(CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target, int32_t value);

enum class CreatureSpellFilterKeyKind : uint8_t { none,
    handled,
    move_up,
    move_down,
    sync_filter,
    sync_spells };
// Synchronous schema 1: begin shows/commits; caller refreshes content if requested;
// finish consumes once and moves/synchronizes with fresh target facts. No DOM
// borrow spans the refresh. One displayed filter is a true singleton.
// Disabled/stale/unbound keys and unknown finish tags perform no feature work.
struct CreatureSpellFilterKeyStep {
    CreatureSpellFilterKeyKind kind = CreatureSpellFilterKeyKind::none;
    bool refresh_content = false;
};
CreatureSpellFilterKeyStep begin_creature_spell_filter_key(const SDL_KeyboardEvent&,
    Rml::Context*, CreatureWorkbenchViewState&, ObjectWorkbenchTarget, bool palette_visible);
void finish_creature_spell_filter_key(CreatureSpellFilterKeyStep&,
    Rml::ElementDocument*, CreatureWorkbenchViewState&, ObjectWorkbenchTarget);
bool sync_creature_spell_window(Rml::ElementDocument* doc, CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target, bool force);
bool sync_creature_spell_filter_window(
    Rml::ElementDocument* doc, CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target, bool force);
void append_creature_spell_markup(std::string& markup, const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target);
const CreatureClassPresentationRow* find_creature_class_row(const CreatureClassPresentationSnapshot& snapshot, int32_t slot);

void append_creature_classes_markup(std::string& markup, const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target);
// Borrow an installed consumer snapshot for this render call. Caller correlates
// the target's world/selection first; rendering performs no local native lookup.
void append_creature_classes_markup(std::string& markup, const CreatureClassPresentationSnapshot& snapshot, ObjectWorkbenchTarget target);
void append_creature_workbench_overlay_markup(
    std::string& markup, const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target);
bool active_creature_class_presentation_matches_tab(const CreatureWorkbenchViewState& state, ObjectWorkbenchTarget target);
void rebuild_creature_class_presentation(CreatureWorkbenchViewState& state, nw::ObjectHandle object);
bool current_creature_class_edits(const BrowserIntegerEdit&, const CreatureWorkbenchViewState&, ObjectWorkbenchTarget);
CommandResult submit_creature_class_level_commands(CreatureWorkbenchViewState&, ObjectWorkbenchTarget,
    WorkspaceState&, ToolsetBackend&, ShellController&, const CommandInvocation&, CommandContext&);
CommandResult submit_creature_feat_commands(CreatureWorkbenchViewState&, ObjectWorkbenchTarget,
    WorkspaceState&, ToolsetBackend&, ShellController&, const CommandInvocation&, CommandContext&);
} // namespace nw::toolset
