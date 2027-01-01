#include "play_preview_inventory.hpp"
#include "browser_view.hpp"
#include "client_runtime.hpp"
#include "live_session.hpp"

#include <RmlUi/Core.h>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/equipment_changes.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <algorithm>
#include <bit>
#include <charconv>
#include <fmt/format.h>

namespace nw::toolset {
namespace {
constexpr int inventory_cell_dp = 32;
constexpr int inventory_page_buttons = 6; // Fit between the arrows on a 320dp board.

// NWN equipment indices match the existing native slot protocol. These are
// presentation coordinates, not equipment eligibility or gameplay policy.
struct EquipmentSlotView {
    const char* name;
    const char* asset;
    int x, y, width, height;
};
constexpr std::array equipment_slots{
    EquipmentSlotView{"Head", "helm", 224, 0, 64, 64},
    EquipmentSlotView{"Chest", "armor", 80, 0, 64, 120},
    EquipmentSlotView{"Boots", "boots", 296, 128, 64, 64},
    EquipmentSlotView{"Arms", "gloves", 224, 72, 64, 32},
    EquipmentSlotView{"Right hand", "right", 0, 0, 64, 192},
    EquipmentSlotView{"Left hand", "left", 160, 0, 64, 128},
    EquipmentSlotView{"Cloak", "cloak", 296, 0, 64, 120},
    EquipmentSlotView{"Left ring", "ring", 224, 152, 32, 32},
    EquipmentSlotView{"Right ring", "ring", 224, 120, 32, 32},
    EquipmentSlotView{"Neck", "amulet", 256, 120, 32, 64},
    EquipmentSlotView{"Belt", "belt", 160, 144, 64, 32},
    EquipmentSlotView{"Arrows", "arrow", 64, 128, 32, 64},
    EquipmentSlotView{"Bullets", "sling", 96, 128, 32, 32},
    EquipmentSlotView{"Bolts", "bolts", 128, 128, 32, 64},
};

std::string escaped(std::string_view text)
{
    return Rml::StringUtilities::EncodeRml(std::string{text});
}

std::optional<size_t> element_index(Rml::Element& element, const char* attribute)
{
    const auto text = element.GetAttribute<Rml::String>(attribute, "");
    size_t index = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), index);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) { return std::nullopt; }
    return index;
}

Rml::Element* drop_target(Rml::Element* element)
{
    for (; element; element = element->GetParentNode()) {
        if (element->IsClassSet("preview_equipment_slot") || element->IsClassSet("preview_inventory_page") || element->GetId() == "preview_inventory_board" || element->GetId() == "preview_loot_board") { return element; }
    }
    return nullptr;
}

std::optional<PreviewItemRequest> inventory_drop_request(const PlayPreviewState& preview,
    Rml::Element& target, const Rml::Event& event)
{
    const auto& drag = *preview.inventory_dragging;
    if (target.GetId() == "preview_loot_board") {
        if (drag.slot >= 0 || preview.loot_chest.type == ObjectType::creature) { return std::nullopt; }
        const auto cell = inventory_drag_cell(preview.inventory_drag, target, event, preview.loot_page);
        return PreviewItemRequest{drag.item, -1, PreviewItemAction::move_inventory, cell};
    }
    if (!drag.quantity && !drag.from_loot() && drag.slot < 0 && target.IsClassSet("preview_equipment_slot")) {
        const auto slot = element_index(target, "data-slot");
        if (!slot || *slot >= equipment_slots.size()) { return std::nullopt; }
        return PreviewItemRequest{drag.item, static_cast<int32_t>(*slot), PreviewItemAction::equip};
    }
    if (target.GetId() == "preview_inventory_board") {
        const auto cell = inventory_drag_cell(preview.inventory_drag, target, event, preview.inventory_page);
        const auto action = drag.slot < 0 ? PreviewItemAction::move_inventory : PreviewItemAction::unequip;
        return PreviewItemRequest{drag.item, drag.slot, action, cell};
    }
    return std::nullopt;
}

uint64_t inventory_revision(const PlayPreviewState& preview)
{
    if (!preview.live_inventory) { return toolset_preview_item_world(preview.session).revision; }
    const auto& snapshot = preview.live_inventory->inventory;
    return snapshot ? snapshot->grid.context.sequence : UINT64_MAX;
}

ObjectHandle inventory_owner(const PlayPreviewState& preview)
{
    return preview.live_inventory ? preview.live_inventory->controlled_actor : preview.session.actor();
}

bool current_inventory(const PlayPreviewState& preview)
{
    return preview.inventory_actor == inventory_owner(preview)
        && preview.inventory_revision == inventory_revision(preview)
        && preview.inventory_rows.status == InventoryViewStatus::ready;
}

void request_page(PlayPreviewState& preview, int32_t page)
{
    const LiveActionRequest request{.kind = server::SimCommandKind::inventory_page, .param0 = page};
    if (!enqueue_live_actions(*preview.live_inventory, {&request, 1}).enqueued) {
        LOG_F(INFO, "[inventory] Inventory request failed. Try again.");
    } else if (preview.inventory_dragging) {
        preview.inventory_dragging->requested_page = page;
    }
}

void send_grid_command(PlayPreviewState& preview, const server::SimCommand& cmd)
{
    const auto operation = static_cast<server::LootOperation>(cmd.flags);
    bool sent = false;
    if (auto* live = preview.live_inventory) {
        const LiveActionRequest request{cmd.kind, cmd.target, {}, cmd.param0, cmd.param1, cmd.param2, cmd.flags, cmd.stack};
        sent = enqueue_live_actions(*live, {&request, 1}).enqueued != 0;
        if (operation == server::LootOperation::close) { live->loot.reset(); }
    } else {
        sent = preview.session.queue_loot(cmd);
    }
    if (sent && preview.inventory_dragging && operation == server::LootOperation::page) {
        preview.inventory_dragging->requested_loot_page = cmd.param2;
    }
    if (!sent) {
        LOG_F(INFO, "[inventory] Inventory request failed. Try again.");
    }
}

server::SimCommand grid_command(const PlayPreviewState& preview, server::LootOperation operation, ObjectHandle item, int32_t cell)
{
    const auto key = item.to_ull();
    return {.target = operation == server::LootOperation::pack ? preview.inventory_actor : preview.loot_chest,
        .param0 = std::bit_cast<int32_t>(uint32_t(key)),
        .param1 = std::bit_cast<int32_t>(uint32_t(key >> 32)),
        .param2 = cell,
        .kind = server::SimCommandKind::loot,
        .flags = static_cast<uint8_t>(operation)};
}

void request_loot(PlayPreviewState& preview, server::LootOperation operation, ObjectHandle item = ObjectHandle{}, int32_t cell = -1)
{
    if (preview.loot_chest != ObjectHandle{}) { send_grid_command(preview, grid_command(preview, operation, item, cell)); }
}

bool inventory_drop_allowed(const PlayPreviewState& preview, const PreviewItemRequest& request, bool into_loot,
    ObjectHandle& onto)
{
    const auto& rows = into_loot ? preview.loot_rows : preview.inventory_rows;
    if (request.action != PreviewItemAction::equip) {
        // Use the displayed bottom-anchored rectangles for both play paths.
        // A move can overlap its own old cells. The simulation rechecks on commit.
        const auto cell = request.inventory_cell;
        const auto& drag = preview.inventory_drag;
        const int top = cell.row + 1 - drag.height;
        const int right = cell.col + drag.width;
        if (top < 0 || cell.row >= rows.row_count || cell.col < 0 || right > rows.column_count) { return false; }
        for (const auto& row : rows.inventory) {
            if (row.page != cell.page || row.column >= right || row.column + row.width <= cell.col
                || row.row < top || row.row - row.height >= cell.row) { continue; }
            const auto& held = *preview.inventory_dragging;
            if (row.item == request.item && !held.quantity) { continue; }
            // Only a complete matching footprint is a merge candidate. The
            // simulation compares private item properties and enforces caps.
            if (row.item == request.item || row.infinite || !held.stack_size
                || row.stack_size < 1 || row.stack_size >= row.stack_limit || held.quantity > row.stack_limit - row.stack_size
                || held.resref != rows.text_view(row.resref)
                || row.column != cell.col || row.row != cell.row || row.width != drag.width || row.height != drag.height) { return false; }
            onto = row.item;
        }
        return true;
    }
    // Live handles belong to the server. It checks proficiency and space
    // for displaced gear, which may require a different page.
    if (preview.live_inventory) { return true; }
    auto& rt = kernel::runtime();
    auto actor_val = smalls::Value::make_object(preview.inventory_actor);
    actor_val.type_id = rt.object_subtype_for_tag(preview.inventory_actor.type);
    auto item_val = smalls::Value::make_object(request.item);
    item_val.type_id = rt.object_subtype_for_tag(request.item.type);
    const Vector<smalls::Value> args{actor_val, item_val, smalls::Value::make_int(request.slot)};
    const auto result = rt.execute_script("nwn1.item", "can_equip_item", args);
    if (!result.ok() || result.value.type_id != rt.bool_type() || !result.value.data.bval) {
        return false;
    }
    const std::array changes{EquipmentChange{request.slot, rows.equipment[request.slot].item, request.item}};
    return prepare_equipment_changes(preview.inventory_actor, changes).has_value();
}

void append_equipment_slots(const PlayPreviewState& preview, std::string& markup)
{
    // The inventory can first open after a kernel reload. Keep the installed
    // UI location independent of the current module and working directory.
    static const auto slot_prefix = escaped(rml_file_source(resolve_client_ui_dir() / "inv_slot_"));
    const auto& rows = preview.inventory_rows;
    for (size_t slot = 0; slot < equipment_slots.size(); ++slot) {
        const auto& view = equipment_slots[slot];
        const auto& row = rows.equipment[slot];
        const auto name = rows.text_view(row.name);
        const bool hidden = (preview.hidden_slots & (1u << slot)) != 0;
        markup += fmt::format("<button class=\"preview_equipment_slot {}\" data-slot=\"{}\" title=\"{}\" style=\"left:{}dp;top:{}dp;width:{}dp;height:{}dp\">",
            row.assigned() ? (hidden ? "assigned concealed" : "assigned") : "empty", slot,
            row.assigned() ? escaped(name) : view.name, view.x, view.y, view.width, view.height);
        const auto icon = rows.text_view(row.icon_source);
        if (row.assigned() && !icon.empty()) {
            markup += fmt::format("<span class=\"preview_equipment_image\" style=\"width:{}dp;height:{}dp\"><img style=\"left:-{}dp;top:-{}dp\" src=\"{}\"/></span>",
                row.icon_visible_width, row.icon_visible_height, row.icon_visible_x, row.icon_visible_y, escaped(icon));
        } else if (row.assigned()) {
            markup += "<span class=\"preview_icon_fallback\">" + escaped(name) + "</span>";
        } else {
            markup += fmt::format("<img class=\"preview_slot_placeholder\" src=\"{}{}.png\"/>", slot_prefix, view.asset);
        }
        markup += "<span class=\"inventory_drop_outline\"></span></button>";
    }
}

// Grid limits travel in item order. F9 owns its items locally and runs the
// same profile batch once when rebuilding the displayed rows.
void fill_stack_limits(InventoryViewSnapshot& rows, const server::SimInventorySnapshot* snapshot)
{
    if (rows.inventory.empty()) { return; }
    std::vector<uint16_t> local;
    if (!snapshot) {
        std::vector<ObjectHandle> items;
        items.reserve(rows.inventory.size());
        for (const auto& row : rows.inventory) {
            items.push_back(row.item);
        }
        local = server::project_stack_limits(items);
    }
    const auto& limits = snapshot ? snapshot->stack_limits : local;
    if (limits.size() != rows.inventory.size()) { return; }
    for (size_t i = 0; i < limits.size(); ++i) {
        rows.inventory[i].stack_limit = limits[i];
    }
}

uint16_t movable_stack(const InventoryRow& row)
{
    return !row.infinite && row.stack_limit > 1 && row.stack_size > 0 && row.stack_size <= row.stack_limit
        ? static_cast<uint16_t>(row.stack_size)
        : 0;
}

void append_inventory_items(const PlayPreviewState& preview, std::string& markup, bool loot = false)
{
    const auto& rows = loot ? preview.loot_rows : preview.inventory_rows;
    for (size_t index = 0; index < rows.inventory.size(); ++index) {
        const auto& row = rows.inventory[index];
        if (row.page != (loot ? preview.loot_page : preview.inventory_page)) { continue; }
        const auto name = rows.text_view(row.name);
        markup += fmt::format("<button class=\"preview_inventory_item{}\" data-item=\"{}\" title=\"{}\" style=\"left:{}dp;top:{}dp;width:{}dp;height:{}dp\">",
            loot ? " loot_item" : row.item == preview.inventory_selection ? " selected"
                                                                          : "",
            index, escaped(name),
            row.column * inventory_cell_dp, (row.row - row.height + 1) * inventory_cell_dp,
            row.width * inventory_cell_dp, row.height * inventory_cell_dp);
        const auto icon = rows.text_view(row.icon_source);
        markup += icon.empty() ? "<span class=\"preview_icon_fallback\">" + escaped(name) + "</span>"
                               : "<img class=\"preview_inventory_icon\" src=\"" + escaped(icon) + "\"/>";
        if (row.stack_size > 1) {
            markup += fmt::format("<span class=\"preview_inventory_stack\">{}</span>", row.stack_size);
        }
        markup += "</button>";
    }
}

void append_inventory_grid(const PlayPreviewState& preview, std::string& markup, bool loot = false)
{
    const auto& rows = loot ? preview.loot_rows : preview.inventory_rows;
    const auto prefix = loot ? "preview_loot" : "preview_inventory";
    markup += fmt::format("<div id=\"{}_board\" style=\"width:{}dp;height:{}dp\">", prefix,
        rows.column_count * inventory_cell_dp, rows.row_count * inventory_cell_dp);
    for (int cell = 0; cell < rows.column_count * rows.row_count; ++cell) {
        markup += fmt::format("<span class=\"preview_inventory_cell\" style=\"left:{}dp;top:{}dp\"></span>",
            (cell % rows.column_count) * inventory_cell_dp, (cell / rows.column_count) * inventory_cell_dp);
    }
    markup += fmt::format("<div id=\"{0}_items\">", prefix);
    append_inventory_items(preview, markup, loot);
    markup += fmt::format("</div><div id=\"{0}_drag_items\"></div><span class=\"inventory_drop_outline\"></span></div>", prefix);
    if (rows.page_count <= 1) { return; }
    markup += fmt::format("<div id=\"{0}_pages\"><button id=\"{0}_previous\" class=\"preview_inventory_page\" title=\"Previous page\"><span class=\"inventory_chevron left\"></span></button><div class=\"preview_inventory_page_marks\">", prefix);
    for (int i = 0; i < std::min<int>(inventory_page_buttons, rows.page_count); ++i) {
        markup += "<button class=\"preview_inventory_page preview_inventory_page_mark\"><span class=\"preview_inventory_dot\"></span></button>";
    }
    markup += fmt::format("</div><button id=\"{0}_next\" class=\"preview_inventory_page\" title=\"Next page\"><span class=\"inventory_chevron right\"></span></button></div>", prefix);
}

void sync_page_buttons(PlayPreviewState& preview, bool loot = false)
{
    auto* pages = preview.inventory_document->GetElementById(loot ? "preview_loot_pages" : "preview_inventory_pages");
    if (!pages) { return; }
    const int count = loot ? preview.loot_rows.page_count : preview.inventory_rows.page_count;
    const int active = loot ? preview.loot_page : preview.inventory_page;
    const int visible = std::min(count, inventory_page_buttons);
    const int first = std::min(active - active % inventory_page_buttons, count - visible);
    pages->GetChild(0)->SetAttribute("data-page", std::to_string((active + count - 1) % count));
    pages->GetChild(2)->SetAttribute("data-page", std::to_string((active + 1) % count));
    if (loot) {
        pages->GetChild(0)->SetClass("loot_page", true);
        pages->GetChild(2)->SetClass("loot_page", true);
    }
    auto* marks = pages->GetChild(1);
    for (int i = 0; i < visible; ++i) {
        auto* button = marks->GetChild(i);
        const int page = first + i;
        button->SetClass("active", page == active);
        button->SetClass("loot_page", loot);
        button->SetAttribute("data-page", std::to_string(page));
        button->SetAttribute("title", fmt::format("Page {}", page + 1));
    }
}

// RmlUi borrows the source element through dragend. Leave its subtree intact
// and replace only the destination icons, keeping the board and controls fixed.
void show_drag_page(PlayPreviewState& preview, bool loot = false)
{
    auto* doc = preview.inventory_document;
    std::string markup;
    append_inventory_items(preview, markup, loot);
    doc->GetElementById(loot ? "preview_loot_items" : "preview_inventory_items")->SetClass("hidden", true);
    doc->GetElementById(loot ? "preview_loot_drag_items" : "preview_inventory_drag_items")->SetInnerRML(markup);
    sync_page_buttons(preview, loot);
    if (!loot) { preview.inventory_dirty = true; }
}

void finish_inventory_drag(PlayPreviewState& preview)
{
    if (preview.inventory_dragging && preview.inventory_dragging->from_loot()) {
        // Rebuild the interactive grid on the next sync after dragend.
        preview.loot_revision = 0;
    }
    preview.inventory_dragging.reset();
    clear_inventory_drag_feedback(preview.inventory_document);
}

void select_inventory_page(PlayPreviewState& preview, Rml::Element& button)
{
    const auto index = element_index(button, "data-page");
    const bool loot = button.IsClassSet("loot_page");
    const auto& rows = loot ? preview.loot_rows : preview.inventory_rows;
    if (!index || *index >= rows.page_count) { return; }
    const auto page = static_cast<int32_t>(*index);
    const auto& drag = preview.inventory_dragging;
    const auto pending = drag ? (loot ? drag->requested_loot_page : drag->requested_page) : -1;
    const auto current = loot ? preview.loot_page : preview.inventory_page;
    if (page == (pending >= 0 ? pending : current)) { return; }
    if (loot) {
        request_loot(preview, server::LootOperation::page, ObjectHandle{}, page);
        return;
    }
    if (preview.live_inventory) {
        request_page(preview, page);
        return;
    }
    preview.inventory_page = page;
    preview.inventory_dirty = true;
    if (drag) { show_drag_page(preview); }
}

// The workbench texture cache discards any sources outside the current
// batch. Keep the other grid alive just for the duration of composition.
auto retain_other_grid(PlayPreviewState& preview, const InventoryViewSnapshot& grid)
{
    auto& icons = *preview.inventory_icons;
    const auto count = icons.retained_sources.size();
    for (const auto& binding : preview.quickbar.bindings) {
        if (!binding.icon.empty()) { icons.retained_sources.push_back(binding.icon); }
    }
    if (preview.inventory_dragging && !preview.inventory_dragging->icon_source.empty()) {
        icons.retained_sources.push_back(preview.inventory_dragging->icon_source);
    }
    const auto retain = [&](const auto& rows) {
        for (const auto& row : rows) {
            const auto source = grid.text_view(row.icon_source);
            if (!source.empty()) { icons.retained_sources.emplace_back(source); }
        }
    };
    retain(grid.inventory);
    retain(grid.equipment);
    return create_scope_exit([&icons, count] { icons.retained_sources.resize(count); });
}

bool menu_current(const PlayPreviewState& preview)
{
    if (!current_inventory(preview)) { return false; }
    if (preview.item_menu.source != server::inspect_loot) { return true; }
    if (const auto* live = preview.live_inventory) {
        return live->loot && live->loot->grid.scope == preview.loot_chest
            && live->loot->grid.context.sequence == preview.loot_revision;
    }
    const auto world = toolset_preview_item_world(preview.session);
    return world.loot_chest == preview.loot_chest && world.loot_page == preview.loot_page
        && world.revision == preview.loot_revision;
}

void show_item_popup(PlayPreviewState& preview)
{
    const auto& menu = preview.item_menu;
    auto* doc = preview.inventory_document;
    auto* popup = doc->GetElementById("preview_item_popup");
    const Rml::Vector2f size{doc->GetContext()->GetDimensions()};
    const float width = 180 * Rml::ElementUtilities::GetDensityIndependentPixelRatio(doc);
    popup->SetProperty("left", fmt::format("{}px", std::clamp(menu.x, 0.f, std::max(0.f, size.x - width))));
    const bool above = menu.y > size.y / 2;
    popup->SetProperty(above ? "top" : "bottom", "auto");
    popup->SetProperty(above ? "bottom" : "top", fmt::format("{}px", above ? size.y - menu.y : menu.y));
    popup->SetScrollTop(0);
    popup->SetClass("examining", false);
    popup->SetClass("visible", true);
}

void set_split_quantity(PlayPreviewState& preview, int quantity)
{
    auto& menu = preview.item_menu;
    menu.quantity = static_cast<uint16_t>(std::clamp(quantity, 1, int(menu.stack_size) - 1));
    auto* doc = preview.inventory_document;
    doc->GetElementById("preview_item_title")->SetInnerRML(fmt::format("Split {} of {}", menu.quantity, menu.stack_size));
    if (auto* slider = doc->GetElementById("stack_quantity")) {
        if (slider->GetAttribute<int>("value", 0) != menu.quantity) { slider->SetAttribute("value", int(menu.quantity)); }
    }
}

void choose_split_quantity(PlayPreviewState& preview)
{
    const auto count = preview.item_menu.stack_size;
    std::string controls;
    if (count > 2) {
        controls = fmt::format(R"(<div class="stack_stepper"><button id="stack_less">−</button><input id="stack_quantity" type="range" min="1" max="{}" step="1" value="{}"/><button id="stack_more">+</button></div>)",
            count - 1, count / 2);
    }
    controls += R"(<div class="stack_choices"><button id="stack_move">Place</button><button id="stack_cancel">Cancel</button></div>)";
    preview.inventory_document->GetElementById("preview_item_actions")->SetInnerRML(controls);
    set_split_quantity(preview, count / 2);
}

void hold_inventory_item(PlayInventoryDrag& drag, const InventoryViewSnapshot& rows, const InventoryRow& row, bool loot)
{
    drag.stack_size = movable_stack(row);
    drag.source_page = row.page;
    if (loot) { drag.loot_source_page = row.page; }
    if (drag.stack_size) { drag.resref = rows.text_view(row.resref); }
}

void position_drag_icon(Rml::Element& icon, const Rml::Event& event)
{
    icon.SetProperty(Rml::PropertyId::Left, Rml::Property(event.GetParameter<float>("mouse_x", 0), Rml::Unit::PX));
    icon.SetProperty(Rml::PropertyId::Top, Rml::Property(event.GetParameter<float>("mouse_y", 0), Rml::Unit::PX));
}

// Placement borrows the drag geometry and page controls, with no native
// button held. No inventory mutation happens until the destination click.
void begin_split_placement(PlayPreviewState& preview, const PlayItemMenu& menu, const Rml::Event& event)
{
    const bool loot = menu.source == server::inspect_loot;
    const auto& rows = loot ? preview.loot_rows : preview.inventory_rows;
    const auto row = std::ranges::find(rows.inventory, menu.item, &InventoryRow::item);
    if (row == rows.inventory.end() || movable_stack(*row) != menu.stack_size) { return; }
    auto& drag = preview.inventory_dragging.emplace();
    drag.item = menu.item;
    drag.quantity = menu.quantity;
    hold_inventory_item(drag, rows, *row, loot);
    drag.icon_source = rows.text_view(row->icon_source);
    preview.inventory_drag = {row->width, row->height};
    auto* icon = preview.inventory_document->GetElementById("preview_inventory_drag");
    auto markup = drag.icon_source.empty() ? escaped(rows.text_view(row->name))
                                           : "<img class=\"preview_inventory_icon\" src=\"" + escaped(drag.icon_source) + "\"/>";
    markup += fmt::format(R"(<span class="preview_inventory_stack">{}</span>)", menu.quantity);
    icon->SetInnerRML(markup);
    icon->SetProperty("width", fmt::format("{}dp", row->width * inventory_cell_dp));
    icon->SetProperty("height", fmt::format("{}dp", row->height * inventory_cell_dp));
    icon->SetProperty("margin", "-16dp 0dp 0dp -16dp");
    position_drag_icon(*icon, event);
    icon->SetClass("inventory_drag_source", true);
}

void display_item_menu(PlayPreviewState& preview, const server::ItemInspection& inspection)
{
    auto& menu = preview.item_menu;
    const auto& details = inspection.details;
    if (details.selection.object != menu.item || details.rows.empty()) {
        dismiss_play_item_menu(preview);
        LOG_F(INFO, "[inventory] Item no longer available.");
        return;
    }
    menu.request = 0;
    auto* doc = preview.inventory_document;
    doc->GetElementById("preview_item_title")->SetInnerRML(escaped(details.rows.front().value));
    std::string actions = "<button id=\"preview_item_examine\">Examine</button>";
    if (menu.source == server::inspect_loot) {
        actions += "<button id=\"preview_item_take\">Take</button>";
    } else {
        if (menu.source >= 0) {
            actions += "<button id=\"preview_item_unequip\">Unequip</button>";
            if (gameplay::visual_equipment_slots & (1u << menu.source)) {
                actions += fmt::format("<button id=\"preview_item_visibility\">{}</button>",
                    preview.hidden_slots & (1u << menu.source) ? "Show" : "Hide");
            }
        } else {
            if (inspection.actions & server::item_action_use) {
                actions += "<button id=\"preview_item_use\">Use</button>";
            }
            for (size_t i = 0; i < equipment_slots.size(); ++i) {
                if (!(inspection.actions & (1u << i))) { continue; }
                actions += fmt::format("<button data-equip=\"{}\">Equip{}</button>", i,
                    std::has_single_bit(inspection.actions & server::item_equip_mask) ? "" : fmt::format(" · {}", equipment_slots[i].name));
            }
        }
        actions += "<button id=\"preview_item_drop\">Drop</button>";
    }
    if (menu.stack_size > 1) { actions += R"(<button id="preview_item_split">Split Stack</button>)"; }
    doc->GetElementById("preview_item_actions")->SetInnerRML(actions);
    std::string fields;
    for (size_t i = 1; i < details.rows.size(); ++i) {
        const auto& row = details.rows[i];
        if (row.group != details.rows[i - 1].group) {
            fields += fmt::format("<div class=\"item_group\">{}</div>", escaped(row.group));
        }
        fields += fmt::format("<div class=\"item_field\"><span class=\"item_label\">{}</span>  {}</div>", escaped(row.label), escaped(row.value));
    }
    doc->GetElementById("preview_item_fields")->SetInnerRML(fields);
    show_item_popup(preview);
}

void open_item_menu(PlayPreviewState& preview, Rml::Element& target, Rml::Event& event)
{
    dismiss_play_item_menu(preview);
    if (preview.inventory_dragging || preview.pending_item || preview.pending_visibility || !current_inventory(preview)) { return; }
    PlayItemMenu menu;
    if (target.IsClassSet("assigned")) {
        const auto slot = element_index(target, "data-slot");
        if (!slot || *slot >= equipment_slots.size()) { return; }
        menu.source = static_cast<int32_t>(*slot);
        menu.item = preview.inventory_rows.equipment[*slot].item;
    } else if (target.IsClassSet("preview_inventory_item")) {
        const auto index = element_index(target, "data-item");
        const bool loot = target.IsClassSet("loot_item");
        const auto& rows = loot ? preview.loot_rows.inventory : preview.inventory_rows.inventory;
        if (!index || *index >= rows.size() || rows[*index].page != (loot ? preview.loot_page : preview.inventory_page)) { return; }
        menu.source = loot ? server::inspect_loot : -1;
        menu.item = rows[*index].item;
        menu.stack_size = movable_stack(rows[*index]);
    }
    if (menu.item.type != ObjectType::item) { return; }
    menu.x = event.GetParameter<float>("mouse_x", 0);
    menu.y = event.GetParameter<float>("mouse_y", 0);
    preview.item_menu = menu;
    if (!menu_current(preview)) {
        dismiss_play_item_menu(preview);
        return;
    }
    preview.inventory_document->GetElementById("preview_inventory_tooltip")->SetClass("visible", false);
    if (auto* live = preview.live_inventory) {
        if (preview.last_menu_request == INT32_MAX) { preview.last_menu_request = 0; }
        preview.item_menu.request = ++preview.last_menu_request;
        const LiveActionRequest request{.kind = server::SimCommandKind::inspect_item, .target = menu.item, .param0 = menu.source, .param1 = preview.item_menu.request};
        if (!enqueue_live_actions(*live, {&request, 1}).enqueued) {
            dismiss_play_item_menu(preview);
            LOG_F(INFO, "[inventory] Cannot examine that item.");
        }
    } else {
        server::ItemInspection inspection;
        if (server::inspect_inventory_item(preview.inventory_actor, menu.item, menu.source, inspection)) {
            display_item_menu(preview, inspection);
        } else {
            dismiss_play_item_menu(preview);
        }
    }
}

void activate_item_action(PlayPreviewState& preview, Rml::Element& control, const Rml::Event& event)
{
    const auto menu = preview.item_menu;
    if (menu.item == ObjectHandle{} || menu.request || preview.pending_item || !menu_current(preview)) {
        dismiss_play_item_menu(preview);
        return;
    }
    const auto& id = control.GetId();
    if (id == "preview_item_split" && menu.stack_size > 1) {
        choose_split_quantity(preview);
        return;
    }
    if (menu.quantity) {
        if (id == "stack_less" || id == "stack_more") {
            set_split_quantity(preview, menu.quantity + (id == "stack_more" ? 1 : -1));
            return;
        }
        dismiss_play_item_menu(preview);
        if (id == "stack_move") { begin_split_placement(preview, menu, event); }
        return;
    }
    if (id == "preview_item_examine") {
        auto* popup = preview.inventory_document->GetElementById("preview_item_popup");
        const float width = 334 * Rml::ElementUtilities::GetDensityIndependentPixelRatio(popup);
        const float left = std::clamp(menu.x - width / 2, 0.f, std::max(0.f, float(popup->GetContext()->GetDimensions().x) - width));
        popup->SetProperty("left", fmt::format("{}px", left));
        popup->SetProperty("top", "10%");
        popup->SetProperty("bottom", "auto");
        popup->SetScrollTop(0);
        popup->SetClass("examining", true);
        return;
    }
    dismiss_play_item_menu(preview);
    if (id == "preview_item_take") {
        request_loot(preview, server::LootOperation::take, menu.item);
    } else if (id == "preview_item_unequip") {
        preview.pending_item = PreviewItemRequest{menu.item, menu.source, PreviewItemAction::unequip};
    } else if (id == "preview_item_use" && menu.source == -1) {
        preview.pending_item = PreviewItemRequest{menu.item, -1, PreviewItemAction::use_item};
    } else if (id == "preview_item_drop") {
        preview.pending_item = PreviewItemRequest{menu.item, menu.source, PreviewItemAction::drop};
    } else if (id == "preview_item_visibility" && menu.source >= 0) {
        const bool hide = !(preview.hidden_slots & (1u << menu.source));
        if (auto* live = preview.live_inventory) {
            const LiveActionRequest request{.kind = server::SimCommandKind::equipment_visibility,
                .target = menu.item,
                .param0 = menu.source,
                .param1 = hide ? 1 : 0};
            if (!enqueue_live_actions(*live, {&request, 1}).enqueued) {
                LOG_F(INFO, "[inventory] Cannot change visibility for that item.");
            }
        } else {
            preview.pending_visibility = gameplay::EquipmentVisibility{preview.inventory_actor, menu.item, menu.source, hide};
        }
    } else if (const auto slot = element_index(control, "data-equip"); slot && *slot < equipment_slots.size()) {
        preview.pending_item = PreviewItemRequest{menu.item, static_cast<int32_t>(*slot), PreviewItemAction::equip};
    }
}

// Keep the source subtree alive through a page reply. Any unrelated
// change to the source chest invalidates the drag.
void sync_loot(PlayPreviewState& preview, PreviewItemWorldView world)
{
    auto* live = preview.live_inventory;
    const auto* snapshot = live && live->loot ? &*live->loot : nullptr;
    const auto chest = snapshot ? snapshot->grid.scope : world.loot_chest;
    const auto revision = snapshot ? snapshot->grid.context.sequence : world.revision;
    auto& drag = preview.inventory_dragging;
    const auto* page = snapshot && snapshot->grid.pages.size() == 1 ? &snapshot->grid.pages.front() : nullptr;
    const auto selected = page ? page->selection.page : world.loot_page;
    if (chest == preview.loot_chest) {
        if (chest == ObjectHandle{}) { return; }
        if (revision == preview.loot_revision && selected == preview.loot_page) {
            if (!live && drag && drag->requested_loot_page == selected) { drag->requested_loot_page = -1; }
            return;
        }
        if (drag && drag->requested_loot_page >= 0 && drag->requested_loot_page != selected) { return; }
        const auto& rows = preview.loot_rows;
        if (drag && drag->from_loot() && (drag->requested_loot_page < 0 || (page && (page->page_count != rows.page_count || page->row_count != rows.row_count || page->column_count != rows.column_count)))) {
            cancel_play_inventory_drag(preview);
        }
    } else if (drag) {
        cancel_play_inventory_drag(preview);
    }
    if (preview.item_menu.source == server::inspect_loot) { dismiss_play_item_menu(preview); }
    preview.loot_revision = revision;
    preview.loot_chest = chest;
    auto& rows = preview.loot_rows;
    rows = {};
    std::string grid;
    if (chest != ObjectHandle{} && preview.inventory_icons) {
        const auto retained = retain_other_grid(preview, preview.inventory_rows);
        if (snapshot) {
            std::string error;
            if (!build_selected_inventory_rows(snapshot->grid, snapshot->summaries, snapshot->icons,
                    *preview.inventory_icons, {&rows, 1}, error)) {
                rows.diagnostic = std::move(error);
            }
            preview.loot_page = rows.selected_page;
        } else {
            build_object_inventory_rows(kernel::runtime(), chest, *preview.inventory_icons, rows, true);
            preview.loot_page = world.loot_page;
        }
        if (rows.status == InventoryViewStatus::ready) {
            fill_stack_limits(rows, snapshot);
            if (drag && drag->from_loot()) {
                drag->requested_loot_page = -1;
                show_drag_page(preview, true);
                return;
            }
            append_inventory_grid(preview, grid, true);
        } else {
            if (drag) { cancel_play_inventory_drag(preview); }
            LOG_F(WARNING, "[inventory] Container unavailable. {}", rows.diagnostic);
        }
    }
    auto* doc = preview.inventory_document;
    doc->GetElementById("preview_loot")->SetClass("visible", chest != ObjectHandle{});
    doc->GetElementById("preview_loot_move")->SetInnerRML(chest.type == ObjectType::creature ? "Remains" : "Container");
    doc->GetElementById("preview_loot_grid")->SetInnerRML(grid);
    doc->GetElementById("preview_inventory_tooltip")->SetClass("visible", false);
    sync_page_buttons(preview, true);
    if (preview.inventory_dragging && preview.inventory_dragging->requested_loot_page == preview.loot_page) {
        preview.inventory_dragging->requested_loot_page = -1;
    }
}

} // namespace

bool dismiss_play_item_menu(PlayPreviewState& preview)
{
    if (preview.item_menu.item == ObjectHandle{}) { return false; }
    preview.item_menu = {};
    if (auto* doc = preview.inventory_document) {
        doc->GetElementById("preview_item_popup")->SetClass("visible", false);
    }
    return true;
}

bool play_inventory_owns_pointer(const PlayPreviewState& preview, Rml::Vector2f point)
{
    if (quickbar_owns_pointer(preview, point)) { return true; }
    if (!preview.inventory_visible || !preview.inventory_document) { return false; }
    auto* panel = preview.inventory_document->GetElementById("preview_inventory");
    if (preview.item_menu.item != ObjectHandle{}) {
        auto* popup = preview.inventory_document->GetElementById("preview_item_popup");
        if (popup->IsVisible() && (popup->IsPseudoClassSet("active") || popup->IsPointWithinElement(point))) { return true; }
    }
    // Keep the press through release, including the first motion outside the panel.
    auto* loot = preview.inventory_document->GetElementById("preview_loot");
    return (panel && (panel->IsPseudoClassSet("active") || preview.inventory_dragging || panel->IsPointWithinElement(point)))
        || (loot && loot->IsVisible() && (loot->IsPseudoClassSet("active") || loot->IsPointWithinElement(point)));
}

void release_play_inventory_on_map(PlayPreviewState& preview, Rml::Vector2f point,
    std::optional<glm::vec3> ground)
{
    if (!preview.inventory_dragging || preview.inventory_dragging->quantity || !preview.inventory_visible || !preview.inventory_document
        || preview.pending_item || !current_inventory(preview)) { return; }
    auto* panel = preview.inventory_document->GetElementById("preview_inventory");
    auto* loot = preview.inventory_document->GetElementById("preview_loot");
    if (!panel || quickbar_owns_pointer(preview, point) || panel->IsPointWithinElement(point) || preview.inventory_dragging->from_loot()
        || (loot && loot->IsVisible() && loot->IsPointWithinElement(point))) { return; }

    const auto& drag = *preview.inventory_dragging;
    if (drag.requested_page >= 0) { return; }
    if (!ground) {
        LOG_F(INFO, "[inventory] Choose walkable ground to drop an item.");
        return;
    }
    preview.pending_item = PreviewItemRequest{drag.item, drag.slot, PreviewItemAction::drop, {}, *ground};
}

bool open_play_preview_inventory(PlayPreviewState& preview)
{
    if (!preview.session.active() || !preview.inventory_document) { return false; }
    if (!preview.inventory_visible) {
        preview.inventory_visible = true;
        preview.inventory_dirty = true;
    }
    sync_play_preview_inventory(preview);
    return preview.inventory_visible;
}

void toggle_play_preview_inventory(PlayPreviewState& preview)
{
    if (!preview.inventory_visible) {
        (void)open_play_preview_inventory(preview);
        return;
    }
    preview.inventory_visible = false;
    sync_play_preview_inventory(preview);
}

void toggle_live_inventory(PlayPreviewState& preview, LivePlaySession& session)
{
    if (!preview.inventory_document || preview.session.active()) { return; }
    if (preview.live_inventory) {
        preview.inventory_visible = false;
    } else {
        if (session.phase != LiveSessionPhase::ready || session.controlled_actor.type != ObjectType::creature) { return; }
        preview.live_inventory = &session;
        preview.inventory_visible = true;
        preview.inventory_dirty = true;
        preview.inventory_actor = ObjectHandle{};
        preview.inventory_selection = ObjectHandle{};
        preview.pending_item.reset();
        request_page(preview, 0);
    }
    sync_play_preview_inventory(preview);
}

bool cancel_play_inventory_drag(PlayPreviewState& preview)
{
    auto* doc = preview.inventory_document;
    if (!doc || (!preview.inventory_dragging && !doc->GetElementById("preview_inventory_move")->IsPseudoClassSet("active"))) { return false; }
    if (preview.inventory_dragging && preview.inventory_dragging->quantity) {
        finish_inventory_drag(preview);
        return true;
    }
    // Invalidate the gesture before RmlUi dispatches the synthetic release.
    finish_inventory_drag(preview);
    doc->GetContext()->ProcessMouseLeave();
    doc->GetContext()->ProcessMouseButtonUp(0, 0);
    return true;
}

void sync_play_preview_inventory(PlayPreviewState& preview)
{
    auto* doc = preview.inventory_document;
    if (!doc) { return; }
    auto* live = preview.live_inventory;
    const auto owner = inventory_owner(preview);
    const bool available = live ? live->phase == LiveSessionPhase::ready && live->controlled_actor.type == ObjectType::creature
                                : preview.session.active() && kernel::objects().get<Creature>(owner);
    const auto world = live ? PreviewItemWorldView{} : toolset_preview_item_world(preview.session);
    if (world.loot_chest != ObjectHandle{} && preview.loot_chest != world.loot_chest) {
        preview.inventory_visible = preview.inventory_dirty = true;
    }
    auto* inventory = doc->GetElementById("preview_inventory");
    const bool closing = !inventory->IsClassSet("closed");
    inventory->SetClass("closed", !preview.inventory_visible || !available);
    if (!preview.inventory_visible || !available) {
        dismiss_play_item_menu(preview);
        if (available && !preview.inventory_visible && preview.loot_chest != ObjectHandle{} && doc->IsVisible()) {
            request_loot(preview, server::LootOperation::close);
        }
        if (live || !available || world.loot_chest == ObjectHandle{}) {
            preview.loot_chest = ObjectHandle{};
            preview.loot_rows = {};
            doc->GetElementById("preview_loot")->SetClass("visible", false);
        }
        if (live) {
            preview.live_inventory = nullptr;
            preview.pending_item.reset();
            preview.inventory_actor = ObjectHandle{};
            preview.inventory_rows = {};
            preview.inventory_selection = ObjectHandle{};
        }
        preview.inventory_visible = false;
        if (closing) { doc->GetElementById("preview_inventory_tooltip")->SetClass("visible", false); }
        cancel_play_inventory_drag(preview);
        if (!preview.quickbar.visible && preview.quickbar.displayed_spells.empty() && doc->IsVisible()) { doc->Hide(); }
        return;
    }
    sync_loot(preview, world);
    const auto revision = inventory_revision(preview);
    const bool actor_changed = preview.inventory_actor != owner;
    const bool rows_changed = actor_changed || preview.inventory_revision != revision;
    if (rows_changed || (preview.item_menu.item != ObjectHandle{} && live && live_controlled_actor_dead(*live))) {
        dismiss_play_item_menu(preview);
    } else if (live && preview.item_menu.request && live->item_inspection.request == preview.item_menu.request) {
        display_item_menu(preview, live->item_inspection);
        live->item_inspection = {};
    }
    if (live && preview.pending_item) {
        PreviewInputSample sample;
        const auto request = *preview.pending_item;
        preview.pending_item.reset();
        if (rows_changed || !set_preview_item_action(sample, request)
            || !enqueue_live_preview_inputs(*live, {&sample, 1}).enqueued) {
            LOG_F(INFO, "[inventory] Inventory changed. Try again.");
        } else {
            preview.inventory_selection = ObjectHandle{};
        }
        preview.inventory_dirty = true;
    }
    if (preview.inventory_dragging && preview.inventory_dragging->quantity
        && ((rows_changed && (actor_changed || preview.inventory_dragging->requested_page < 0)) || (live && live_controlled_actor_dead(*live)))) {
        finish_inventory_drag(preview);
    }
    // A matching page reply may update the destination. Any other revision
    // invalidates the gesture until release. Never destroy the native source.
    if (preview.inventory_dragging) {
        if (!rows_changed) { return; }
        const auto& drag = *preview.inventory_dragging;
        if (actor_changed || !live || !live->inventory || live->inventory->grid.pages.size() != 1 || drag.requested_page < 0) {
            clear_inventory_drag_feedback(doc);
            return;
        }
        // Fast pointer motion can have more than one page read in flight.
        const auto& page = live->inventory->grid.pages.front();
        if (page.selection.page != drag.requested_page) { return; }
        const auto& rows = preview.inventory_rows;
        if (page.page_count != rows.page_count || page.row_count != rows.row_count || page.column_count != rows.column_count
            || (drag.slot >= 0 && page.equipment[drag.slot] != drag.item)) {
            clear_inventory_drag_feedback(doc);
            return;
        }
    }
    if (!preview.inventory_dirty && !rows_changed) { return; }
    if (actor_changed) {
        preview.inventory_selection = ObjectHandle{};
        preview.inventory_page = 0;
    }
    preview.hidden_slots = live ? (live->inventory ? live->inventory->hidden_slots : 0)
                                : gameplay::hidden_equipment_slots(owner);
    if (rows_changed && preview.inventory_icons) {
        const auto retained = retain_other_grid(preview, preview.loot_rows);
        if (live) {
            preview.inventory_rows = {};
            if (live->inventory) {
                const auto& update = *live->inventory;
                std::string error;
                if (build_selected_inventory_rows(update.grid, update.summaries, update.icons, *preview.inventory_icons,
                        {&preview.inventory_rows, 1}, error)) {
                    for (size_t slot = 0; slot < update.equipment_sizes.size(); ++slot) {
                        auto& equipped = preview.inventory_rows.equipment[slot];
                        equipped.width = update.equipment_sizes[slot].width;
                        equipped.height = update.equipment_sizes[slot].height;
                    }
                    preview.inventory_page = preview.inventory_rows.selected_page;
                } else {
                    preview.inventory_rows.diagnostic = std::move(error);
                }
            }
        } else {
            build_object_inventory_rows(kernel::runtime(), owner, *preview.inventory_icons, preview.inventory_rows, true);
        }
        if (preview.inventory_rows.status == InventoryViewStatus::ready) {
            fill_stack_limits(preview.inventory_rows, live ? &*live->inventory : nullptr);
        } else if (!live || live->inventory) {
            LOG_F(WARNING, "[inventory] Inventory display unavailable. {}", preview.inventory_rows.diagnostic);
        }
    }
    if (preview.inventory_dragging) {
        if (preview.inventory_rows.status == InventoryViewStatus::ready) {
            preview.inventory_revision = revision;
            preview.inventory_dragging->requested_page = -1;
            show_drag_page(preview);
        }
        return;
    }
    preview.inventory_dirty = false;
    preview.inventory_revision = revision;
    preview.inventory_actor = owner;
    doc->GetElementById("preview_inventory_tooltip")->SetClass("visible", false);
    const auto& rows = preview.inventory_rows;
    if (preview.inventory_page < 0 || preview.inventory_page >= rows.page_count) { preview.inventory_page = 0; }
    std::string equipment, grid;
    if (rows.status == InventoryViewStatus::ready) {
        if (std::ranges::find(rows.inventory, preview.inventory_selection, &InventoryRow::item) == rows.inventory.end()) {
            preview.inventory_selection = ObjectHandle{};
        }
        append_equipment_slots(preview, equipment);
        append_inventory_grid(preview, grid);
    }
    doc->GetElementById("preview_equipment_slots")->SetInnerRML(equipment);
    doc->GetElementById("preview_inventory_grid")->SetInnerRML(grid);
    sync_page_buttons(preview);
    if (!doc->IsVisible()) { doc->Show(); }
}

void PlayPreviewInventoryListener::ProcessEvent(Rml::Event& event)
{
    if (!preview_.quickbar.visible && (!preview_.inventory_visible || (!preview_.live_inventory && !preview_.session.active()))) { return; }
    const auto& type = event.GetType();
    bool placing = preview_.inventory_dragging && preview_.inventory_dragging->quantity;
    if (placing && type == "mouseup" && event.GetParameter<int>("button", -1) == 1) {
        finish_inventory_drag(preview_);
        event.StopPropagation();
        return;
    }
    if (placing && type == "mousemove") {
        position_drag_icon(*preview_.inventory_document->GetElementById("preview_inventory_drag"), event);
    }
    auto* target = event.GetTargetElement();
    if (!target || target->GetOwnerDocument() != preview_.inventory_document) { return; }
    // The SDK handle owns window movement, including its default drag action.
    if (target->GetId() == "preview_inventory_move" || target->GetId() == "preview_loot_move") { return; }
    if (placing) {
        if (type != "mousemove" && type != "click" && type != "mouseout") { return; }
        if (type == "click" && (target->GetId() == "preview_inventory_close" || target->GetId() == "preview_loot_close")) {
            finish_inventory_drag(preview_);
            placing = false;
        }
    }
    if ((type != "dragdrop" || current_inventory(preview_)) && handle_quickbar_event(preview_, event)) {
        event.StopPropagation();
        return;
    }
    if (type == "mouseup" && event.GetParameter<int>("button", -1) == 1) {
        event.StopPropagation();
        open_item_menu(preview_, *target, event);
        return;
    }
    if (preview_.item_menu.item != ObjectHandle{}) {
        for (auto* element = target; element; element = element->GetParentNode()) {
            if (element->GetId() != "preview_item_popup") { continue; }
            if (type == "change" && preview_.item_menu.quantity && target->GetId() == "stack_quantity") {
                set_split_quantity(preview_, event.GetParameter<int>("value", 1));
            }
            if (type == "click" && target->GetTagName() == "button") {
                event.StopPropagation();
                activate_item_action(preview_, *target, event);
            }
            return;
        }
        if (type == "mousedown") { dismiss_play_item_menu(preview_); }
    }
    if (!placing && (type == "mouseover" || type == "mousemove" || type == "mouseout")) {
        auto* tooltip = preview_.inventory_document->GetElementById("preview_inventory_tooltip");
        auto* control = target;
        while (control && !control->IsClassSet("preview_inventory_item") && !control->IsClassSet("preview_equipment_slot")
            && !control->IsClassSet("quickslot")) {
            control = control->GetParentNode();
        }
        const auto name = control ? control->GetAttribute<Rml::String>("title", "") : Rml::String{};
        const bool visible = type != "mouseout" && preview_.item_menu.item == ObjectHandle{} && !preview_.inventory_dragging && !name.empty();
        tooltip->SetClass("visible", visible);
        if (visible) {
            auto encoded = escaped(name);
            if (control->IsClassSet("concealed")) { encoded += "<br/>Hidden"; }
            if (control->IsClassSet("assigned") || control->IsClassSet("preview_inventory_item")) {
                encoded += "<br/>Right-click for actions";
            }
            if (tooltip->GetInnerRML() != encoded) { tooltip->SetInnerRML(encoded); }
            const Rml::Vector2f dimensions{tooltip->GetContext()->GetDimensions()};
            const float x = event.GetParameter<float>("mouse_x", 0);
            const float y = event.GetParameter<float>("mouse_y", 0);
            // Anchor on the roomier side before layout; no stale tooltip size
            // is needed on the first hover or after a name changes.
            const bool right = x > dimensions.x / 2;
            const bool above = y > dimensions.y / 2;
            tooltip->SetProperty(right ? "left" : "right", "auto");
            tooltip->SetProperty(right ? "right" : "left", fmt::format("{}px", (right ? dimensions.x - x : x) + 12));
            tooltip->SetProperty(above ? "top" : "bottom", "auto");
            tooltip->SetProperty(above ? "bottom" : "top", fmt::format("{}px", (above ? dimensions.y - y : y) + 16));
        }
        return;
    }
    if (type == "drag") {
        if (preview_.inventory_dragging) {
            position_drag_icon(*preview_.inventory_document->GetElementById("preview_inventory_drag"), event);
        }
        return;
    }
    if (type == "dragend") {
        finish_inventory_drag(preview_);
        return;
    }
    if (placing || type == "dragstart" || type == "dragover" || type == "dragmove" || type == "dragout" || type == "dragdrop") {
        event.StopPropagation();
        if (type == "dragout" || type == "mouseout") {
            if (auto* destination = drop_target(target)) {
                destination->SetClass("inventory_drop_target", false);
                destination->SetClass("inventory_drop_invalid", false);
            }
            return;
        }
        if (preview_.pending_item || !current_inventory(preview_)) { return; }
        if (type == "dragstart") {
            preview_.inventory_document->GetElementById("preview_inventory_tooltip")->SetClass("visible", false);
            if (!target->IsClassSet("preview_inventory_item")
                && !(target->IsClassSet("preview_equipment_slot") && target->IsClassSet("assigned"))) { return; }
            const bool carried = target->IsClassSet("preview_inventory_item");
            const auto index = element_index(*target, carried ? "data-item" : "data-slot");
            if (!index) { return; }
            // The displayed rows own their footprints. A live item handle
            // belongs to the server and cannot address the client's objects.
            const bool from_loot = target->IsClassSet("loot_item");
            const auto& rows = from_loot ? preview_.loot_rows : preview_.inventory_rows;
            auto* icon = preview_.inventory_document->GetElementById("preview_inventory_drag");
            const auto begin = [&](const auto& entries) {
                if (*index >= entries.size()) { return false; }
                const auto& row = entries[*index];
                if (!begin_inventory_drag(preview_.inventory_drag, row.width, row.height, *target, event, carried)) { return false; }
                preview_.inventory_dragging = PlayInventoryDrag{row.item, carried ? -1 : static_cast<int32_t>(*index)};
                if (carried) { hold_inventory_item(*preview_.inventory_dragging, rows, rows.inventory[*index], from_loot); }
                preview_.inventory_dragging->icon_source = rows.text_view(row.icon_source);

                // dragstart carries the original press. RmlUi's automatic clone
                // measures from the first motion, which can be a whole page away.
                const float width = row.width * inventory_cell_dp;
                const float height = row.height * inventory_cell_dp;
                icon->SetProperty(Rml::PropertyId::Width, Rml::Property(width, Rml::Unit::DP));
                icon->SetProperty(Rml::PropertyId::Height, Rml::Property(height, Rml::Unit::DP));
                if (carried) {
                    icon->SetInnerRML(target->GetInnerRML());
                    icon->SetProperty(Rml::PropertyId::MarginLeft, Rml::Property(target->GetAbsoluteLeft() - event.GetParameter<float>("mouse_x", 0), Rml::Unit::PX));
                    icon->SetProperty(Rml::PropertyId::MarginTop, Rml::Property(target->GetAbsoluteTop() - event.GetParameter<float>("mouse_y", 0), Rml::Unit::PX));
                } else {
                    const auto image = rows.text_view(row.icon_source);
                    icon->SetInnerRML(image.empty() ? escaped(rows.text_view(row.name)) : "<img src=\"" + escaped(image) + "\"/>");
                    icon->SetProperty(Rml::PropertyId::MarginLeft, Rml::Property(-width / 2, Rml::Unit::DP));
                    icon->SetProperty(Rml::PropertyId::MarginTop, Rml::Property(-height / 2, Rml::Unit::DP));
                }
                return true;
            };
            if (!(carried ? begin(rows.inventory) : begin(rows.equipment))) { return; }
            icon->SetClass("inventory_drag_source", true);
            target->SetClass("inventory_drag_source", true);
            return;
        }
        auto* source = static_cast<Rml::Element*>(event.GetParameter<void*>("drag_element", nullptr));
        auto* destination = drop_target(target);
        if (!preview_.inventory_dragging || !destination || (!placing && (!source || source->GetOwnerDocument() != preview_.inventory_document))) { return; }
        if (destination->IsClassSet("preview_inventory_page")) {
            if (type == "click" || (type == "dragover" && destination->IsClassSet("preview_inventory_page_mark"))) {
                select_inventory_page(preview_, *destination);
            }
            return;
        }
        const auto& drag = *preview_.inventory_dragging;
        if (drag.requested_page >= 0 || drag.requested_loot_page >= 0) { return; }
        const auto request = inventory_drop_request(preview_, *destination, event);
        const bool into_loot = destination->GetId() == "preview_loot_board";
        ObjectHandle onto{};
        const bool allowed = request && inventory_drop_allowed(preview_, *request, into_loot, onto);
        if (request && (into_loot || destination->GetId() == "preview_inventory_board")) {
            show_inventory_drag_cells(*destination, preview_.inventory_drag, request->inventory_cell, allowed);
        } else {
            destination->SetClass("inventory_drop_target", allowed && type != "dragdrop");
            destination->SetClass("inventory_drop_invalid", !allowed && type != "dragdrop");
        }
        if ((type == "dragdrop" || type == "click") && request) {
            if (allowed && (into_loot || drag.from_loot() || drag.quantity || onto != ObjectHandle{})) {
                using Op = server::LootOperation;
                const auto cell = request->inventory_cell;
                const auto op = into_loot ? (drag.from_loot() ? Op::move : Op::store)
                                          : (drag.from_loot() ? Op::take : Op::pack);
                auto packed = server::pack_sim_inventory_cell(cell.page, cell.row, cell.col);
                if (drag.quantity || onto != ObjectHandle{}) {
                    packed = server::pack_loot_drag_cell(drag.source_page, packed);
                    if (packed == -1) { return; }
                    auto cmd = grid_command(preview_, op, drag.item, packed);
                    cmd.kind = server::SimCommandKind::stack_item;
                    cmd.stack = {onto, drag.stack_size, drag.quantity};
                    send_grid_command(preview_, cmd);
                    if (drag.quantity) { finish_inventory_drag(preview_); }
                    return;
                }
                if (drag.from_loot() && drag.loot_source_page != preview_.loot_page) {
                    packed = server::pack_loot_drag_cell(drag.loot_source_page, packed);
                }
                if (packed != -1) { request_loot(preview_, op, request->item, packed); }
            } else if (allowed) {
                preview_.pending_item = *request;
            } else {
                LOG_F(INFO, "[inventory] Cannot move this item there. Check equipment requirements and pack space.");
            }
        }
        return;
    }
    if (preview_.inventory_dragging || type != "click") { return; }
    for (auto* element = target; element; element = element->GetParentNode()) {
        if (element->GetId() == "preview_loot_close" || element->GetId() == "preview_loot_take_all") {
            event.StopPropagation();
            request_loot(preview_, element->GetId() == "preview_loot_close" ? server::LootOperation::close : server::LootOperation::take_all);
            return;
        }
        if (element->GetId() == "preview_inventory_close") {
            preview_.inventory_visible = false;
            sync_play_preview_inventory(preview_);
            event.StopPropagation();
            return;
        }
        if (!current_inventory(preview_)) { return; }
        if (element->IsClassSet("preview_inventory_page")) {
            event.StopPropagation();
            select_inventory_page(preview_, *element);
            return;
        }
        if (element->IsClassSet("preview_inventory_item")) {
            event.StopPropagation();
            const auto index = element_index(*element, "data-item");
            if (element->IsClassSet("loot_item")) {
                if (index && *index < preview_.loot_rows.inventory.size()) {
                    request_loot(preview_, server::LootOperation::take, preview_.loot_rows.inventory[*index].item);
                }
                return;
            }
            if (!index || *index >= preview_.inventory_rows.inventory.size()) { return; }
            const auto item = preview_.inventory_rows.inventory[*index].item;
            preview_.inventory_selection = preview_.inventory_selection == item ? ObjectHandle{} : item;
            preview_.inventory_dirty = true;
            return;
        }
        if (element->IsClassSet("preview_equipment_slot")) {
            event.StopPropagation();
            const auto slot = element_index(*element, "data-slot");
            if (!slot || *slot >= equipment_slots.size() || preview_.pending_item) { return; }
            const auto& rows = preview_.inventory_rows;
            const auto carried = std::ranges::find(rows.inventory, preview_.inventory_selection, &InventoryRow::item);
            if (carried != rows.inventory.end()) {
                preview_.pending_item = {carried->item, static_cast<int32_t>(*slot), PreviewItemAction::equip};
            } else if (rows.equipment[*slot].assigned()) {
                preview_.pending_item = PreviewItemRequest{rows.equipment[*slot].item, static_cast<int32_t>(*slot), PreviewItemAction::unequip};
            }
            return;
        }
    }
}

} // namespace nw::toolset
