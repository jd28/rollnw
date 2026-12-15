#pragma once

#include "appearance_view.hpp"
#include "browser_authoring.hpp"
#include "client_input_routes.hpp"
#include "color_picker.hpp"
#include "creature_workbench_view.hpp"
#include "inventory_workbench_view.hpp"
#include "item_preview.hpp"
#include "object_document.hpp"
#include "object_edits.hpp"
#include "object_workbench.hpp"
#include "rml_managed_list.hpp"
#include "smalls_object_properties.hpp"
#include "virtual_combobox.hpp"
#include "virtual_list.hpp"
#include "workbench_choices.hpp"
#include "workbench_text.hpp"

#include <RmlUi/Core/Types.h>
#include <nw/objects/Weather.hpp>
#include <optional>
#include <span>
#include <string>
#include <variant>

namespace Rml {
class Context;
class Element;
class ElementDocument;
class Event;
}
struct SDL_KeyboardEvent;

namespace nw::toolset {
class WorkspaceState;
class ToolsetBackend;
class ShellController;
struct WorkspaceTab;
struct CommandContext;
struct ObjectWorkbenchViewState;
struct PlacedAreaObjectRow;

// Existing category-ordered row batch; no row/DOM borrow is retained. One
// displayed area workbench distinguishes unavailable from loaded-empty input.
void append_placed_area_object_list_markup(std::string& markup,
    std::span<const PlacedAreaObjectRow> rows, bool area_available);
// Patch owned names in place; preserve list scroll/focus while batches arrive.
void sync_placed_area_object_names(Rml::ElementDocument* doc, std::span<const PlacedAreaObjectRow> rows, size_t first = 0);
enum class PlacedAreaObjectClickKind : uint8_t { none,
    select,
    back };
struct PlacedAreaObjectClick {
    ObjectHandle object{};
    PlacedAreaObjectClickKind kind = PlacedAreaObjectClickKind::none;
};
// Matched malformed/invalid rows return kind=none, preserving consume without
// SDK release. External identities require scoped server selection capture and
// validation around SDK release; they must never be resolved through ObjectManager.
[[nodiscard]] std::optional<PlacedAreaObjectClick> capture_placed_area_object_click(Rml::Element* hit, bool external = false);

enum class ObjectWorkbenchCommandKind : uint8_t {
    none,
    variable_add,
    variable_remove,
    variable_type,
    integer_step,
    encounter_spawn_single,
    boolean,
    door_state,
};

// Cold in-process click protocol schema 1: fixed owner/property header and
// owning UTF-8 tab/CommandArgs payload. No DOM or presentation-text borrow lasts
// across SDK dispatch. Only a value's propset/field/element/editor identifies it;
// the displayed dense row token alone does not. Source rows are SmallS-owned.
struct ObjectWorkbenchCommandRow {
    smalls::TypeID propset_type{};
    uint32_t field_index = UINT32_MAX;
    int32_t element_index = -1;
    uint32_t row = UINT32_MAX;
    int32_t current = 0;
    ObjectDetailsEditorKind editor = ObjectDetailsEditorKind::read_only;
};

struct ObjectWorkbenchCommandClick {
    ObjectHandle object{};
    uint64_t details_publication = 0, variables_publication = 0;
    uint64_t list_generation = 0, list_publication = 0;
    uint32_t authored_schema = 0, authored_member = 0;
    uint64_t module_generation = 0;
    ObjectWorkbenchCommandKind kind = ObjectWorkbenchCommandKind::none;
    ClientRmlForwardPhase release_phase = ClientRmlForwardPhase::none;
    std::optional<ObjectWorkbenchCommandRow> property;
    std::string tab_id;
    CommandArgs args;
};

enum class ObjectWorkbenchComboKind : uint8_t { none,
    sound_open,
    sound_select,
    locstring_source_open,
    locstring_source_select,
    class_open,
    class_select,
    spell_open,
    spell_select };
enum class ObjectWorkbenchComboEffect : uint8_t { none,
    sound_opened,
    sound_selected,
    locstring_source_opened,
    locstring_source_selected,
    class_opened,
    class_selected,
    spell_opened,
    spell_selected };
// Cold schema 1. Copied property/filter facts and owning UTF-8 payload survive
// SDK release. One displayed combobox is singular; choice rows remain batches.
// One active class dropdown owns these target facts until close/selection.
struct CreatureClassChoice {
    ObjectHandle object{};
    uint64_t module_generation = 0;
    uint64_t mutation_epoch = 0;
    std::string tab_id;
    int32_t slot = -1;
    int32_t class_id = -1;
    int32_t level = 0;
    uint64_t publication = 0;
    bool operator==(const CreatureClassChoice&) const = default;
};

struct ObjectWorkbenchComboClick {
    ObjectHandle object{};
    uint64_t module_generation = 0;
    uint64_t resource_generation = 0;
    uint64_t mutation_epoch = 0;
    uint64_t spell_generation = 0, service_generation = 0;
    uint64_t details_publication = 0;
    uint32_t choice_source = 0;
    int32_t choice_property = 0;
    int32_t authored_field = 0;
    std::optional<CreatureSpellSelection> pending_spell_selection;
    std::optional<ObjectWorkbenchCommandRow> property;
    std::optional<CreatureClassChoice> class_choice;
    std::optional<uint32_t> source_row;
    std::optional<int32_t> source_selection;
    int32_t value = -1;
    int32_t selected_class = -1;
    int32_t selected_metamagic = -1;
    int32_t level = -1;
    ObjectWorkbenchSurface surface = ObjectWorkbenchSurface::details;
    CreatureSpellFilterField field = CreatureSpellFilterField::none;
    CreatureSpellFilterField source_field = CreatureSpellFilterField::none;
    ObjectWorkbenchComboKind kind = ObjectWorkbenchComboKind::none;
    bool active = false;
    bool popup_visible = false;
    bool spell_read_only = false;
    std::string tab_id;
    std::string query;
    std::string field_id;
};
std::optional<ObjectWorkbenchComboClick> capture_object_workbench_combo_click(Rml::Element* hit,
    const ObjectWorkbenchViewState&, const WorkspaceState&, uint64_t module_generation,
    uint64_t resource_generation);
// Called after SDK release. Consumes once, rejects stale facts, and returns the
// existing presentation intent; spell-open can render an unavailable choice set.
ObjectWorkbenchComboEffect apply_object_workbench_combo_click(ObjectWorkbenchComboClick&,
    Rml::ElementDocument*, ObjectWorkbenchViewState&, const WorkspaceState&, ToolsetBackend&,
    ShellController&, const CommandContext&);
bool focus_object_workbench_combo_field(Rml::ElementDocument*, const ObjectWorkbenchComboClick&,
    const ObjectWorkbenchViewState&, const WorkspaceState&);

CommandResult submit_workbench_class_commands(Rml::ElementDocument*, ObjectWorkbenchViewState&,
    WorkspaceState&, ToolsetBackend&, ShellController&, const CommandInvocation&, CommandContext&);

// One displayed UI click is a true singleton. A matched invalid control returns
// a kind=none descriptor so the root preserves its original release/consume path.
std::optional<ObjectWorkbenchCommandClick> capture_object_workbench_command_click(
    Rml::Element* hit, const ObjectWorkbenchViewState&, const WorkspaceState&,
    uint64_t module_generation);
// Consumes kind before calling the backend; repeats/stale owners/metadata reject
// without edits or logs. Existing backend commands retain their policy and undo.
bool execute_object_workbench_command_click(ObjectWorkbenchCommandClick&,
    const ObjectWorkbenchViewState&, const WorkspaceState&, ToolsetBackend&,
    ShellController&, const CommandContext&);

// A single displayed workbench owns copied row batches and its current tab ID.
// No DOM pointer survives presentation calls. Engine handles keep their existing
// validated identity contract; visible rows use dense indices/ranges.
struct PendingSoundVolume {
    uint64_t publication = 0;
    uint32_t schema = 0, member = 0;
    nw::ObjectHandle object;
    std::string tab_id;
    uint64_t module_generation = 0;
    uint32_t row = 0;
    int32_t current = 0;
    int32_t desired = 0;
};

struct InventoryItemParentView {
    ObjectHandle object{};
    ObjectWorkbenchSurface surface = ObjectWorkbenchSurface::inventory;
    int32_t page = 0;
    ObjectHandle selected_item{};
    std::string title; // Owned server title; native parents resolve locally.
};

// One displayed nested Item uses the native Area tree or a retained server page.
// External edges own publication identities and never resolve native objects.
struct InventoryItemNavigationClick {
    enum class Kind : uint8_t { none,
        edit,
        back };
    Kind kind = Kind::none;
    ObjectWorkbenchSurface surface = ObjectWorkbenchSurface::details;
    ObjectHandle owner{}, item{}, area{};
    uint64_t module_generation = 0;
    uint64_t mutation_epoch = 0;
    std::string tab_id;
    std::string store_key;
    int32_t selection = -1;
    int32_t page = 0;
    bool external = false;
    uint64_t details_publication = 0, inventory_publication = 0;
    uint64_t list_generation = 0, list_publication = 0;
};

// Revalidate an owned external click against the current display. Store rows
// use host publication/selection; grid and Back edges use the grid revision.
bool inventory_item_navigation_current(const InventoryItemNavigationClick& click,
    const ObjectWorkbenchViewState& state, const VirtualListHost& lists);

struct ItemPreviewGenderClick {
    ObjectHandle item{};
    int32_t gender = -1;
};

struct ObjectWorkbenchViewState {
    std::vector<PlacedAreaObjectRow> placed_objects;
    std::string placed_objects_resource;
    uint64_t placed_objects_publication = 0; // Persists across clear; never wraps.
    bool placed_objects_titles_pending = false;
    CreatureWorkbenchViewState creature_view;
    InventoryWorkbenchViewState inventory_view;
    ItemPreviewState item_preview;
    AppearanceViewState appearance_view;
    ManagedListRenderState managed_lists;
    nw::toolset::ObjectDetailsSnapshot object_details;
    std::optional<AreaColorPicker> color_picker;
    // Owned only while editing a current area's rain or snow probability.
    std::optional<WeatherState> precipitation_preview;
    uint64_t object_details_publication = 0; // External publishers; persists across clear, never wraps.
    std::string object_title;                // Owned external name; never inferred from Details labels.
    std::string object_resource;             // External tab detail: Area/Preview tabs reuse their IDs.
    // Indices in the same Details publication used by edit and choice commands.
    std::vector<int> area_detail_rows;
    std::vector<int> area_weather_rows;
    nw::toolset::VirtualListController details_list;
    nw::toolset::VirtualComboBox object_details_combobox{
        nw::toolset::VirtualComboBoxConfig{
            .row_height = 30,
            .visible_rows = 3,
            .overscan = 0,
        }};
    std::optional<uint32_t> object_details_combobox_row;
    std::optional<WorkbenchIntegerChoices> object_details_choices;
    uint64_t object_details_choices_publication = 0;
    std::string object_details_choices_diagnostic;
    std::optional<CreatureClassChoice> creature_class_choice;
    std::optional<nw::toolset::VirtualComboBoxPopupPlacement>
        object_details_combobox_placement;
    nw::toolset::ObjectVariableSnapshot object_variables;
    uint64_t object_variables_publication = 0; // External demand ownership; persists across clear, never wraps.
    nw::toolset::VirtualListController object_variable_list;
    std::string active_object_tab_id;
    ObjectHandle inventory_item_area{};
    std::vector<InventoryItemParentView> inventory_item_parents;
    std::optional<InventoryItemNavigationClick> inventory_navigation;
    LanguageID toolset_language = LanguageID::english;
    // No language means the String Reference editor is selected.
    std::optional<uint32_t> locstring_row;
    std::optional<LanguageID> locstring_language;
    bool locstring_feminine = false;
    std::string locstring_text_before;
    std::optional<WorkbenchTextValue> locstring_received;
    uint64_t locstring_publication = 0;
    BrowserTextEditor locstring_authoring;
    uint64_t locstring_authoring_installed = 0;
    std::string locstring_diagnostic;
    bool locstring_choose_source = false;
    ObjectWorkbenchSurface object_workbench_surface = ObjectWorkbenchSurface::details;
    std::string active_object_variable_warning;
    float object_workbench_tab_scroll_x = 0.0f;
    bool object_workbench_tab_scroll_pending = false;
    bool details_list_configured = false;
    bool details_rendered = false;
    bool locstring_panel_rendered = false;
    bool comments_panel_rendered = false;
    bool object_variable_list_configured = false;
    bool object_variables_rendered = false;
    nw::toolset::VirtualListRange rendered_details_range{};
    int rendered_details_row_count = 0;
    nw::toolset::VirtualListRange rendered_object_variable_range{};
    int rendered_object_variable_row_count = 0;
    bool rendered_object_variables_read_only = false;
    bool item_properties_editable = false;
    std::optional<PendingSoundVolume> pending_sound_volume;
    bool suppress_blur_commit = false;
};

// Surface edges are genuinely singular. The scalar request is consumed before
// synchronous selector-close callbacks; no DOM borrow survives capture.
struct ObjectWorkbenchSurfaceClick {
    std::optional<ObjectWorkbenchSurface> surface;
    std::optional<uint32_t> row;
    bool pending = true;
    ObjectHandle owner{};
    uint64_t details_publication = 0;
    int32_t authored_field = 0;
};
std::optional<ObjectWorkbenchSurfaceClick> capture_object_workbench_surface_click(Rml::Element* hit);
// Caller verifies the common UI owner after SDK release. Presentation only;
// renderer/body and cross-view refresh remain composition responsibilities.
bool apply_object_workbench_surface_click(ObjectWorkbenchSurfaceClick& click,
    ObjectWorkbenchViewState& state, Rml::ElementDocument* document, ToolsetBackend& backend);

// In-process schema 1: current leaf DTOs own their semantic IDs/text/indices.
// One displayed ordered UI release is a true singleton. Capture retains no DOM;
// root compares common ownership around SDK dispatch before applying this slot.
using ObjectWorkbenchClickPayload = std::variant<ColorEditorClick, ObjectWorkbenchComboClick,
    PlacedAreaObjectClick, ObjectWorkbenchCommandClick, SoundResourceClick,
    AppearanceCatalogClick, ObjectWorkbenchSurfaceClick, InventoryWorkbenchClick,
    CreatureWorkbenchCommandClick, InventoryItemNavigationClick, ItemPreviewGenderClick>;
struct ObjectWorkbenchClick {
    ObjectWorkbenchClickPayload payload;
    ClientRmlForwardPhase release_phase = ClientRmlForwardPhase::before_native;
    bool pending = true;
};
enum class ObjectWorkbenchClickFinish : uint8_t {
    none,
    sound_combo,
    locstring_source,
    spell_filter,
    spells,
    sound_catalog,
    appearance_catalog,
    inventory,
    all_windows
};
// Caller applies selection/body requests before content refresh; finish consumes
// the window/focus intent after fresh markup. Unknown finish tags do no work.
struct ObjectWorkbenchClickEffect {
    PlacedAreaObjectClick selection;
    ObjectWorkbenchClickFinish finish = ObjectWorkbenchClickFinish::none;
    bool sync_body = false;
    bool refresh_content = false;
};
std::optional<ObjectWorkbenchClick> capture_object_workbench_click(Rml::Element*, Rml::Vector2f,
    const ObjectWorkbenchViewState&, const WorkspaceState&, uint64_t module_generation,
    uint64_t resource_generation);
// Close a current selector before constructing fresh command/target facts.
// Its SDK callbacks may change ownership. Root then calls apply with fresh facts.
void prepare_object_workbench_click(const ObjectWorkbenchClick&, Rml::ElementDocument*);
// Consumes once, preserving matched-invalid and each leaf's stale rejection.
// Invalid release phases or valueless payloads reject without effects.
ObjectWorkbenchClickEffect apply_object_workbench_click(ObjectWorkbenchClick&, Rml::ElementDocument*,
    ObjectWorkbenchViewState&, const WorkspaceState&, ToolsetBackend&, ShellController&, const CommandContext&);
void finish_object_workbench_click(ObjectWorkbenchClickEffect&, const ObjectWorkbenchClick&,
    Rml::ElementDocument*, ObjectWorkbenchViewState&, const WorkspaceState&, uint64_t resource_generation);
// DOM borrows last one call; returns immediately after the first close dispatch,
// which may replace those nodes. RmlUi's control protocol requires live pointers.
bool close_active_smalls_selector(Rml::ElementDocument* document);

// Syntactic selected-field demand only. Caller supplies the root/page lifetime.
std::optional<WorkbenchTextSelection> selected_object_workbench_text(const ObjectWorkbenchViewState& state);
std::optional<BrowserTextSelection> selected_object_workbench_assignment(const ObjectWorkbenchViewState& state);
// Navigation only: caller must revalidate the root/resource before restoring.
bool restore_object_workbench_assignment(ObjectWorkbenchViewState& state, const BrowserTextSelection& selection);
void advance_object_workbench_authoring(ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    BrowserAuthoring& authoring, uint64_t now);

// Active tab must be home/area/preview with matching ID and ready snapshots.
bool active_tab_has_object_workbench(const WorkspaceTab* tab);
ObjectWorkbenchTarget object_workbench_target(const ObjectWorkbenchViewState&, const WorkspaceState&);
bool active_object_details_matches_tab(const ObjectWorkbenchViewState&, const WorkspaceState&);
// One displayed workbench polls current query inputs before layout. Unchanged
// queries preserve row DOM/scroll; stale targets retain queries without rebuild.
void refresh_object_workbench_queries(Rml::ElementDocument*, ObjectWorkbenchViewState&,
    const WorkspaceState&, const ToolsetBackend&, uint64_t resource_generation);
bool active_object_matches_tab(const ObjectWorkbenchViewState&, const WorkspaceState&);
bool active_object_variables_match_tab(const ObjectWorkbenchViewState&, const WorkspaceState&);
size_t active_details_row_count(const ObjectWorkbenchViewState&, const WorkspaceState&);
void configure_details_list(ObjectWorkbenchViewState&);
void configure_object_variable_list(ObjectWorkbenchViewState&);
void invalidate_details_render(ObjectWorkbenchViewState&);
void invalidate_object_variable_render(ObjectWorkbenchViewState&);
// Details plus the currently selected child only. Hidden owned rows rebuild on
// their next surface entry; native refresh never overwrites remote child rows.
void rebuild_object_workbench_snapshots(ObjectWorkbenchViewState&, nw::ObjectHandle object);
void clear_object_workbench_snapshots(ObjectWorkbenchViewState&);
void clear_object_details_combobox_state(ObjectWorkbenchViewState&);
void close_object_details_combobox(Rml::ElementDocument*, ObjectWorkbenchViewState&);
bool open_object_details_sound_position_combobox(Rml::ElementDocument*, ObjectWorkbenchViewState&, const WorkspaceState&, uint32_t row);
bool sync_object_details_combobox(Rml::ElementDocument*, ObjectWorkbenchViewState&, const WorkspaceState&, bool force = false);
bool sync_object_variable_window(Rml::ElementDocument*, ObjectWorkbenchViewState&, const WorkspaceState&, bool force);
bool sync_object_details_window(Rml::ElementDocument*, ObjectWorkbenchViewState&, const WorkspaceState&, bool force);
CommandResult submit_workbench_variable_commands(const ObjectWorkbenchViewState& state, const WorkspaceState& workspace,
    ToolsetBackend& backend, const CommandInvocation& invocation, const CommandContext& context);

void hide_object_variable_warning_tooltip(Rml::ElementDocument*, ObjectWorkbenchViewState&);
void sync_object_variable_warning_tooltip(Rml::ElementDocument*, ObjectWorkbenchViewState&, bool palette_visible,
    Rml::Element* hit, Rml::Vector2f point, int width, int height);
// Current command context is captured for this synchronous event, not retained.
// The root's thin listener adapter supplies it again on reentrant blur. Sound
// gestures retain object/tab/module identity and discard stale/invalid targets.
void process_object_workbench_change(Rml::Event&, ObjectWorkbenchViewState&, const WorkspaceState&,
    ToolsetBackend&, ShellController&, const CommandContext&);
bool commit_object_workbench_sound_volume(ObjectWorkbenchViewState&, const WorkspaceState&,
    ToolsetBackend&, ShellController&, const CommandContext&);
bool commit_object_details_sound_position(Rml::ElementDocument*, ObjectWorkbenchViewState&, const WorkspaceState&,
    ToolsetBackend&, ShellController&, const CommandContext&, int32_t desired);

// One current focused field is a true singleton. Called after shared selector
// Escape; borrowed event/DOM end at return. Invalid numeric text does no work;
// matched arrows retain consumption. Command/undo owners are unchanged.
enum class ObjectWorkbenchFieldKeyEffect : uint8_t { none,
    handled,
    content_changed };
ObjectWorkbenchFieldKeyEffect handle_object_workbench_field_key(const SDL_KeyboardEvent&,
    Rml::Context*, Rml::ElementDocument*, ObjectWorkbenchViewState&, const WorkspaceState&,
    ToolsetBackend&, ShellController&, const CommandContext&);

// One displayed object's activation clears children and builds only Details;
// switching creatures retains existing feat/spell queries. Surface entry builds
// its child; mutation refresh keeps source selection/page and class/metamagic
// while rebuilding only Details and that child. Stale mutation objects reject.
void activate_object_workbench(ObjectWorkbenchViewState&, ObjectHandle object, std::string_view tab_id);
// One displayed consumer over the existing inspection batch adapter: zero
// releases external state only, one publishes Details/title into a read-only
// active Home/Area/Preview tab. Changed owner/tab/resource/source clears child state;
// same-owner replacement preserves navigation. Invalid input preserves output.
// Caller admits exact session/sequence/selection and releases on invalidation,
// including reconnects with identical handles. No native/script publication.
// Consumes a validated, owned external Details snapshot. This displayed slot is
// a true singleton; acquisition/decoding remain batches. Publishes before applied.
bool publish_object_workbench_details(ObjectDetailsSnapshot input, std::string_view title,
    ObjectWorkbenchViewState& output, const WorkspaceState& workspace, std::string& error);
// Retire this singleton display's editing authority without clearing its owned
// values/navigation. Caller fences the session and owner before retaining it.
// Reject absent/native snapshots and exhausted publication counters unchanged.
bool retire_object_workbench_details(ObjectWorkbenchViewState& output, std::string& error);
bool publish_object_workbench_inspections(std::span<const ObjectInspection> input,
    std::string_view title, ObjectWorkbenchViewState& output, const WorkspaceState& workspace, std::string& error);
// Frame routing is O(1): cold click/mutation boundaries validate attachments.
[[nodiscard]] ObjectHandle displayed_area_workbench_object(const ObjectWorkbenchViewState&,
    const WorkspaceState&, ObjectHandle placed_selection);
// Unwind removed/replaced descendants to the last attached parent. Rows come
// from collect_placed_item_owners; empty/rejected snapshots clear navigation.
bool reconcile_inventory_item_navigation(ObjectWorkbenchViewState&, const WorkspaceState&,
    std::span<const PlacedItemOwnerRow> rows);
bool refresh_object_workbench_snapshots(ObjectWorkbenchViewState&, ObjectHandle object);
void clear_object_workbench_children(ObjectWorkbenchViewState&);
void hydrate_object_workbench(Rml::ElementDocument*, const ObjectWorkbenchViewState&, const WorkspaceState&);
void append_object_workbench_markup(std::string&, const ObjectWorkbenchViewState&, const WorkspaceState&, const ToolsetBackend&);
} // namespace nw::toolset
