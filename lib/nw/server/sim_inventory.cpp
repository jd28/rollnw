#include "sim_inventory.hpp"

#include "../kernel/Kernel.hpp"
#include "../log.hpp"
#include "../objects/Creature.hpp"
#include "../objects/Equips.hpp"
#include "../objects/Inventory.hpp"
#include "../objects/InventoryPlacements.hpp"
#include "../objects/Item.hpp"
#include "../objects/ObjectDisplay.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/Placeable.hpp"
#include "../serialization/component_propset_json.hpp"
#include "../smalls/Array.hpp"
#include "../smalls/propset_snapshot.hpp"
#include "../smalls/runtime.hpp"
#include "../util/scope_exit.hpp"
#include "sim_runtime.hpp"
#include "view_protocol_internal.hpp"
#include "workspace_views.hpp"

#include <algorithm>
#include <bit>
#include <nlohmann/json.hpp>
#include <optional>
#include <tuple>

namespace nw::server {
namespace {

constexpr size_t ability_name_limit = 64;

bool valid_ability(const QuickAbility& row)
{
    return row.domain >= 0 && row.domain <= 3 && row.ability >= 0
        && row.source >= -1 && row.source <= UINT16_MAX
        && row.uses >= 0 && row.uses <= UINT16_MAX
        && row.ground_radius >= 0.f && row.ground_radius <= 100.f
        && !row.name.empty() && row.name.size() <= ability_name_limit && row.name.find('\0') == std::string::npos;
}

bool drops_on_death(ObjectHandle item)
{
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("item_drops_on_death");
    if (profile.empty() || item.type != ObjectType::item || !kernel::objects().valid(item)) { return false; }
    auto arg = smalls::Value::make_object(item);
    arg.type_id = rt.object_subtype_for_tag(item.type);
    const auto result = rt.execute_script(profile, "item_drops_on_death", {arg});
    return result.ok() && result.value.type_id == rt.bool_type() && result.value.data.bval;
}

bool has_drops(const Inventory& inventory)
{
    return std::ranges::any_of(inventory.items, [](const InventoryItem& row) {
        return !row.infinite && row.item.is<ObjectHandle>() && drops_on_death(row.item.as<ObjectHandle>());
    });
}

bool visible_member(const SimRuntime& runtime, uint32_t index)
{
    const auto& binding = runtime.world.session_controls[index];
    const auto& session = runtime.sessions[index];
    const auto& cmd = session.inspection;
    auto& objects = kernel::objects();
    const auto* actor = objects.get<Creature>(binding.actor);
    const auto* area = find_sim_area(runtime.world, binding.area);
    if (!actor || cmd.actor != binding.actor || !area || binding.actor_index >= area->poses.size()
        || (area->poses[binding.actor_index].flags & pose_flag_dead)) { return false; }
    if (cmd.param0 >= 0) {
        const auto* item = get_equipped_item(actor, static_cast<EquipIndex>(cmd.param0));
        return item && item->handle() == cmd.target;
    }
    const auto* inventory = &actor->inventory();
    int page = session.inventory_page;
    if (cmd.param0 == inspect_loot) {
        const auto& loot = session.loot;
        if (loot.actor != binding.actor || !can_loot(loot.chest, area->area_handle, area->poses[binding.actor_index].position, area)) { return false; }
        if (loot.chest.type == ObjectType::creature) {
            inventory = &objects.get<Creature>(loot.chest)->inventory();
        } else {
            inventory = &objects.get<Placeable>(loot.chest)->inventory();
        }
        page = loot.page;
    }
    return std::ranges::any_of(inventory->items, [&](const InventoryItem& row) {
        return row.item.is<ObjectHandle>() && row.item.as<ObjectHandle>() == cmd.target
            && inventory->xy_to_slot(row.pos_x, row.pos_y).page == page
            && (cmd.param0 != inspect_loot || session.loot.chest.type != ObjectType::creature
                || (!row.infinite && drops_on_death(cmd.target)));
    });
}

std::string capture_item_inspection(const SimRuntime& runtime, uint32_t index)
{
    const auto& binding = runtime.world.session_controls[index];
    const auto& cmd = runtime.sessions[index].inspection;
    const auto* area = find_sim_area(runtime.world, binding.area);
    require_with_context(area && binding.actor == cmd.actor, "Stale inventory viewer");
    ItemInspection result;
    if (!visible_member(runtime, index) || !inspect_inventory_item(cmd.actor, cmd.target, cmd.param0, result)) {
        result = {};
        result.details.selection = {cmd.target, "item_examine", 1, LanguageID::english};
    }
    view_wire::Writer w;
    w.budget.limit = sim_inventory_bytes_limit - 4;
    w.bytes = "RNIV";
    w.u8(result.actions & item_action_use ? 7 : 6);
    w.u64(binding.actor.to_ull());
    w.u64(area->area_handle.to_ull());
    w.u64(runtime.world.incarnation);
    w.u32(uint32_t(cmd.param1));
    w.u32(result.actions);
    view_wire::inspection(w, result.details);
    return std::move(w.bytes);
}

void post_loot_event(gameplay::GameEventQueue& events, const SimLootState& loot, gameplay::GameEventKind kind)
{
    if (loot.chest.type != ObjectType::placeable) { return; }
    const gameplay::GameEvent ev{.target = loot.chest, .actor = loot.actor, .kind = kind};
    gameplay::enqueue_game_events(events, {&ev, 1});
}

// Compare the actual instances, including properties, identification and locals.
// Grid placement and a previous ground location are not part of the item.
bool stack_record(ObjectHandle handle, const std::string& schema, nlohmann::json& record)
{
    auto& objects = kernel::objects();
    const auto* item = objects.get<Item>(handle);
    if (!item || objects.components().find_inventory(*item)
        || !object_to_component_propset_json(item, record, &kernel::runtime())) { return false; }
    return record.contains("components") && record.contains(schema)
        && record[schema].contains("stack_size") && record[schema]["stack_size"].is_number_integer();
}

// One ordered command within apply_loot_commands. Only splits allocate an item.
// Stage grid changes before applying the count batch. No scripts run between
// the final membership check and publication on the simulation thread.
bool transfer_stack(const SimCommand& cmd, Inventory& source, Inventory& dest,
    ObjectHandle from, ObjectHandle to, ObjectHandle item, InventorySlot cell, int source_page)
{
    const auto& stack = cmd.stack;
    const auto onto = stack.destination;
    const bool split = onto == ObjectHandle{};
    const bool remains = from.type == ObjectType::creature && from != cmd.actor;
    if (item.type != ObjectType::item || onto == item || !stack.expected || stack.quantity > stack.expected
        || (split && (!stack.quantity || stack.quantity == stack.expected))
        || (!split && onto.type != ObjectType::item)) { return false; }

    const auto member = [](const Inventory& grid, ObjectHandle h, int page, const InventorySlot* exact) {
        for (const auto& row : grid.items) {
            if (row.infinite || !row.item.is<ObjectHandle>() || row.item.as<ObjectHandle>() != h) { continue; }
            const auto slot = grid.xy_to_slot(row.pos_x, row.pos_y);
            return slot.page == page && (!exact || (slot.row == exact->row && slot.col == exact->col));
        }
        return false;
    };
    if (!member(source, item, source_page, nullptr) || (remains && !drops_on_death(item))
        || (!split && !member(dest, onto, cell.page, &cell))) { return false; }

    auto& rt = kernel::runtime();
    auto& objects = kernel::objects();
    const auto profile = rt.profile_module_for_hook("item_stack_propset");
    if (profile.empty() || !objects.valid(item)) { return false; }
    const auto result = rt.execute_script(profile, "item_stack_propset", {});
    if (!result.ok() || result.value.type_id != rt.string_type() || result.value.storage != smalls::ValueStorage::heap) { return false; }
    const std::string schema{rt.get_string_view(result.value.data.hptr)};
    const auto type = rt.type_id(schema, false);
    const auto* def = rt.get_struct_def(type);
    if (!def) { return false; }
    const smalls::PropsetFieldRequest field{type, def->field_index("stack_size")};
    smalls::PropsetFieldBindings bindings;
    std::string error;
    if (!rt.describe_propset_fields({&field, 1}, bindings, error)) { return false; }
    const std::array items{item, onto};
    const size_t count = split ? 1 : 2;
    const auto limits = project_stack_limits(std::span{items}.first(count));
    if (limits.empty() || (!split && limits[0] != limits[1])) { return false; }
    const int capacity = limits[0];
    if (stack.expected > capacity) { return false; }

    const std::array rows{smalls::PropsetFieldSelection{item}, smalls::PropsetFieldSelection{onto}};
    smalls::PropsetSnapshot before;
    if (!rt.capture_propset_fields(bindings, std::span{rows}.first(count), before, error)
        || before.integers.size() != count || before.integers[0] != stack.expected) { return false; }
    const int held = split ? 0 : before.integers[1];
    if (!split && (held < 1 || held >= capacity)) { return false; }
    const int amount = stack.quantity ? stack.quantity : std::min<int>(capacity - held, stack.expected);
    if (amount > capacity - held) { return false; }
    const bool consumed = amount == stack.expected;
    auto after = before;
    if (!consumed) { after.integers[0] -= amount; }
    if (!split) { after.integers[1] += amount; }

    nlohmann::json record;
    if (!stack_record(item, schema, record)) { return false; }
    ObjectHandle created{};
    const auto cleanup = create_scope_exit([&] {
        if (created != ObjectHandle{}) { objects.destroy(created); }
    });
    if (split) {
        record.at(schema).at("stack_size") = amount;
        auto* clone = objects.load_instance<Item>(record);
        if (!clone) { return false; }
        created = clone->handle();
    } else {
        nlohmann::json other;
        if (!stack_record(onto, schema, other)) { return false; }
        record.at("components").erase("location");
        other.at("components").erase("location");
        record.at(schema).erase("stack_size");
        other.at(schema).erase("stack_size");
        if (record != other) { return false; }
    }

    PreparedContainerMemberships prepared;
    if (split || consumed) {
        const auto [x, y] = dest.slot_to_xy(cell);
        const ContainerMembershipChange change = split
            ? ContainerMembershipChange{.owner = to, .item = created, .x = x, .y = y, .attach = true}
            : ContainerMembershipChange{.owner = from, .item = item};
        std::vector<ContainerMembershipChange> resolved;
        if (!prepare_container_memberships({&change, 1}, kernel::services().generation(), prepared, resolved, error)
            || !prepared.can_publish()) { return false; }
    }
    if (!rt.apply_propset_fields(bindings, before, after, error)) { return false; }
    if (split || consumed) { prepared.publish_unchecked(); }
    created = ObjectHandle{};
    // Publication versions the grid whose membership changed. Count-only
    // edits must also wake other viewers, even when the cells stayed put.
    if (!consumed && (!split || from != to)) { ++source.version; }
    if (!split && from != to) { ++dest.version; }
    if (consumed) { objects.destroy(item); }
    return true;
}

bool move_loot(const SimLootState& loot, const SimCommand& cmd, Inventory& pack, Inventory& chest)
{
    const auto op = static_cast<LootOperation>(cmd.flags);
    const bool store = op == LootOperation::store;
    const bool move = op == LootOperation::move;
    const bool all = op == LootOperation::take_all;
    const bool stack = cmd.kind == SimCommandKind::stack_item;
    const bool from_pack = store || op == LootOperation::pack;
    auto& source = from_pack ? pack : chest;
    auto& dest = store || move ? chest : pack;
    const auto from = from_pack ? cmd.actor : cmd.target;
    const auto to = store || move ? cmd.target : cmd.actor;
    const auto item = ObjectHandle::from_ull(uint32_t(cmd.param0) | (uint64_t(uint32_t(cmd.param1)) << 32));
    if (!all && item.type != ObjectType::item) { return false; }
    if ((move || stack) && cmd.param2 == -1) { return false; }
    InventorySlot cell{};
    int source_page = loot.page;
    if (!all && cmd.param2 != -1) {
        const auto packed = cmd.param2 & 0xffffff;
        const auto origin = uint32_t(cmd.param2) >> 24;
        if (stack && !origin) { return false; }
        if (origin) {
            if ((store && !stack) || int(origin) > source.pages()) { return false; }
            source_page = int(origin) - 1;
        }
        unpack_sim_inventory_cell(packed, cell.page, cell.row, cell.col);
        if (cell.page < 0 || cell.page >= dest.pages() || cell.row >= dest.rows() || cell.col >= dest.columns()
            || pack_sim_inventory_cell(cell.page, cell.row, cell.col) != packed
            || ((store || move) && cell.page != loot.page)) { return false; }
    }

    if (stack) { return transfer_stack(cmd, source, dest, from, to, item, cell, source_page); }

    // Only Take All needs scratch occupancy to skip items that do not fit.
    // Single transfers use the placement validator's own first-fit search.
    std::optional<Inventory> space;
    if (all) {
        space.emplace(dest.pages(), dest.rows(), dest.columns());
        space->inventory_bitset = dest.inventory_bitset;
    }
    const auto generation = kernel::services().generation();
    std::string error;
    std::vector<ContainerMembershipChange> remove, add, resolved;
    for (const auto& row : source.items) {
        if (!row.item.is<ObjectHandle>() || row.infinite) { continue; }
        const auto h = row.item.as<ObjectHandle>();
        if (!all && (h != item || (!store && source.xy_to_slot(row.pos_x, row.pos_y).page != source_page))) { continue; }
        if (loot.chest.type == ObjectType::creature && !drops_on_death(h)) { continue; }
        if (move) {
            // Same owner. Clear the old footprint and check the new one in
            // a single placement, even if the two rectangles overlap.
            const auto [x, y] = chest.slot_to_xy(cell);
            const InventoryPlacementAssignment placement{{loot.chest, h}, {row.pos_x, row.pos_y}, {x, y}};
            PreparedInventoryPlacements prepared;
            return prepare_inventory_placements({&placement, 1}, generation, prepared, error)
                && publish_inventory_placements(std::move(prepared));
        }
        if (dest.items.size() + add.size() >= dest.items.capacity()) { break; }
        if (space) {
            const auto* layout = kernel::objects().components().find_item_layout(h);
            if (!layout || layout->inventory_width <= 0 || layout->inventory_height <= 0
                || layout->inventory_width > space->columns() || layout->inventory_height > space->rows()) { continue; }
            const auto w = layout->inventory_width, height = layout->inventory_height;
            cell = space->find_slot(w, height);
            if (cell.page < 0 || !space->insert_item(cell.page, cell.row, cell.col, w, height)) { continue; }
        }
        uint16_t x = UINT16_MAX, y = UINT16_MAX;
        if (cell.page >= 0) { std::tie(x, y) = dest.slot_to_xy(cell); }
        remove.push_back({.owner = from, .item = h});
        add.push_back({.owner = to, .item = h, .x = x, .y = y, .attach = true});
        if (!all) { break; }
    }
    if (add.empty()) { return false; }
    for (size_t first = 0; first < add.size(); first += inventory_placement_rows_limit) {
        const auto count = std::min(inventory_placement_rows_limit, add.size() - first);
        PreparedContainerMemberships detach, attach;
        if (!prepare_container_memberships(std::span{remove}.subspan(first, count), generation, detach, resolved, error)
            || !prepare_container_memberships(std::span{add}.subspan(first, count), generation, attach, resolved, error)
            || !detach.can_publish() || !attach.can_publish()) { return first != 0; }
        detach.publish_unchecked();
        attach.publish_unchecked();
    }
    return true;
}

// Reuse the bounded RNWV page, icon and selected-visual codecs, including
// their handle, footprint, UTF-8, range and asset checks. The three strings
// per item are the game audience's inventory_item projection in icon order.
std::string capture_inventory_update(SimRuntime& runtime, uint32_t index, bool container = false)
{
    auto& objects = kernel::objects();
    auto& session = runtime.sessions[index];
    const auto& binding = runtime.world.session_controls[index];
    const auto actor = container ? session.loot.chest : binding.actor;
    const ViewContext context{runtime.world.incarnation, uint64_t(index) + 1, session.inventory_sequence};
    view_wire::Writer w;
    w.budget.limit = sim_inventory_bytes_limit - 4;
    w.bytes = "RNIV";
    if (container) {
        const auto* area = find_sim_area(runtime.world, binding.area);
        require_with_context(area, "Missing container area");
        w.u8(actor.type == ObjectType::creature ? 5 : 4);
        w.u64(binding.actor.to_ull());
        w.u64(area->area_handle.to_ull());
        w.boolean(actor != ObjectHandle{});
        if (actor == ObjectHandle{}) {
            w.u64(context.world);
            w.u64(context.sequence);
            return std::move(w.bytes);
        }
    }
    const WorkspaceInventorySelection selection{actor, container ? session.loot.page : session.inventory_page};
    InventoryPageSnapshot grid{context, actor};
    std::string error;
    if (!capture_workspace_inventory_pages(objects, context.world, {&selection, 1}, grid.pages, error)) {
        throw std::runtime_error(error);
    }
    auto& page = grid.pages.front();
    if (container && actor.type == ObjectType::creature) {
        page.equipment.fill(ObjectHandle{});
        std::erase_if(page.items, [](const auto& cell) { return cell.infinite || !drops_on_death(cell.item); });
    }
    std::vector<ObjectHandle> items;
    for (const auto item : page.equipment) {
        if (item != ObjectHandle{}) { items.push_back(item); }
    }
    for (const auto& cell : page.items) {
        items.push_back(cell.item);
    }
    const bool equipped = items.size() > page.items.size();
    const auto hidden = container ? 0 : gameplay::hidden_equipment_slots(actor);
    const bool shortcuts = !container && session.quickbar_request > 0;
    const auto abilities = container ? std::vector<QuickAbility>{} : project_quick_abilities(actor);
    const bool radii = std::ranges::any_of(abilities, [](const auto& row) { return row.ground_radius > 0.f; });
    if (!container) {
        const uint8_t version = shortcuts ? 8 : hidden ? 3
            : equipped                                 ? 2
                                                       : 1;
        w.u8(version | (abilities.empty() ? 0 : inventory_abilities_flag) | (radii ? inventory_ground_radii_flag : 0));
    }
    const auto limits = project_stack_limits(std::span{items}.last(page.items.size()));
    if (!limits.empty()) { w.bytes[4] = char(uint8_t(w.bytes[4]) | inventory_stack_limits_flag); }
    view_wire::write(w, grid);
    for (auto limit : limits) {
        w.integer(limit, 2);
    }
    if (!abilities.empty()) {
        w.u8(static_cast<uint8_t>(abilities.size()));
        for (const auto& row : abilities) {
            w.u8(static_cast<uint8_t>(row.domain));
            w.u32(row.ability);
            w.u32(row.source + 1);
            w.integer(row.uses, 2);
            w.boolean(row.hostile);
            w.string(row.name, ability_name_limit);
            if (radii) { w.f32(row.ground_radius); }
        }
    }
    if (hidden || shortcuts) { w.u32(hidden); }
    if (shortcuts) {
        QuickItems rows;
        project_quick_items(actor, session.quick_items, rows);
        w.u32(session.quickbar_request);
        w.u8(static_cast<uint8_t>(std::ranges::count_if(rows, [](const auto& row) { return row.actions != 0; })));
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            session.quick_items[i] = row.item;
            if (!row.actions) { continue; }
            w.u8(static_cast<uint8_t>(i));
            w.u64(row.item.to_ull());
            w.u32((uint32_t(row.stack) << 16) | row.actions);
        }
    }
    for (auto item : page.equipment) {
        if (item == ObjectHandle{}) { continue; }
        const auto* layout = objects.components().find_item_layout(item);
        require_with_context(layout && layout->owner == item
                && layout->inventory_width > 0 && layout->inventory_width <= Inventory::max_columns
                && layout->inventory_height > 0 && layout->inventory_height <= Inventory::max_rows,
            "Invalid equipped item footprint");
        w.u8(static_cast<uint8_t>(layout->inventory_width));
        w.u8(static_cast<uint8_t>(layout->inventory_height));
    }
    w.boolean(!items.empty());
    if (!items.empty()) {
        ItemIconViewSnapshot icons{context, actor};
        const auto* visual = objects.components().find_visual(actor);
        const uint8_t variant = visual && visual->body_variant == 1 ? 1 : 0;
        if (!capture_workspace_item_icons(objects, context.world, items, variant, icons.icons, error)) {
            throw std::runtime_error(error);
        }
        view_wire::write(w, icons);
        for (size_t first = 0; first < items.size(); first += object_inspection_batch_limit) {
            const auto count = std::min(object_inspection_batch_limit, items.size() - first);
            std::vector<NamedInspectionSelection> selected;
            for (auto item : std::span{items}.subspan(first, count)) {
                selected.push_back({item, "inventory_item", 1, LanguageID::english});
            }
            std::vector<NamedInspection> summaries(count);
            String diagnostic;
            if (!kernel::runtime().profile_information(selected, summaries, diagnostic)) {
                throw std::runtime_error(diagnostic.c_str());
            }
            for (size_t i = 0; i < count; ++i) {
                require_with_context(summaries[i].selection == selected[i] && summaries[i].rows.size() == 3,
                    "Incomplete inventory display");
                for (const auto& row : summaries[i].rows) {
                    w.string(row.value, object_inspection_text_limit);
                }
            }
        }
    }
    ObjectVisualSnapshot appearance{context, actor};
    if (!container && session.equipment_visual_dirty
        && !capture_workspace_object_visuals(objects, context.world, {&actor, 1}, false, appearance.view, error)) {
        LOG_F(WARNING, "[inventory] Cannot update worn equipment: {}", error);
        appearance.view = {};
    }
    w.boolean(!appearance.view.objects.empty());
    if (!appearance.view.objects.empty()) { view_wire::write(w, appearance); }
    require_with_context(w.bytes.size() <= sim_inventory_bytes_limit, "Inventory transmission too large");
    return std::move(w.bytes);
}
} // namespace

std::vector<uint16_t> project_stack_limits(std::span<const ObjectHandle> items)
{
    if (items.empty()) { return {}; }
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("item_stack_limits");
    if (profile.empty()) { return {}; }
    const auto type = rt.object_subtype_for_tag(ObjectType::item);
    const auto array_type = rt.type_id("array!(Item)", false);
    if (array_type == smalls::invalid_type_id) { return {}; }
    const auto ptr = rt.create_array_typed(type, items.size());
    auto* args = rt.get_array_typed(ptr);
    if (!args) { return {}; }
    for (auto item : items) {
        if (item.type != ObjectType::item || !kernel::objects().valid(item)) { return {}; }
        auto value = smalls::Value::make_object(item);
        value.type_id = type;
        args->append_value(value, rt);
    }
    const auto result = rt.execute_script(profile, "item_stack_limits", {smalls::Value::make_heap(ptr, array_type)});
    if (!result.ok() || result.value.storage != smalls::ValueStorage::heap
        || result.value.type_id != rt.type_id("array!(int)", false)) { return {}; }
    const auto* rows = rt.get_array_typed(result.value.data.hptr);
    if (!rows || rows->size() != items.size()) { return {}; }
    std::vector<uint16_t> limits;
    for (size_t i = 0; i < items.size(); ++i) {
        smalls::Value limit;
        if (!rows->get_value(i, limit, rt) || limit.type_id != rt.int_type()) { return {}; }
        if (limit.data.ival <= 1 || limit.data.ival > UINT16_MAX) { continue; }
        if (limits.empty()) { limits.resize(items.size(), 1); }
        limits[i] = static_cast<uint16_t>(limit.data.ival);
    }
    return limits;
}

std::vector<QuickAbility> project_quick_abilities(ObjectHandle actor)
{
    if (actor.type != ObjectType::creature || !kernel::objects().valid(actor)) { return {}; }
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("quickbar_abilities");
    if (profile.empty()) { return {}; }
    auto who = smalls::Value::make_object(actor);
    who.type_id = rt.object_subtype_for_tag(actor.type);
    const auto result = rt.execute_script(profile, "quickbar_abilities", {who});
    if (!result.ok() || result.value.storage != smalls::ValueStorage::heap
        || result.value.type_id != rt.type_id("array!(core.combat.QuickAbility)", false)) { return {}; }
    const auto* rows = rt.get_array_typed(result.value.data.hptr);
    if (!rows || !rows->size() || rows->size() > quickbar_capacity) { return {}; }
    std::vector<QuickAbility> out;
    out.reserve(rows->size());
    for (size_t i = 0; i < rows->size(); ++i) {
        smalls::Value value;
        if (!rows->get_value(i, value, rt) || value.storage != smalls::ValueStorage::heap) { return {}; }
        const auto field = [&](StringView name) { return rt.read_struct_field(value.data.hptr, value.type_id, name); };
        QuickAbility row{field("domain").data.ival, field("ability").data.ival,
            field("source").data.ival, field("uses").data.ival, field("hostile").data.bval,
            std::string{rt.get_string_view(field("name").data.hptr)}, field("ground_radius").data.fval};
        if (valid_ability(row)) { out.push_back(std::move(row)); }
    }
    return out;
}

void project_quick_items(ObjectHandle actor, const std::array<ObjectHandle, quickbar_capacity>& items, QuickItems& out)
{
    out = {};
    auto& objects = kernel::objects();
    auto* owner = objects.get<Creature>(actor);
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("quickbar_item");
    if (!owner || profile.empty()) { return; }
    auto who = smalls::Value::make_object(actor);
    who.type_id = rt.object_subtype_for_tag(actor.type);
    for (size_t index = 0; index < items.size(); ++index) {
        const auto item = items[index];
        if (item.type != ObjectType::item || !objects.valid(item)) { continue; }
        int32_t worn = -1;
        for (int slot = 0; slot < 14; ++slot) {
            const auto* gear = get_equipped_item(owner, static_cast<EquipIndex>(slot));
            if (gear && gear->handle() == item) {
                worn = slot;
                break;
            }
        }
        if (worn < 0 && !owner->inventory().has_item(objects.get<Item>(item))) { continue; }
        auto what = smalls::Value::make_object(item);
        what.type_id = rt.object_subtype_for_tag(item.type);
        const auto result = rt.execute_script(profile, "quickbar_item", {who, what, smalls::Value::make_int(worn)});
        if (!result.ok() || result.value.type_id != rt.int_type()) { continue; }
        const auto packed = static_cast<uint32_t>(result.value.data.ival);
        const auto actions = packed & 0xffffu;
        if (!std::has_single_bit(actions) || !(packed >> 16) || (actions == item_action_stow) != (worn >= 0)) { continue; }
        out[index] = {item, actions, static_cast<int32_t>(packed >> 16), worn};
    }
}

bool inspect_inventory_item(ObjectHandle actor, ObjectHandle item, int32_t source, ItemInspection& out)
{
    // One open context menu, one selected item. Use the same bounded profile
    // projection for the server's admitted member and the detached F9 copy.
    auto& rt = kernel::runtime();
    const NamedInspectionSelection selection{item, "item_examine", 1, LanguageID::english};
    String error;
    out = {};
    if (!rt.profile_information({&selection, 1}, {&out.details, 1}, error)
        || out.details.selection != selection || out.details.rows.empty()) {
        LOG_F(WARNING, "[inventory] Cannot examine item: {}", error);
        return false;
    }
    if (source == -1) {
        const auto profile = rt.profile_module_for_hook("item_actions");
        if (profile.empty()) { return true; }
        auto who = smalls::Value::make_object(actor);
        auto what = smalls::Value::make_object(item);
        who.type_id = rt.object_subtype_for_tag(actor.type);
        what.type_id = rt.object_subtype_for_tag(item.type);
        const auto result = rt.execute_script(profile, "item_actions", {who, what});
        if (result.ok() && result.value.type_id == rt.int_type() && result.value.data.ival >= 0) {
            out.actions = uint32_t(result.value.data.ival) & (item_equip_mask | item_action_use);
        }
    }
    return true;
}

void update_area_remains(AreaSimState& area, std::span<const ObjectHandle> deaths, uint64_t tick, uint32_t ticks_per_second)
{
    if (deaths.empty() && area.remains.empty()) { return; }
    auto& objects = kernel::objects();
    if (!deaths.empty()) {
        auto& rt = kernel::runtime();
        const auto policy = [&](ObjectHandle actor, StringView hook, int32_t fallback) {
            const auto profile = rt.profile_module_for_hook(hook);
            if (profile.empty()) { return fallback; }
            auto arg = smalls::Value::make_object(actor);
            arg.type_id = rt.object_subtype_for_tag(actor.type);
            const auto result = rt.execute_script(profile, hook, {arg});
            return result.ok() && result.value.type_id == rt.int_type() ? result.value.data.ival : fallback;
        };
        for (const auto actor : deaths) {
            if (actor.type != ObjectType::creature || !objects.valid(actor)) { continue; }
            const auto ms = policy(actor, "corpse_decay_ms", -1);
            if (ms < 0) { continue; }
            const auto model = policy(actor, "corpse_treasure_model", -1);
            const auto delay = (uint64_t(ms) * ticks_per_second + 999) / 1000;
            area.remains.push_back({.actor = actor,
                .delay_ticks = static_cast<uint32_t>(delay),
                .treasure_model = model >= -1 && model <= 255 ? model : 0});
        }
    }

    // Inventory changes arm the timer for a lootable body. A separate
    // treasure model appears when the timer from death expires.
    std::erase_if(area.remains, [&](SimRemains& row) {
        const auto it = area.actor_index_by_handle.find(row.actor.to_ull());
        if (it == area.actor_index_by_handle.end() || it->second >= area.poses.size()) { return true; }
        auto& pose = area.poses[it->second];
        const auto* creature = objects.get<Creature>(row.actor);
        if (!creature || !(pose.flags & pose_flag_dead)) { return true; }
        const auto& inventory = creature->inventory();
        if (row.inventory_version == inventory.version && tick < row.deadline) { return false; }
        row.inventory_version = inventory.version;
        const bool loot = has_drops(inventory);
        const bool keep_body = row.treasure_model < 0 && loot;
        const bool bag = row.treasure_model >= 0 && (pose.flags & pose_flag_decayed);
        if (keep_body) {
            row.deadline = UINT64_MAX;
        } else if (!bag && row.deadline == UINT64_MAX) {
            row.deadline = tick + row.delay_ticks;
        }
        const bool decayed = bag || (!keep_body && tick >= row.deadline);
        uint16_t flags = keep_body ? pose_flag_lootable : 0;
        if (decayed) {
            flags = pose_flag_decayed;
            if (loot) { flags |= static_cast<uint16_t>(pose_flag_lootable | (row.treasure_model << 8)); }
        }
        if ((pose.flags & pose_remains_mask) != flags) {
            pose.flags = static_cast<uint16_t>((pose.flags & ~pose_remains_mask) | flags);
            mark_sim_actor_pose_dirty(area, it->second);
        }
        if (decayed) { row.deadline = UINT64_MAX; }
        return decayed && !loot;
    });
}

bool can_loot(ObjectHandle chest, ObjectHandle area, glm::vec3 position, const AreaSimState* simulation)
{
    auto& objects = kernel::objects();
    const auto* spatial = objects.components().find_spatial(chest);
    // Match the horizontal approach threshold on uneven ground. A surface
    // on another floor still cannot be reached through the ceiling.
    if (!spatial || spatial->area != area.id
        || !(glm::distance(glm::vec2(position), glm::vec2(spatial->position)) <= sim_default_placeable_interact_reach)
        || !(std::abs(position.z - spatial->position.z) <= sim_default_placeable_interact_reach)) { return false; }
    if (chest.type == ObjectType::creature) {
        if (!simulation || simulation->area_handle != area) { return false; }
        const auto it = simulation->actor_index_by_handle.find(chest.to_ull());
        const auto* vitals = objects.components().find_vitals(chest);
        return it != simulation->actor_index_by_handle.end() && it->second < simulation->poses.size()
            && lootable_remains(simulation->poses[it->second].flags) && vitals && vitals->hp_current <= 0
            && objects.get<Creature>(chest);
    }
    auto* plc = objects.get<Placeable>(chest);
    uint8_t flags = 0;
    return plc && kernel::runtime().profile_object_interaction_flags({&chest, 1}, {&flags, 1})
        && (flags & object_interact_inventory) && !(flags & (object_interact_locked | object_interact_trapped)) && plc->inventory().pages() > 0;
}

void close_loot(SimLootState& loot, gameplay::GameEventQueue& events)
{
    if (loot.chest == ObjectHandle{}) { return; }
    post_loot_event(events, loot, gameplay::GameEventKind::placeable_closed);
    loot = {.dirty = true};
}

bool apply_loot_commands(SimLootState& loot, ObjectHandle actor, ObjectHandle area, glm::vec3 position,
    std::span<const SimCommand> commands, gameplay::GameEventQueue& events, const AreaSimState* simulation)
{
    auto* creature = kernel::objects().get<Creature>(actor);
    if (!creature || commands.empty()) { return false; }
    for (const auto& cmd : commands) {
        const auto op = static_cast<LootOperation>(cmd.flags);
        const bool stack = cmd.kind == SimCommandKind::stack_item;
        if (cmd.actor != actor) { return false; }
        if (stack && op == LootOperation::pack) {
            auto& pack = creature->inventory();
            if (cmd.target != actor || !move_loot(loot, cmd, pack, pack)) { return false; }
            continue;
        }
        const bool remains = cmd.target.type == ObjectType::creature;
        if (cmd.target == actor || (!remains && cmd.target.type != ObjectType::placeable)) { return false; }
        if (stack && op != LootOperation::take && op != LootOperation::store && op != LootOperation::move) { return false; }
        if ((!remains && cmd.kind == SimCommandKind::interact_placeable)
            || (remains && cmd.kind == SimCommandKind::loot && cmd.flags == uint8_t(LootOperation::open_remains))) {
            if (!can_loot(cmd.target, area, position, simulation)) { return false; }
            if (loot.actor != actor || loot.chest != cmd.target) {
                close_loot(loot, events);
                loot = {.actor = actor, .chest = cmd.target};
                post_loot_event(events, loot, gameplay::GameEventKind::placeable_open);
            }
            loot.dirty = true;
            continue;
        }
        if ((!stack && cmd.kind != SimCommandKind::loot) || loot.chest != cmd.target || loot.actor != actor) { return false; }
        if (op == LootOperation::close) {
            close_loot(loot, events);
            continue;
        }
        if (!can_loot(cmd.target, area, position, simulation)) {
            close_loot(loot, events);
            return false;
        }
        if (remains && (op == LootOperation::store || op == LootOperation::move)) { return false; }
        auto& inventory = remains ? kernel::objects().get<Creature>(cmd.target)->inventory()
                                  : kernel::objects().get<Placeable>(cmd.target)->inventory();
        if (op == LootOperation::page) {
            if (cmd.param2 < 0 || cmd.param2 >= inventory.pages() || cmd.param2 >= 255) { return false; }
            loot.page = static_cast<uint8_t>(cmd.param2);
            loot.dirty = true;
            continue;
        }
        if (op != LootOperation::take && op != LootOperation::store && op != LootOperation::take_all && op != LootOperation::move) { return false; }
        // Only the owner can tell an empty container from an empty page.
        // Another viewer may already have taken the last item.
        if (op == LootOperation::take_all && inventory.items.empty()) { continue; }
        if (!move_loot(loot, cmd, creature->inventory(), inventory)) { return false; }
        post_loot_event(events, loot, gameplay::GameEventKind::placeable_inventory_disturbed);
        loot.dirty = true;
    }
    return true;
}

void collect_sim_inventory_updates(SimRuntime& runtime, std::span<const uint32_t> sessions,
    std::vector<uint32_t>& recipients, std::vector<std::string>& wires)
{
    recipients.clear();
    wires.clear();
    if (!runtime.initialized) { return; }
    for (auto index : sessions) {
        if (index >= runtime.sessions.size() || index >= runtime.world.session_controls.size()) { continue; }
        auto& session = runtime.sessions[index];
        if (session.resync_required || !runtime.world.session_controls[index].bound()) { continue; }
        if (session.inspection_dirty) {
            session.inspection_dirty = false;
            try {
                wires.push_back(capture_item_inspection(runtime, index));
                recipients.push_back(index);
            } catch (const std::exception& ex) {
                LOG_F(WARNING, "[inventory] Cannot publish item details: {}", ex.what());
            }
        }
        auto& loot = session.loot;
        if (loot.dirty || loot.chest != ObjectHandle{}) {
            const auto revision = container_collection_version(loot.chest, ContainerCollectionKind::inventory);
            if (loot.dirty || revision != loot.version) {
                try {
                    ++session.inventory_sequence;
                    wires.push_back(capture_inventory_update(runtime, index, true));
                    recipients.push_back(index);
                    loot.version = revision;
                    loot.dirty = false;
                } catch (const std::exception& ex) {
                    LOG_F(WARNING, "[inventory] Cannot publish container: {}", ex.what());
                    close_loot(loot, runtime.game_events);
                }
            }
        }
        if (!session.inventory_dirty) { continue; }
        if (session.equipment_visual_dirty) {
            const auto& owner = runtime.world.session_controls[index];
            const auto key = owner.actor.to_ull();
            for (const auto viewer : sessions) {
                if (viewer == index || viewer >= runtime.sessions.size() || viewer >= runtime.world.session_controls.size()) { continue; }
                auto& observer = runtime.sessions[viewer];
                if (runtime.world.session_controls[viewer].area == owner.area && observer.visible_actors.contains(key)) {
                    observer.pending_equipment_visuals.insert(key);
                }
            }
        }
        try {
            ++session.inventory_sequence;
            wires.push_back(capture_inventory_update(runtime, index));
            recipients.push_back(index);
        } catch (const std::exception& ex) {
            LOG_F(WARNING, "[inventory] Cannot publish session {}: {}", index, ex.what());
            if (session.pending_reliable_events.size() < sim_peer_reliable_event_queue_limit) {
                session.pending_reliable_events.push_back({
                    .source = runtime.world.session_controls[index].actor,
                    .value0 = static_cast<int32_t>(SimCommandKind::inventory_page),
                    .kind = SimEventKind::command_rejected,
                    .status = static_cast<uint8_t>(Status::unavailable),
                });
            }
        }
        session.inventory_dirty = session.equipment_visual_dirty = false;
    }
}

void collect_sim_equipment_visuals(SimRuntime& runtime, std::span<const uint32_t> sessions,
    absl::flat_hash_map<uint64_t, SimEquipmentVisual>& visuals)
{
    visuals.clear();
    if (!runtime.initialized) { return; }

    // Project and encode once per actor even when many peers can see it.
    for (const auto index : sessions) {
        if (index >= runtime.sessions.size() || index >= runtime.world.session_controls.size()) { continue; }
        auto& session = runtime.sessions[index];
        if (session.resync_required || session.pending_equipment_visuals.empty()) { continue; }
        const auto& binding = runtime.world.session_controls[index];
        const auto* area = find_sim_area(runtime.world, binding.area);
        for (const auto key : session.pending_equipment_visuals) {
            if (!area || !binding.bound() || key == binding.actor.to_ull()
                || !session.visible_actors.contains(key) || !area->actor_index_by_handle.contains(key)) { continue; }
            auto [it, fresh] = visuals.try_emplace(key);
            auto& visual = it->second;
            if (fresh) {
                const auto actor = ObjectHandle::from_ull(key);
                ObjectVisualSnapshot snapshot{{runtime.world.incarnation, key, runtime.world.clock.current_tick}, area->area_handle};
                std::string error;
                if (!capture_workspace_object_visuals(kernel::objects(), snapshot.context.world, {&actor, 1}, false, snapshot.view, error)
                    || !encode_object_visuals({&snapshot, 1}, {&visual.wire, 1}, error)
                    || visual.wire.size() > max_message_bytes) {
                    LOG_F(WARNING, "[equipment] Cannot publish actor {}: {}", key, error);
                    visual.wire.clear();
                }
            }
            if (!visual.wire.empty()) { visual.recipients.push_back(index); }
        }
        session.pending_equipment_visuals.clear();
    }
}

bool decode_sim_inventory_updates(std::span<const std::string_view> wires,
    std::span<SimInventorySnapshot> snapshots, std::string& error)
{
    error.clear();
    try {
        require_with_context(wires.size() == snapshots.size() && wires.size() <= view_batch_limit,
            "Invalid inventory update batch");
        std::vector<SimInventorySnapshot> next(wires.size());
        for (size_t i = 0; i < wires.size(); ++i) {
            require_with_context(wires[i].starts_with("RNIV") && wires[i].size() <= sim_inventory_bytes_limit,
                "Invalid inventory packet");
            view_wire::Reader r{wires[i], 4};
            const auto header = r.u8();
            const bool limits = header & inventory_stack_limits_flag;
            const bool abilities = header & inventory_abilities_flag;
            const bool radii = header & inventory_ground_radii_flag;
            require_with_context(!radii || abilities, "Ground radii require ability rows");
            const auto version = inventory_update_version(header);
            require_with_context(!abilities || version < 4 || version == 8, "Unexpected container abilities");
            require_with_context(version >= 1 && version <= 8 && !(limits && (version == 6 || version == 7)), "Unsupported inventory version");
            auto& out = next[i];
            if (version >= 4 && version <= 7) {
                out.viewer = ObjectHandle::from_ull(r.u64());
                out.area = ObjectHandle::from_ull(r.u64());
                require_with_context(out.viewer.type == ObjectType::creature && out.area.type == ObjectType::area
                        && view_wire::valid_handle(out.viewer) && view_wire::valid_handle(out.area),
                    "Invalid container binding");
                if (version >= 6) {
                    out.grid.context.world = r.u64();
                    const auto request = r.u32();
                    auto& inspection = out.inspection;
                    inspection.actions = r.u32();
                    view_wire::inspection(r, inspection.details);
                    const auto& selection = inspection.details.selection;
                    require_with_context(out.grid.context.world && request && request <= INT32_MAX
                            && inspection.actions <= (version == 6 ? item_equip_mask : item_equip_mask | item_action_use) && selection.object.type == ObjectType::item
                            && view_wire::valid_handle(selection.object) && selection.view == "item_examine"
                            && selection.client == 1 && selection.language == LanguageID::english
                            && validate_named_inspections({&inspection.details, 1}, error) && r.remaining() == 0,
                        "Invalid inventory inspection");
                    inspection.request = int32_t(request);
                    continue;
                }
                if (!r.boolean()) {
                    out.grid.context.world = r.u64();
                    out.grid.context.sequence = r.u64();
                    require_with_context(!limits && out.grid.context.world && out.grid.context.sequence && r.remaining() == 0, "Invalid container close");
                    continue;
                }
            }
            view_wire::read(r, out.grid);
            const auto& grid = out.grid;
            require_with_context(grid.pages.size() == 1 && grid.scope.type == (version == 4 ? ObjectType::placeable : ObjectType::creature)
                    && (version != 5 || grid.scope != out.viewer)
                    && grid.pages[0].selection.owner == grid.scope,
                "Unexpected inventory owner");
            if (limits) {
                out.stack_limits.resize(grid.pages.front().items.size());
                for (auto& limit : out.stack_limits) {
                    limit = static_cast<uint16_t>(r.integer(2));
                    require_with_context(limit > 0, "Invalid stack limit");
                }
                require_with_context(std::ranges::any_of(out.stack_limits, [](auto n) { return n > 1; }), "Empty stack limits");
            }
            if (abilities) {
                const auto count = r.u8();
                require_with_context(count > 0 && count <= quickbar_capacity, "Invalid ability count");
                out.quick_abilities.resize(count);
                for (auto& row : out.quick_abilities) {
                    row.domain = r.u8();
                    const auto ability = r.u32();
                    const auto source = r.u32();
                    require_with_context(ability <= INT32_MAX && source <= UINT16_MAX + 1u, "Invalid ability key");
                    row.ability = static_cast<int32_t>(ability);
                    row.source = static_cast<int32_t>(source) - 1;
                    row.uses = static_cast<int32_t>(r.integer(2));
                    row.hostile = r.boolean();
                    r.string(row.name, ability_name_limit);
                    if (radii) { row.ground_radius = r.f32(); }
                    require_with_context(valid_ability(row), "Invalid ability row");
                }
            }
            if (version == 3 || version == 8) {
                out.hidden_slots = r.u32();
                require_with_context(!(out.hidden_slots & ~gameplay::visual_equipment_slots), "Unsupported hidden equipment slots");
            }
            if (version == 8) {
                const auto request = r.u32();
                const auto count = r.u8();
                require_with_context(request > 0 && request <= INT32_MAX && count <= quickbar_capacity, "Invalid quickbar header");
                out.quickbar_request = static_cast<int32_t>(request);
                for (unsigned row = 0; row < count; ++row) {
                    const auto index = r.u8();
                    const auto item = ObjectHandle::from_ull(r.u64());
                    const auto packed = r.u32();
                    const auto actions = packed & 0xffffu;
                    require_with_context(index < quickbar_capacity && !out.quick_items[index].actions
                            && item.type == ObjectType::item && view_wire::valid_handle(item)
                            && std::has_single_bit(actions) && (packed >> 16) > 0,
                        "Invalid quickbar item");
                    const auto& equipment = grid.pages.front().equipment;
                    const auto slot = std::ranges::find(equipment, item);
                    require_with_context((actions == item_action_stow) == (slot != equipment.end()), "Inconsistent quickbar equipment");
                    out.quick_items[index] = {item, actions, static_cast<int32_t>(packed >> 16),
                        slot == equipment.end() ? -1 : static_cast<int32_t>(slot - equipment.begin())};
                }
            }
            const auto& page = grid.pages[0];
            std::vector<ObjectHandle> members;
            for (size_t slot = 0; slot < page.equipment.size(); ++slot) {
                if (page.equipment[slot] == ObjectHandle{}) { continue; }
                require_with_context(version < 4 || version == 8, "Unexpected container equipment");
                members.push_back(page.equipment[slot]);
                if (version >= 2) {
                    auto& size = out.equipment_sizes[slot];
                    size = {r.u8(), r.u8()};
                    require_with_context(size.width > 0 && size.width <= Inventory::max_columns
                            && size.height > 0 && size.height <= Inventory::max_rows,
                        "Invalid equipped item footprint");
                }
            }
            for (auto cell : page.items) {
                members.push_back(cell.item);
            }
            require_with_context(r.boolean() == !members.empty(), "Inventory display count mismatch");
            if (!members.empty()) {
                view_wire::read(r, out.icons);
                const auto& icons = out.icons;
                require_with_context(icons.context == grid.context && icons.scope == grid.scope
                        && icons.icons.items.size() == members.size(),
                    "Inconsistent inventory icons");
                for (size_t j = 0; j < members.size(); ++j) {
                    require_with_context(icons.icons.items[j].item == members[j], "Unexpected inventory member");
                    auto& summary = out.summaries.emplace_back();
                    summary.selection = {members[j], "inventory_item", 1, LanguageID::english};
                    summary.rows = {{"Inventory", "Name", {}}, {"Inventory", "Resref", {}}, {"Inventory", "Stack", {}}};
                    for (auto& row : summary.rows) {
                        r.string(row.value, object_inspection_text_limit);
                    }
                }
            }
            if (r.boolean()) {
                require_with_context(version < 4 || version == 8, "Unexpected container appearance");
                view_wire::read(r, out.appearance);
                const auto& visual = out.appearance;
                require_with_context(visual.context == grid.context && visual.scope == grid.scope
                        && visual.view.objects.size() == 1 && visual.view.objects[0].object == grid.scope,
                    "Unexpected equipped appearance");
            }
            require_with_context(r.remaining() == 0, "Trailing inventory data");
        }
        std::move(next.begin(), next.end(), snapshots.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace nw::server
