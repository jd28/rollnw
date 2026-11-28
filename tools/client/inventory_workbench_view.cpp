#include "inventory_workbench_view.hpp"
#include "browser_authoring.hpp"
#include "client_edit_trace.hpp"
#include "command_view.hpp"
#include "object_edits.hpp"
#include "shell_controller.hpp"
#include "smalls_rmlui.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"

#include <RmlUi/Core.h>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/view_protocol.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <charconv>
#include <fmt/format.h>
#include <utility>

namespace nw::toolset {
namespace {
constexpr int kCreatureInventoryCellDp = 32;
std::string escape_html(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 16);
    for (const char ch : text) {
        switch (ch) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out.push_back(ch);
            break;
        }
    }
    return out;
}

Rml::Element* find_el(Rml::ElementDocument* doc, const char* id)
{
    return doc ? doc->GetElementById(id) : nullptr;
}

Rml::Element* find_ancestor_with_class(Rml::Element* hit, const char* name)
{
    for (auto* element = hit; element; element = element->GetParentNode()) {
        if (element->IsClassSet(name)) { return element; }
    }
    return nullptr;
}

std::optional<int32_t> control_integer(Rml::Element* element, const char* attribute)
{
    const auto text = element->GetAttribute<Rml::String>(attribute, "");
    int32_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) { return std::nullopt; }
    return value;
}

const Inventory* live_grid_inventory(ObjectHandle object)
{
    switch (object.type) {
    case ObjectType::creature:
        if (const auto* owner = kernel::objects().get<Creature>(object)) { return &owner->inventory(); }
        break;
    case ObjectType::item:
        if (const auto* owner = kernel::objects().get<Item>(object)) { return &owner->inventory(); }
        break;
    case ObjectType::placeable:
        if (const auto* owner = kernel::objects().get<Placeable>(object)) { return &owner->inventory(); }
        break;
    default:
        break;
    }
    return nullptr;
}

ObjectHandle live_inventory_item(const Inventory& inventory, int32_t index)
{
    if (index >= 0 && static_cast<size_t>(index) < inventory.items.size()) {
        if (const auto* item = inventory_item_ptr(inventory.items[static_cast<size_t>(index)])) { return item->handle(); }
    }
    return ObjectHandle{};
}

bool received_inventory_destination(const InventoryWorkbenchViewState& state, const InventoryRow& source, InventorySlot slot)
{
    const auto& grid = state.creature_inventory;
    if (grid.status != InventoryViewStatus::ready || slot.page != grid.selected_page
        || slot.page != state.creature_inventory_page || slot.page >= grid.page_count
        || source.width == 0 || source.height == 0 || slot.col < 0 || slot.row < source.height - 1
        || slot.col + source.width > grid.column_count || slot.row >= grid.row_count) { return false; }
    for (const auto& row : grid.inventory) {
        if (row.item == source.item || row.page != slot.page) { continue; }
        if (slot.col < row.column + row.width && row.column < slot.col + source.width
            && slot.row - source.height + 1 <= row.row && row.row - row.height + 1 <= slot.row) { return false; }
    }
    return true;
}

constexpr std::array<std::string_view, 18> kCreatureEquipmentSlotLabels{
    "Head",
    "Chest",
    "Boots",
    "Arms",
    "Right Hand",
    "Left Hand",
    "Cloak",
    "Left Ring",
    "Right Ring",
    "Neck",
    "Belt",
    "Arrows",
    "Bullets",
    "Bolts",
    "Attack 2",
    "Attack 1",
    "Special Attack",
    "Skin",
};

constexpr std::array<std::string_view, 18> kCreatureEquipmentSlotAssets{
    "inv_slot_helm.png",
    "inv_slot_armor.png",
    "inv_slot_boots.png",
    "inv_slot_gloves.png",
    "inv_slot_right.png",
    "inv_slot_left.png",
    "inv_slot_cloak.png",
    "inv_slot_ring.png",
    "inv_slot_ring.png",
    "inv_slot_amulet.png",
    "inv_slot_belt.png",
    "inv_slot_arrow.png",
    "inv_slot_sling.png",
    "inv_slot_bolts.png",
    "inv_slot_cre_2.png",
    "inv_slot_cre_1.png",
    "inv_slot_cre_3.png",
    "inv_slot_cre_skin.png",
};

constexpr std::array<std::string_view, 18> kCreatureEquipmentSlotClasses{
    "head",
    "chest",
    "boots",
    "arms",
    "right_hand",
    "left_hand",
    "cloak",
    "left_ring",
    "right_ring",
    "neck",
    "belt",
    "arrows",
    "bullets",
    "bolts",
    "creature_left",
    "creature_right",
    "creature_bite",
    "creature_skin",
};

constexpr std::array<size_t, 4> kCreatureNaturalEquipmentOrder{15, 14, 16, 17};

bool active_creature_inventory_object_matches_tab(const InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    return target.matches_active_tab && target.object == state.creature_inventory.object
        && object_has_grid_inventory(state.creature_inventory.object.type);
}

const InventoryRow* displayed_item(const InventoryWorkbenchViewState& state, int32_t index)
{
    if (index < 0) { return nullptr; }
    const auto& rows = state.creature_inventory.inventory;
    if (!state.creature_inventory.read_only) {
        const auto offset = static_cast<size_t>(index);
        return offset < rows.size() && rows[offset].source_index == offset
                && rows[offset].page == state.creature_inventory_page
            ? &rows[offset]
            : nullptr;
    }
    const auto found = std::ranges::find(rows, static_cast<uint32_t>(index), &InventoryRow::source_index);
    return found != rows.end() && found->page == state.creature_inventory_page ? &*found : nullptr;
}

std::string render_creature_inventory_page(const InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    std::string markup;
    if (active_creature_inventory_object_matches_tab(state, target)
        && !active_creature_inventory_matches_tab(state, target)) {
        markup = "<div class=\"property_tree_empty error\">";
        markup += escape_html(state.creature_inventory.diagnostic.empty()
                ? std::string_view{"Inventory data is unavailable."}
                : std::string_view{state.creature_inventory.diagnostic});
        markup += "</div>";
    } else if (!active_creature_inventory_matches_tab(state, target)) {
        markup = "<div class=\"property_tree_empty\">Waiting for a live object inventory.</div>";
    } else if (state.creature_inventory.read_only && state.creature_inventory.page_count == 0) {
        markup = state.creature_inventory.status == InventoryViewStatus::loading
            ? "<div class=\"property_tree_empty\">Loading inventory...</div>"
            : "<div class=\"property_tree_empty\">No inventory items.</div>";
    } else {
        markup.reserve(9000);
        const int board_width = state.creature_inventory.column_count * kCreatureInventoryCellDp;
        const int board_height = state.creature_inventory.row_count * kCreatureInventoryCellDp;
        markup += "<div id=\"creature_inventory_board\" class=\"creature_inventory_board\" style=\"flex-basis:";
        markup += std::to_string(board_width);
        markup += "dp;width:";
        markup += std::to_string(board_width);
        markup += "dp;height:";
        markup += std::to_string(board_height);
        markup += "dp\">";
        const int cell_count = state.creature_inventory.row_count
            * state.creature_inventory.column_count;
        for (int index = 0; index < cell_count; ++index) {
            markup += fmt::format("<span class=\"creature_inventory_cell\" style=\"left:{}dp;top:{}dp\"></span>",
                (index % state.creature_inventory.column_count) * kCreatureInventoryCellDp,
                (index / state.creature_inventory.column_count) * kCreatureInventoryCellDp);
        }
        markup += "<span id=\"creature_inventory_drop_target\" "
                  "class=\"creature_inventory_drop_target\"></span>";
        for (const auto& row : state.creature_inventory.inventory) {
            if (row.page != state.creature_inventory_page) {
                continue;
            }
            const int top = (row.row - row.height + 1) * kCreatureInventoryCellDp;
            const int left = row.column * kCreatureInventoryCellDp;
            const int width = row.width * kCreatureInventoryCellDp;
            const int height = row.height * kCreatureInventoryCellDp;
            auto label = state.creature_inventory.text_view(row.name);
            if (label.empty()) {
                label = state.creature_inventory.text_view(row.resref);
            }
            markup += "<div class=\"creature_inventory_item";
            if (state.creature_inventory.read_only || state.creature_inventory.object.type == ObjectType::creature) { markup += " inventory_draggable"; }
            if (state.creature_inventory_selection >= 0
                && row.source_index
                    == static_cast<uint32_t>(state.creature_inventory_selection)) {
                markup += " selected";
            }
            markup += "\" data-key=\"";
            markup += std::to_string(row.source_index);
            markup += "\" title=\"";
            markup += escape_html(label);
            markup += "\" style=\"left:";
            markup += std::to_string(left);
            markup += "dp;top:";
            markup += std::to_string(top);
            markup += "dp;width:";
            markup += std::to_string(width);
            markup += "dp;height:";
            markup += std::to_string(height);
            markup += "dp\">";
            const auto icon_source = state.creature_inventory.text_view(row.icon_source);
            if (!icon_source.empty()) {
                markup += "<img class=\"creature_inventory_item_icon\" src=\"";
                markup += escape_html(icon_source);
                markup += "\"/>";
            } else {
                markup += "<span class=\"creature_inventory_item_label\">";
                markup += escape_html(label);
                markup += "</span>";
            }
            if (row.infinite || row.stack_size > 1) {
                markup += "<span class=\"creature_inventory_stack\">";
                markup += row.infinite ? "*" : std::to_string(row.stack_size);
                markup += "</span>";
            }
            markup += "</div>";
        }
        markup += "<span class=\"inventory_drop_outline\"></span></div>";
        if (state.creature_inventory.read_only && (state.creature_inventory.status == InventoryViewStatus::loading || state.creature_inventory_page != state.creature_inventory.selected_page)) {
            markup += "<div class=\"property_tree_empty\">Loading inventory page...</div>";
        }
        markup += "<div class=\"creature_inventory_pages\">";
        for (int page = 0; page < state.creature_inventory.page_count; ++page) {
            markup += "<button class=\"creature_inventory_page";
            if (page == state.creature_inventory_page) {
                markup += " active";
            }
            markup += "\" data-page=\"";
            markup += std::to_string(page);
            markup += "\" title=\"Inventory page ";
            markup += std::to_string(page + 1);
            markup += "\">";
            markup += std::to_string(page + 1);
            markup += "</button>";
        }
        markup += "</div>";
    }
    return markup;
}

} // namespace

bool active_creature_inventory_matches_tab(const InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    return active_creature_inventory_object_matches_tab(state, target)
        && (state.creature_inventory.status == InventoryViewStatus::ready
            || (state.creature_inventory.read_only && state.creature_inventory.status == InventoryViewStatus::loading));
}

bool publish_selected_inventory_page(const server::InventoryPageSnapshot& pages,
    std::span<const NamedInspection> summaries, const server::ItemIconViewSnapshot& icons,
    InventoryWorkbenchViewState& state, std::string& error)
{
    return publish_selected_inventory_page(pages, summaries, icons, state.item_icon_cache, state, error);
}

bool publish_selected_inventory_page(const server::InventoryPageSnapshot& pages,
    std::span<const NamedInspection> summaries, const server::ItemIconViewSnapshot& icons,
    ItemIconTextureCache& cache, InventoryWorkbenchViewState& state, std::string& error)
{
    ERRARE("[client/inventory] publish selected page world={} scope={} pages={}",
        pages.context.world, pages.scope.to_ull(), pages.pages.size());
    error.clear();
    if (pages.pages.size() != 1) {
        error = error_with_context("The active inventory widget requires exactly one selected page");
        return false;
    }
    InventoryViewSnapshot next;
    if (!build_selected_inventory_rows(pages, summaries, icons, cache, {&next, 1}, error)) { return false; }
    state.creature_inventory = std::move(next);
    ++state.presentation_generation;
    state.creature_inventory_page = state.creature_inventory.selected_page;
    state.creature_inventory_selection = -1;
    state.creature_inventory_rendered = false;
    state.drag_source.reset();
    state.pending_drop.reset();
    return true;
}

void rebuild_active_creature_inventory(InventoryWorkbenchViewState& state, nw::ObjectHandle object)
{
    if (state.creature_inventory.read_only) { return; }
    // Keep ownership of a held pointer until release, even if a refresh removes
    // its DOM source. The captured epoch/identities will reject stale drops.
    state.pending_drop.reset();
    const ScopedClientEditPhase trace{ClientEditPhase::inventory};
    nw::toolset::build_object_inventory_rows(
        nw::kernel::runtime(), object, state.item_icon_cache, state.creature_inventory);
    ++state.presentation_generation;
    if (state.creature_inventory_page < 0
        || state.creature_inventory_page >= state.creature_inventory.page_count) {
        state.creature_inventory_page = 0;
    }
    if (state.creature_inventory_selection < 0
        || static_cast<size_t>(state.creature_inventory_selection)
            >= state.creature_inventory.inventory.size()) {
        state.creature_inventory_selection = -1;
    }
    state.creature_inventory_rendered = false;
}

void clear_active_creature_inventory(InventoryWorkbenchViewState& state)
{
    ++state.presentation_generation;
    state.pending_drop.reset();
    state.creature_inventory = {};
    state.creature_inventory_page = 0;
    state.creature_inventory_selection = -1;
    state.creature_inventory_rendered = false;
}

bool sync_creature_inventory_window(Rml::ElementDocument* doc, InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target, bool force)
{
    auto* surface = find_el(doc, "creature_inventory_page_surface");
    if (!surface || state.drag_source || (!force && state.creature_inventory_rendered)) {
        return false;
    }

    surface->SetInnerRML(render_creature_inventory_page(state, target));
    if (auto* count = find_el(doc, "creature_inventory_count")) {
        count->SetInnerRML(active_creature_inventory_matches_tab(state, target)
                ? std::to_string(state.creature_inventory.inventory.size())
                : std::string{"0"});
    }
    state.creature_inventory_rendered = true;
    return true;
}

void append_creature_inventory_markup(std::string& content_markup, const InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target)
{
    const bool creature = state.creature_inventory.object.type == nw::ObjectType::creature;
    const bool read_only = state.creature_inventory.read_only;
    content_markup += "<div class=\"creature_inventory_editor";
    if (!creature) {
        content_markup += " item_inventory_editor";
    }
    content_markup += "\">";
    if (read_only) { content_markup += "<div class=\"workspace_read_only\">Drag items to move within this inventory. Equipment and removal are read-only.</div>"; }
    if (creature) {
        content_markup += "<div class=\"creature_inventory_section_header\">Equipment</div>";
    }
    if (creature && active_creature_inventory_matches_tab(state, target)) {
        const auto append_slot = [&](size_t index) {
            const auto& row = state.creature_inventory.equipment[index];
            content_markup += "<div class=\"creature_equipment_slot";
            if (row.assigned()) {
                content_markup += read_only ? " assigned" : " assigned inventory_draggable";
            } else {
                content_markup += " empty";
            }
            content_markup += " creature_equipment_slot_";
            content_markup += kCreatureEquipmentSlotClasses[index];
            content_markup += "\" data-slot=\"";
            content_markup += std::to_string(index);
            content_markup += "\" title=\"";
            content_markup += kCreatureEquipmentSlotLabels[index];
            if (row.assigned()) {
                const auto name = state.creature_inventory.text_view(row.name);
                const auto label = name.empty()
                    ? state.creature_inventory.text_view(row.resref)
                    : name;
                if (!label.empty()) {
                    content_markup += ": ";
                    content_markup += escape_html(label);
                }
            }
            content_markup += "\">";
            const auto icon_source = state.creature_inventory.text_view(row.icon_source);
            if (row.assigned() && !icon_source.empty()) {
                content_markup += "<span class=\"creature_equipment_item_frame\" style=\"width:";
                content_markup += std::to_string(row.icon_visible_width);
                content_markup += "dp;height:";
                content_markup += std::to_string(row.icon_visible_height);
                content_markup += "dp\"><img class=\"creature_equipment_item_icon\" style=\"left:-";
                content_markup += std::to_string(row.icon_visible_x);
                content_markup += "dp;top:-";
                content_markup += std::to_string(row.icon_visible_y);
                content_markup += "dp\" src=\"";
                content_markup += escape_html(icon_source);
                content_markup += "\"/></span>";
            } else if (!row.assigned()) {
                content_markup += "<img class=\"creature_equipment_slot_icon\" src=\"";
                content_markup += kCreatureEquipmentSlotAssets[index];
                content_markup += "\"/>";
            }
            if ((target.area_tab || (target.external && target.preview_tab)) && row.item.type == ObjectType::item) {
                content_markup += "<button class=\"creature_equipment_edit panel_edit_button\" type=\"button\" title=\"";
                content_markup += read_only ? "Inspect equipped item" : "Edit equipped item";
                content_markup += "\" data-slot=\"";
                content_markup += std::to_string(index);
                content_markup += "\"";
                content_markup += "><span class=\"panel_edit_icon\"><span class=\"panel_edit_cap\"></span>"
                                  "<span class=\"panel_edit_body\"></span><span class=\"panel_edit_tip\"></span></span></button>";
            }
            content_markup += "<span class=\"inventory_drop_outline\"></span></div>";
        };

        content_markup += "<div class=\"creature_equipment_standard\">"
                          "<div class=\"creature_equipment_column creature_equipment_right_column\">";
        append_slot(4);
        content_markup += "</div><div class=\"creature_equipment_column creature_equipment_armor_column\">";
        append_slot(1);
        content_markup += "<div class=\"creature_equipment_ammo_row\">";
        append_slot(11);
        append_slot(12);
        append_slot(13);
        content_markup += "</div></div><div class=\"creature_equipment_column creature_equipment_left_column\">";
        append_slot(5);
        append_slot(10);
        content_markup += "</div><div class=\"creature_equipment_column creature_equipment_wearables_column\">";
        append_slot(0);
        append_slot(3);
        content_markup += "<div class=\"creature_equipment_jewelry_row\"><div>";
        append_slot(8);
        append_slot(7);
        content_markup += "</div>";
        append_slot(9);
        content_markup += "</div></div><div class=\"creature_equipment_column creature_equipment_cloak_column\">";
        append_slot(6);
        append_slot(2);
        content_markup += "</div></div><div class=\"creature_equipment_creature_header\">Creature Slots</div>"
                          "<div class=\"creature_equipment_creature\">";
        for (const size_t index : kCreatureNaturalEquipmentOrder) {
            append_slot(index);
        }
        content_markup += "</div>";
    } else if (creature) {
        content_markup += "<div class=\"creature_equipment_grid_empty\"></div>";
    }
    content_markup += "<div class=\"creature_inventory_header\"><span>Inventory</span>"
                      "<span id=\"creature_inventory_count\" class=\"property_tree_count\">";
    content_markup += active_creature_inventory_matches_tab(state, target)
        ? std::to_string(state.creature_inventory.inventory.size())
        : std::string{"0"};
    content_markup += "</span></div><div id=\"creature_inventory_page_surface\" "
                      "class=\"creature_inventory_page_surface\">";
    content_markup += render_creature_inventory_page(state, target);
    content_markup += "</div><div class=\"data_collection_action_bar\">";
    if (target.area_tab || (target.external && target.preview_tab)) {
        content_markup += "<button class=\"inventory_item_edit data_collection_action panel_edit_button\" type=\"button\" title=\"";
        content_markup += read_only ? "Inspect selected item" : "Edit selected item";
        content_markup += "\"";
        content_markup += "><span class=\"panel_edit_icon\"><span class=\"panel_edit_cap\"></span>"
                          "<span class=\"panel_edit_body\"></span><span class=\"panel_edit_tip\"></span></span></button>";
    }
    content_markup += "<button id=\"creature_inventory_remove\" type=\"button\" "
                      "class=\"creature_inventory_remove data_collection_action remove\" "
                      "title=\"Remove selected inventory item\"";
    if (read_only) { content_markup += " disabled"; }
    content_markup += "><span class=\"data_collection_action_mark horizontal\"></span>"
                      "</button></div></div>";
}

static std::optional<InventoryWorkbenchClick> capture_inventory_control(
    Rml::Element* hit, const InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target,
    const WorkspaceState& workspace, uint64_t module_generation)
{
    auto* control = find_ancestor_with_class(hit, "creature_equipment_slot");
    auto kind = InventoryWorkbenchClickKind::equipment;
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_inventory_item");
        kind = InventoryWorkbenchClickKind::item;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_inventory_page");
        kind = InventoryWorkbenchClickKind::page;
    }
    if (!control) {
        control = find_ancestor_with_class(hit, "creature_inventory_remove");
        kind = InventoryWorkbenchClickKind::remove;
    }
    if (!control) { return std::nullopt; }
    InventoryWorkbenchClick click;
    click.release_phase = ClientRmlForwardPhase::before_native;
    const auto index = kind == InventoryWorkbenchClickKind::remove
        ? std::optional{state.creature_inventory_selection}
        : control_integer(control, kind == InventoryWorkbenchClickKind::equipment ? "data-slot" : kind == InventoryWorkbenchClickKind::item ? "data-key"
                                                                                                                                            : "data-page");
    if (!index || *index < 0 || !workspace.active_tab() || !active_creature_inventory_matches_tab(state, target)
        || state.creature_inventory.object != target.object || !object_has_grid_inventory(target.object.type)) { return click; }
    const auto& inventory = state.creature_inventory;
    if (inventory.read_only && kind != InventoryWorkbenchClickKind::item && kind != InventoryWorkbenchClickKind::page
        && (!workspace.read_only || (kind != InventoryWorkbenchClickKind::equipment && kind != InventoryWorkbenchClickKind::remove))) { return click; }
    if (kind == InventoryWorkbenchClickKind::equipment) {
        if (static_cast<size_t>(*index) >= inventory.equipment.size()) { return click; }
        if (target.object.type != ObjectType::creature) { return click; }
        click.equipped_item = inventory.equipment[static_cast<size_t>(*index)].item;
        if (click.equipped_item.type != ObjectType::invalid && click.equipped_item.type != ObjectType::item) { return click; }
        if (state.creature_inventory_selection >= 0) {
            const auto* row = displayed_item(state, state.creature_inventory_selection);
            if (!row || row->item.type != ObjectType::item) { return click; }
            click.inventory_item = row->item;
        }
    } else if (kind == InventoryWorkbenchClickKind::item || kind == InventoryWorkbenchClickKind::remove) {
        const auto* row = displayed_item(state, *index);
        if (!row || row->item.type != ObjectType::item) { return click; }
        click.inventory_item = row->item;
    } else {
        if (*index >= inventory.page_count) { return click; }
    }
    click.kind = kind;
    click.object = target.object;
    click.module_generation = module_generation;
    click.mutation_epoch = object_mutation_state().epoch;
    click.presentation_generation = state.presentation_generation;
    click.index = *index;
    click.selection = state.creature_inventory_selection;
    click.page = state.creature_inventory_page;
    click.tab_id = workspace.active_tab_id();
    return click;
}

std::optional<InventoryWorkbenchClick> capture_inventory_workbench_click(
    Rml::Element* hit, const InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target,
    const WorkspaceState& workspace, uint64_t module_generation)
{
    auto click = capture_inventory_control(hit, state, target, workspace, module_generation);
    // Equipment ownership changes only on a drop. Ordinary clicks still select
    // carried items for the existing edit/remove controls.
    if (click && click->kind == InventoryWorkbenchClickKind::equipment) { click->kind = InventoryWorkbenchClickKind::none; }
    return click;
}

void cancel_inventory_workbench_drag(Rml::ElementDocument* doc, InventoryWorkbenchViewState& state)
{
    const bool dragging = state.drag_source.has_value();
    state.drag_source.reset();
    state.pending_drop.reset();
    state.creature_inventory_rendered = false;
    if (dragging && doc) {
        clear_inventory_drag_feedback(doc);
        doc->GetContext()->ProcessMouseLeave();
        doc->GetContext()->ProcessMouseButtonUp(0, 0);
    }
}

void process_inventory_workbench_drag(Rml::Event& event, InventoryWorkbenchViewState& state,
    ObjectWorkbenchTarget target, const WorkspaceState& workspace, uint64_t module_generation)
{
    auto* hit = event.GetTargetElement();
    if (!hit) { return; }
    const auto& type = event.GetType();
    if (type == "dragend") {
        clear_inventory_drag_feedback(hit->GetOwnerDocument());
        state.drag_source.reset();
        state.creature_inventory_rendered = false;
        return;
    }
    auto* slot = find_ancestor_with_class(hit, "creature_equipment_slot");
    auto* board = find_ancestor_with_class(hit, "creature_inventory_board");
    if (type == "dragout") {
        if (auto* destination = slot ? slot : board) {
            destination->SetClass("inventory_drop_target", false);
            destination->SetClass("inventory_drop_invalid", false);
        }
        return;
    }
    if (type == "dragstart") {
        if (!state.creature_inventory.read_only && target.object.type != ObjectType::creature) { return; }
        auto source = capture_inventory_control(hit, state, target, workspace, module_generation);
        if (!source || (source->kind != InventoryWorkbenchClickKind::item && source->kind != InventoryWorkbenchClickKind::equipment)) { return; }
        if (source->kind == InventoryWorkbenchClickKind::equipment && source->equipped_item.type != ObjectType::item) { return; }
        const bool carried = source->kind == InventoryWorkbenchClickKind::item;
        if (state.creature_inventory.read_only) {
            if (carried) {
                const auto* row = displayed_item(state, source->index);
                if (!row || !begin_inventory_drag(state.drag_geometry, row->width, row->height, *hit, event, true)) { return; }
            } else {
                if (!begin_inventory_drag(state.drag_geometry, 1, 1, *hit, event, false)) { return; }
            }
        } else if (!begin_inventory_drag(state.drag_geometry, carried ? source->inventory_item : source->equipped_item, *hit, event, carried)) {
            return;
        }
        state.creature_inventory_selection = carried ? source->index : -1;
        source->selection = state.creature_inventory_selection;
        state.pending_drop.reset();
        state.drag_source = std::move(source);
        hit->SetClass("inventory_drag_source", true);
        event.StopPropagation();
        return;
    }
    if ((type != "dragover" && type != "dragmove" && type != "dragdrop") || !state.drag_source) { return; }
    const auto& source = *state.drag_source;
    if (!target.matches_active_tab || source.object != target.object || state.creature_inventory.object != source.object
        || workspace.active_tab_id() != source.tab_id || module_generation != source.module_generation
        || source.presentation_generation != state.presentation_generation
        || (!state.creature_inventory.read_only && object_mutation_state().epoch != source.mutation_epoch)
        || state.creature_inventory_selection != source.selection || state.creature_inventory_page != source.page) { return; }
    std::optional<InventoryWorkbenchClick> request;
    Rml::Element* destination = nullptr;
    if (source.kind == InventoryWorkbenchClickKind::item && slot) {
        request = capture_inventory_control(slot, state, target, workspace, module_generation);
        destination = slot;
    } else if (board) {
        request = source;
        request->kind = InventoryWorkbenchClickKind::placement;
        request->inventory_cell = inventory_drag_cell(state.drag_geometry, *board, event, state.creature_inventory_page);
        destination = board;
    }
    if (!request || (request->kind != InventoryWorkbenchClickKind::equipment && request->kind != InventoryWorkbenchClickKind::placement)) { return; }
    event.StopPropagation();
    if (state.creature_inventory.read_only) {
        if (request->kind == InventoryWorkbenchClickKind::equipment && source.kind == InventoryWorkbenchClickKind::item) {
            destination->SetClass("inventory_drop_target", type != "dragdrop");
            destination->SetClass("inventory_drop_invalid", false);
            if (type == "dragdrop") { state.pending_drop = std::move(request); }
            return;
        }
        if (request->kind != InventoryWorkbenchClickKind::placement) { return; }
        if (source.kind == InventoryWorkbenchClickKind::equipment) {
            const auto cell = request->inventory_cell;
            const bool in_bounds = cell.page >= 0 && cell.page < state.creature_inventory.page_count
                && cell.row >= 0 && cell.row < state.creature_inventory.row_count
                && cell.col >= 0 && cell.col < state.creature_inventory.column_count;
            show_inventory_drag_cells(*destination, state.drag_geometry, cell, in_bounds);
            if (type == "dragdrop" && in_bounds) { state.pending_drop = std::move(request); }
            return;
        }
        const auto* row = displayed_item(state, source.index);
        if (!row || row->item != source.inventory_item) { return; }
        const bool allowed = received_inventory_destination(state, *row, request->inventory_cell);
        show_inventory_drag_cells(*destination, state.drag_geometry, request->inventory_cell, allowed);
        if (type == "dragdrop" && allowed) { state.pending_drop = std::move(request); }
        return;
    }
    const auto* creature = kernel::objects().get<Creature>(source.object);
    if (!creature || request->index < 0) { return; }
    std::optional<CreatureInventoryEditBatch> edit;
    if (request->kind == InventoryWorkbenchClickKind::placement && request->selection >= 0) {
        if (live_inventory_item(creature->inventory(), request->index) != source.inventory_item) { return; }
        const std::array placements{InventoryPlacement{source.inventory_item, request->inventory_cell}};
        edit = prepare_equipment_changes(source.object, {}, placements);
    } else {
        if (request->index >= 18) { return; }
        const auto* equipped = get_equipped_item(creature, static_cast<EquipIndex>(request->index));
        if ((equipped ? equipped->handle() : ObjectHandle{}) != request->equipped_item
            || (request->selection >= 0 && live_inventory_item(creature->inventory(), request->selection) != source.inventory_item)) { return; }
        const auto equipment_slot = static_cast<EquipIndex>(request->index);
        edit = request->selection >= 0
            ? make_creature_inventory_equip_edit(source.object, request->selection, equipment_slot)
            : make_creature_inventory_unequip_edit(source.object, equipment_slot, request->inventory_cell);
    }
    if (request->kind == InventoryWorkbenchClickKind::placement) {
        show_inventory_drag_cells(*destination, state.drag_geometry, request->inventory_cell, edit.has_value());
    } else {
        destination->SetClass("inventory_drop_target", edit.has_value() && type != "dragdrop");
        destination->SetClass("inventory_drop_invalid", !edit && type != "dragdrop");
    }
    // The backend repeats validation on release and reports incompatible slots
    // or insufficient space through the existing authoring command output.
    if (type == "dragdrop") { state.pending_drop = std::move(request); }
}

bool apply_inventory_workbench_click(InventoryWorkbenchClick& click,
    InventoryWorkbenchViewState& state, ObjectWorkbenchTarget target,
    const WorkspaceState& workspace, ToolsetBackend& backend,
    ShellController& shell, const CommandContext& context)
{
    const auto kind = std::exchange(click.kind, InventoryWorkbenchClickKind::none);
    if (kind == InventoryWorkbenchClickKind::none || kind > InventoryWorkbenchClickKind::placement || click.index < 0
        || click.release_phase != ClientRmlForwardPhase::before_native || !active_creature_inventory_matches_tab(state, target)
        || target.object != click.object || state.creature_inventory.object != click.object
        || !workspace.active_tab() || workspace.active_tab_id() != click.tab_id || context.active_tab_id != click.tab_id
        || context.workspace != &workspace || click.presentation_generation != state.presentation_generation
        || backend.module_generation() != click.module_generation
        || state.creature_inventory_selection != click.selection || state.creature_inventory_page != click.page) { return false; }
    if (state.creature_inventory.read_only) {
        auto* authoring = backend.server_authoring();
        const auto authoring_idle = [&]() {
            return workspace.read_only && authoring && !authoring->pending && authoring->outgoing.empty()
                && !authoring->integer_edit && !authoring->string_edit && !authoring->variable_edit
                && !authoring->spatial_edit && !authoring->member_edit && !authoring->tile_edit
                && !authoring->placement_edit
                && (authoring->phase == BrowserAuthoringPhase::ready || authoring->phase == BrowserAuthoringPhase::disabled);
        };
        if (kind == InventoryWorkbenchClickKind::placement) {
            if (!authoring_idle()) { return false; }
            if (click.selection < 0) {
                if (click.object.type != ObjectType::creature || click.index >= 18
                    || click.equipped_item.type != ObjectType::item
                    || state.creature_inventory.equipment[static_cast<size_t>(click.index)].item != click.equipped_item) { return false; }
                std::array<std::pair<uint16_t, uint16_t>, 1> positions;
                if (!inventory_slots_to_xy(state.creature_inventory.row_count, {&click.inventory_cell, 1}, positions)) { return false; }
                authoring->placement_edit = BrowserPlacementEdit{state.presentation_generation, 0, {},
                    {{click.object, click.equipped_item, static_cast<uint8_t>(click.index), false, true, positions[0].first, positions[0].second, click.equipped_item}}};
                return true;
            }
            const auto* row = displayed_item(state, click.index);
            if (!row || row->item != click.inventory_item
                || !received_inventory_destination(state, *row, click.inventory_cell)) { return false; }
            const std::array slots{InventorySlot{row->page, row->row, row->column}, click.inventory_cell};
            std::array<std::pair<uint16_t, uint16_t>, 2> positions;
            if (!inventory_slots_to_xy(state.creature_inventory.row_count, slots, positions)) { return false; }
            const InventoryPosition before{positions[0].first, positions[0].second}, after{positions[1].first, positions[1].second};
            if (before != after) {
                authoring->placement_edit = BrowserPlacementEdit{state.presentation_generation, 0, {{{click.object, click.inventory_item}, before, after}}};
            }
            return true;
        }
        if (kind == InventoryWorkbenchClickKind::equipment) {
            if (!authoring_idle() || click.object.type != ObjectType::creature || click.index >= 18) { return false; }
            const auto expected_equipped = state.creature_inventory.equipment[static_cast<size_t>(click.index)].item;
            if (expected_equipped != click.equipped_item) { return false; }
            if (click.selection >= 0) {
                const auto* row = displayed_item(state, click.selection);
                if (!row || row->item != click.inventory_item) { return false; }
                const InventorySlot src{row->page, row->row, row->column};
                std::array<std::pair<uint16_t, uint16_t>, 1> positions;
                if (!inventory_slots_to_xy(state.creature_inventory.row_count, {&src, 1}, positions)) { return false; }
                authoring->placement_edit = BrowserPlacementEdit{state.presentation_generation, 0, {},
                    {{click.object, click.inventory_item, static_cast<uint8_t>(click.index), true, false, positions[0].first, positions[0].second, expected_equipped}}};
                state.creature_inventory_selection = -1;
                return true;
            }
            if (expected_equipped.type == ObjectType::item) {
                authoring->placement_edit = BrowserPlacementEdit{state.presentation_generation, 0, {},
                    {{click.object, expected_equipped, static_cast<uint8_t>(click.index), false, false, 0, 0, expected_equipped}}};
                return true;
            }
            return false;
        }
        if (kind == InventoryWorkbenchClickKind::remove) {
            if (!authoring_idle() || click.index != click.selection || click.inventory_item.type != ObjectType::item) { return false; }
            const auto* row = displayed_item(state, click.index);
            if (!row || row->item != click.inventory_item) { return false; }
            const InventorySlot src{row->page, row->row, row->column};
            std::array<std::pair<uint16_t, uint16_t>, 1> positions;
            if (!inventory_slots_to_xy(state.creature_inventory.row_count, {&src, 1}, positions)) { return false; }
            authoring->placement_edit = BrowserPlacementEdit{state.presentation_generation, 0, {}, {},
                {{click.object, click.inventory_item, server::WorkspaceCollection::inventory, positions[0].first, positions[0].second, inventory_slot_grid}}};
            state.creature_inventory_selection = -1;
            return true;
        }
        if (kind == InventoryWorkbenchClickKind::page) {
            if (click.index >= state.creature_inventory.page_count) { return false; }
            state.creature_inventory_page = click.index;
            state.creature_inventory_selection = -1;
        } else if (kind == InventoryWorkbenchClickKind::item) {
            const auto* row = displayed_item(state, click.index);
            if (!row || row->item != click.inventory_item) { return false; }
            state.creature_inventory_selection = click.index;
        } else {
            return false;
        }
        state.creature_inventory_rendered = false;
        return true;
    }
    if (smalls_rmlui_host().active_object() != click.object || object_mutation_state().epoch != click.mutation_epoch) { return false; }
    const auto* inventory = live_grid_inventory(click.object);
    if (!inventory || inventory->pages() <= 0 || inventory->pages() > UINT8_MAX
        || inventory->rows() <= 0 || inventory->rows() > Inventory::max_rows
        || inventory->columns() <= 0 || inventory->columns() > Inventory::max_columns
        || inventory->pages() != state.creature_inventory.page_count
        || inventory->rows() != state.creature_inventory.row_count || inventory->columns() != state.creature_inventory.column_count) { return false; }
    if (kind == InventoryWorkbenchClickKind::placement) {
        std::optional<CreatureInventoryEditBatch> edit;
        if (click.selection >= 0) {
            if (live_inventory_item(*inventory, click.index) != click.inventory_item) { return false; }
            const std::array placements{InventoryPlacement{click.inventory_item, click.inventory_cell}};
            edit = prepare_equipment_changes(click.object, {}, placements);
        } else {
            const auto* creature = kernel::objects().get<Creature>(click.object);
            const auto* item = creature && click.index < 18 ? get_equipped_item(creature, static_cast<EquipIndex>(click.index)) : nullptr;
            if (!item || item->handle() != click.equipped_item) { return false; }
            edit = make_creature_inventory_unequip_edit(click.object, static_cast<EquipIndex>(click.index), click.inventory_cell);
        }
        if (!edit) {
            shell.append_output("warn", "That inventory space is occupied or outside the pack.");
            return true;
        }
        const auto result = backend.edit_creature_inventory(std::move(*edit), context);
        if (result.ok()) { state.creature_inventory_selection = -1; }
        append_command_results(shell, {&result, 1});
        return true;
    }
    if (kind == InventoryWorkbenchClickKind::page) {
        if (click.index >= inventory->pages()) { return false; }
        state.creature_inventory_page = click.index;
        state.creature_inventory_selection = -1;
        return true;
    }
    if (kind == InventoryWorkbenchClickKind::item) {
        if (click.inventory_item.type != ObjectType::item || live_inventory_item(*inventory, click.index) != click.inventory_item) { return false; }
        state.creature_inventory_selection = click.index;
        return true;
    }
    if (kind == InventoryWorkbenchClickKind::remove) {
        if (click.index != click.selection || click.inventory_item.type != ObjectType::item
            || live_inventory_item(*inventory, click.index) != click.inventory_item) { return false; }
        CommandInvocation invocation;
        invocation.command_id = "object.inventory.remove";
        invocation.args.push_back(CommandArg::positional_string(std::to_string(click.index)));
        const auto result = backend.execute_command(std::move(invocation), context);
        if (result.ok()) { state.creature_inventory_selection = -1; }
        append_command_results(shell, {&result, 1});
        return true;
    }
    const auto* creature = kernel::objects().get<Creature>(click.object);
    if (!creature || static_cast<size_t>(click.index) >= creature->equipment.equips.size()) { return false; }
    const auto& equipped = creature->equipment.equips[static_cast<size_t>(click.index)];
    const auto* item = equip_item_ptr(equipped);
    const ObjectHandle equipped_item = item ? item->handle() : ObjectHandle{};
    if (equipped_item != click.equipped_item || (!item && !equipped.empty())) { return false; }
    CommandInvocation invocation;
    if (click.selection >= 0) {
        if (click.inventory_item.type != ObjectType::item || live_inventory_item(*inventory, click.selection) != click.inventory_item) { return false; }
        invocation.command_id = "object.creature.equip_inventory_item";
        invocation.args.reserve(2);
        invocation.args.push_back(CommandArg::positional_string(std::to_string(click.selection)));
        invocation.args.push_back(CommandArg::positional_string(std::to_string(click.index)));
    } else if (click.equipped_item.type == ObjectType::item) {
        invocation.command_id = "object.creature.unequip_slot";
        invocation.args.push_back(CommandArg::positional_string(std::to_string(click.index)));
    } else {
        return click.selection == -1;
    }
    const auto result = backend.execute_command(std::move(invocation), context);
    if (result.ok()) { state.creature_inventory_selection = -1; }
    append_command_results(shell, {&result, 1});
    return true;
}

CommandResult submit_inventory_workbench_commands(InventoryWorkbenchViewState& state,
    ObjectWorkbenchTarget target, const WorkspaceState& workspace, ToolsetBackend& backend,
    const CommandInvocation& invocation, CommandContext&)
{
    const auto reject = [](std::string message) {
        return CommandResult{CommandStatus::rejected, std::move(message), CommandOutputChannel::warn};
    };
    auto* authoring = backend.server_authoring();
    if (!workspace.read_only || !state.creature_inventory.read_only
        || !active_creature_inventory_matches_tab(state, target)
        || state.creature_inventory.status != InventoryViewStatus::ready
        || state.creature_inventory.selected_page != state.creature_inventory_page
        || !authoring) {
        return reject("Server inventory selection is unavailable");
    }
    if (authoring->pending || !authoring->outgoing.empty()
        || authoring->integer_edit || authoring->string_edit || authoring->variable_edit
        || authoring->spatial_edit || authoring->member_edit || authoring->tile_edit
        || authoring->placement_edit || authoring->array_edit || authoring->record_edit
        || (authoring->phase != BrowserAuthoringPhase::ready && authoring->phase != BrowserAuthoringPhase::disabled)) {
        return reject("Wait for the current edit before changing Creature equipment");
    }
    const auto parse_u32 = [](std::string_view text) -> std::optional<uint32_t> {
        if (text.empty()) { return std::nullopt; }
        uint32_t value = 0;
        const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (ec != std::errc{} || ptr != text.data() + text.size()) { return std::nullopt; }
        return value;
    };
    const auto owner = state.creature_inventory.object;
    if (invocation.command_id == "object.creature.equip_inventory_item") {
        const auto inv_index = parse_u32(command_arg_string(invocation.args, 0));
        const auto slot_index = parse_u32(command_arg_string(invocation.args, 1));
        if (invocation.args.size() != 2 || !inv_index || !slot_index || *slot_index >= 18) {
            return reject("Usage: object.creature.equip_inventory_item <inventory-index> <slot-index>");
        }
        if (owner.type != ObjectType::creature) {
            return reject("Only Creatures have equipment slots");
        }
        const auto* row = displayed_item(state, static_cast<int32_t>(*inv_index));
        if (!row || row->item.type != ObjectType::item) {
            return reject("Inventory selection is stale or not on the displayed page");
        }
        const InventorySlot src{row->page, row->row, row->column};
        std::array<std::pair<uint16_t, uint16_t>, 1> positions;
        if (!inventory_slots_to_xy(state.creature_inventory.row_count, {&src, 1}, positions)) {
            return reject("Inventory coordinates are invalid");
        }
        const auto expected_equipped = state.creature_inventory.equipment[*slot_index].item;
        authoring->placement_edit = BrowserPlacementEdit{state.presentation_generation, 0, {},
            {{owner, row->item, static_cast<uint8_t>(*slot_index), true, false, positions[0].first, positions[0].second, expected_equipped}}};
        state.creature_inventory_selection = -1;
        return CommandResult{CommandStatus::pending, "Submitting Creature equipment edit...", CommandOutputChannel::none};
    }
    if (invocation.command_id == "object.creature.unequip_slot") {
        const auto slot_index = parse_u32(command_arg_string(invocation.args, 0));
        if (invocation.args.size() != 1 || !slot_index || *slot_index >= 18) {
            return reject("Usage: object.creature.unequip_slot <slot-index>");
        }
        if (owner.type != ObjectType::creature) {
            return reject("Only Creatures have equipment slots");
        }
        const auto expected_equipped = state.creature_inventory.equipment[*slot_index].item;
        if (expected_equipped.type != ObjectType::item) {
            return reject("Equipment slot is empty or stale");
        }
        authoring->placement_edit = BrowserPlacementEdit{state.presentation_generation, 0, {},
            {{owner, expected_equipped, static_cast<uint8_t>(*slot_index), false, false, 0, 0, expected_equipped}}};
        return CommandResult{CommandStatus::pending, "Submitting Creature unequip edit...", CommandOutputChannel::none};
    }
    if (invocation.command_id == "object.inventory.remove") {
        const auto inv_index = parse_u32(command_arg_string(invocation.args, 0));
        if (invocation.args.size() != 1 || !inv_index) {
            return reject("Select a current inventory item before removing it");
        }
        const auto* row = displayed_item(state, static_cast<int32_t>(*inv_index));
        if (!row || row->item.type != ObjectType::item) {
            return reject("Inventory selection is stale or not on the displayed page");
        }
        const InventorySlot src{row->page, row->row, row->column};
        std::array<std::pair<uint16_t, uint16_t>, 1> positions;
        if (!inventory_slots_to_xy(state.creature_inventory.row_count, {&src, 1}, positions)) {
            return reject("Inventory coordinates are invalid");
        }
        authoring->placement_edit = BrowserPlacementEdit{state.presentation_generation, 0, {}, {},
            {{owner, row->item, server::WorkspaceCollection::inventory, positions[0].first, positions[0].second, inventory_slot_grid}}};
        state.creature_inventory_selection = -1;
        return CommandResult{CommandStatus::pending, "Submitting inventory removal...", CommandOutputChannel::none};
    }
    return reject("Unsupported server inventory command");
}

} // namespace nw::toolset
