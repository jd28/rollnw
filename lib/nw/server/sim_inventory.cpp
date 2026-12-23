#include "sim_inventory.hpp"

#include "../kernel/Kernel.hpp"
#include "../log.hpp"
#include "../objects/Inventory.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/runtime.hpp"
#include "sim_runtime.hpp"
#include "view_protocol_internal.hpp"
#include "workspace_views.hpp"

namespace nw::server {
namespace {

// Reuse the bounded RNWV page, icon and selected-visual codecs, including
// their handle, footprint, UTF-8, range and asset checks. The three strings
// per item are the game audience's inventory_item projection in icon order.
std::string capture_inventory_update(SimRuntime& runtime, uint32_t index)
{
    auto& objects = kernel::objects();
    const auto& session = runtime.sessions[index];
    const auto actor = runtime.world.session_controls[index].actor;
    const ViewContext context{runtime.world.incarnation, uint64_t(index) + 1, session.inventory_sequence};
    const WorkspaceInventorySelection selection{actor, session.inventory_page};
    InventoryPageSnapshot grid{context, actor};
    std::string error;
    if (!capture_workspace_inventory_pages(objects, context.world, {&selection, 1}, grid.pages, error)) {
        throw std::runtime_error(error);
    }
    const auto& page = grid.pages.front();
    std::vector<ObjectHandle> items;
    for (const auto item : page.equipment) {
        if (item != ObjectHandle{}) { items.push_back(item); }
    }
    for (const auto& cell : page.items) {
        items.push_back(cell.item);
    }
    view_wire::Writer w;
    w.budget.limit = sim_inventory_bytes_limit - 4;
    w.bytes = "RNIV";
    const bool equipped = items.size() > page.items.size();
    const auto hidden = gameplay::hidden_equipment_slots(actor);
    w.u8(hidden ? 3 : equipped ? 2
                               : 1);
    view_wire::write(w, grid);
    if (hidden) { w.u32(hidden); }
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
    if (session.equipment_visual_dirty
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

void collect_sim_inventory_updates(SimRuntime& runtime, std::span<const uint32_t> sessions,
    std::vector<uint32_t>& recipients, std::vector<std::string>& wires)
{
    recipients.clear();
    wires.clear();
    if (!runtime.initialized) { return; }
    for (auto index : sessions) {
        if (index >= runtime.sessions.size() || index >= runtime.world.session_controls.size()) { continue; }
        auto& session = runtime.sessions[index];
        if (!session.inventory_dirty || session.resync_required || !runtime.world.session_controls[index].bound()) { continue; }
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
            const auto version = r.u8();
            require_with_context(version >= 1 && version <= 3, "Unsupported inventory version");
            auto& out = next[i];
            view_wire::read(r, out.grid);
            const auto& grid = out.grid;
            require_with_context(grid.pages.size() == 1 && grid.scope.type == ObjectType::creature
                    && grid.pages[0].selection.owner == grid.scope,
                "Unexpected inventory owner");
            if (version == 3) {
                out.hidden_slots = r.u32();
                require_with_context(!(out.hidden_slots & ~gameplay::visual_equipment_slots), "Unsupported hidden equipment slots");
            }
            const auto& page = grid.pages[0];
            std::vector<ObjectHandle> members;
            for (size_t slot = 0; slot < page.equipment.size(); ++slot) {
                if (page.equipment[slot] == ObjectHandle{}) { continue; }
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
