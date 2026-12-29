#include "events.hpp"

#include "../kernel/Kernel.hpp"
#include "../log.hpp"
#include "../objects/Area.hpp"
#include "../objects/Module.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/Bytecode.hpp"
#include "../smalls/runtime.hpp"

#include <algorithm>
#include <cstring>

namespace nw::gameplay {

namespace {

bool script_slot_for_event(GameEventKind kind, nw::smalls::ObjectScriptSlot& out_slot) noexcept
{
    using Slot = nw::smalls::ObjectScriptSlot;
    switch (kind) {
    case GameEventKind::creature_spawn:
        out_slot = Slot::creature_on_spawn;
        return true;
    case GameEventKind::creature_death:
        out_slot = Slot::creature_on_death;
        return true;
    case GameEventKind::creature_attacked:
        out_slot = Slot::creature_on_attacked;
        return true;
    case GameEventKind::creature_damaged:
        out_slot = Slot::creature_on_damaged;
        return true;
    case GameEventKind::creature_conversation:
        out_slot = Slot::creature_on_conversation;
        return true;
    case GameEventKind::creature_heartbeat:
        out_slot = Slot::creature_on_heartbeat;
        return true;
    case GameEventKind::creature_user_defined:
        out_slot = Slot::creature_on_user_defined;
        return true;
    case GameEventKind::door_open:
        out_slot = Slot::door_on_open;
        return true;
    case GameEventKind::door_closed:
        out_slot = Slot::door_on_closed;
        return true;
    case GameEventKind::door_damaged:
        out_slot = Slot::door_on_damaged;
        return true;
    case GameEventKind::door_death:
        out_slot = Slot::door_on_death;
        return true;
    case GameEventKind::door_click:
        out_slot = Slot::door_on_click;
        return true;
    case GameEventKind::door_heartbeat:
        out_slot = Slot::door_on_heartbeat;
        return true;
    case GameEventKind::door_user_defined:
        out_slot = Slot::door_on_user_defined;
        return true;
    case GameEventKind::placeable_used:
        out_slot = Slot::placeable_on_used;
        return true;
    case GameEventKind::placeable_open:
        out_slot = Slot::placeable_on_open;
        return true;
    case GameEventKind::placeable_inventory_disturbed:
        out_slot = Slot::placeable_on_inventory_disturbed;
        return true;
    case GameEventKind::placeable_closed:
        out_slot = Slot::placeable_on_closed;
        return true;
    case GameEventKind::placeable_damaged:
        out_slot = Slot::placeable_on_damaged;
        return true;
    case GameEventKind::placeable_death:
        out_slot = Slot::placeable_on_death;
        return true;
    case GameEventKind::placeable_heartbeat:
        out_slot = Slot::placeable_on_heartbeat;
        return true;
    case GameEventKind::placeable_user_defined:
        out_slot = Slot::placeable_on_user_defined;
        return true;
    case GameEventKind::trigger_enter:
        out_slot = Slot::trigger_on_enter;
        return true;
    case GameEventKind::trigger_exit:
        out_slot = Slot::trigger_on_exit;
        return true;
    case GameEventKind::trigger_heartbeat:
        out_slot = Slot::trigger_on_heartbeat;
        return true;
    case GameEventKind::trigger_user_defined:
        out_slot = Slot::trigger_on_user_defined;
        return true;
    default:
        return false;
    }
}

Resref resolve_module_script(const nw::Module& mod, GameEventKind kind) noexcept
{
    switch (kind) {
    case GameEventKind::module_load:
        return mod.scripts.on_load;
    case GameEventKind::module_heartbeat:
        return mod.scripts.on_heartbeat;
    case GameEventKind::module_client_enter:
        return mod.scripts.on_client_enter;
    case GameEventKind::module_client_leave:
        return mod.scripts.on_client_leave;
    case GameEventKind::module_player_death:
        return mod.scripts.on_player_death;
    case GameEventKind::module_player_equip:
        return mod.scripts.on_player_equip;
    case GameEventKind::module_player_unequip:
        return mod.scripts.on_player_uneqiup;
    case GameEventKind::module_item_acquire:
        return mod.scripts.on_item_acquire;
    case GameEventKind::module_item_unacquire:
        return mod.scripts.on_item_unaquire;
    case GameEventKind::module_user_defined:
        return mod.scripts.on_user_defined;
    default:
        return Resref{};
    }
}

Resref resolve_area_script(const nw::Area& area, GameEventKind kind) noexcept
{
    switch (kind) {
    case GameEventKind::area_enter:
        return area.scripts.on_enter;
    case GameEventKind::area_exit:
        return area.scripts.on_exit;
    case GameEventKind::area_heartbeat:
        return area.scripts.on_heartbeat;
    case GameEventKind::area_user_defined:
        return area.scripts.on_user_defined;
    default:
        return Resref{};
    }
}

} // namespace

size_t enqueue_game_events(GameEventQueue& queue, std::span<const GameEvent> events)
{
    const size_t cap = queue.capacity > 0 ? queue.capacity : default_game_event_queue_capacity;
    size_t accepted = 0;
    for (const auto& ev : events) {
        if (ev.kind == GameEventKind::none) {
            continue;
        }
        if (queue.pending.size() >= cap) {
            ++queue.dropped_count;
            continue;
        }
        queue.pending.push_back(ev);
        ++accepted;
    }
    return accepted;
}

size_t drain_game_events(GameEventQueue& queue, std::vector<GameEvent>& out)
{
    const size_t count = queue.pending.size();
    if (count == 0) {
        return 0;
    }
    out.insert(out.end(), queue.pending.begin(), queue.pending.end());
    queue.pending.clear();
    return count;
}

bool resolve_game_event_scripts(nw::smalls::Runtime& rt,
    std::span<const GameEvent> events,
    std::span<Resref> out_scripts)
{
    if (events.size() != out_scripts.size()) {
        return false;
    }
    std::fill(out_scripts.begin(), out_scripts.end(), Resref{});
    if (events.empty()) {
        return true;
    }

    auto& objects = nw::kernel::objects();
    for (size_t i = 0; i < events.size(); ++i) {
        const auto& ev = events[i];
        if (ev.target == ObjectHandle{} || ev.kind == GameEventKind::none) {
            continue;
        }

        if (ev.kind >= GameEventKind::module_load && ev.kind <= GameEventKind::module_user_defined) {
            if (const auto* mod = objects.get<nw::Module>(ev.target)) {
                out_scripts[i] = resolve_module_script(*mod, ev.kind);
            }
            continue;
        }
        if (ev.kind >= GameEventKind::area_enter && ev.kind <= GameEventKind::area_user_defined) {
            if (const auto* area = objects.get<nw::Area>(ev.target)) {
                out_scripts[i] = resolve_area_script(*area, ev.kind);
            }
            continue;
        }

        nw::smalls::ObjectScriptSlot slot{};
        if (script_slot_for_event(ev.kind, slot)) {
            rt.profile_object_scripts(slot, std::span{&ev.target, 1}, std::span{&out_scripts[i], 1});
        }
    }
    return true;
}

bool resolve_conversation_resrefs(nw::smalls::Runtime& rt,
    std::span<const ObjectHandle> speakers,
    std::span<Resref> out_resrefs)
{
    if (speakers.size() != out_resrefs.size()) {
        return false;
    }
    std::fill(out_resrefs.begin(), out_resrefs.end(), Resref{});
    for (size_t i = 0; i < speakers.size(); ++i) {
        const ObjectHandle h = speakers[i];
        if (h == ObjectHandle{}) {
            continue;
        }
        nw::smalls::ObjectScriptSlot slot{};
        if (h.type == ObjectType::creature) {
            slot = nw::smalls::ObjectScriptSlot::creature_conversation;
        } else if (h.type == ObjectType::door) {
            slot = nw::smalls::ObjectScriptSlot::door_conversation;
        } else if (h.type == ObjectType::placeable) {
            slot = nw::smalls::ObjectScriptSlot::placeable_conversation;
        } else {
            continue;
        }
        rt.profile_object_scripts(slot, std::span{&h, 1}, std::span{&out_resrefs[i], 1});
    }
    return true;
}

GameScriptResult execute_game_script(nw::smalls::Runtime& rt,
    StringView spec,
    StringView default_fn,
    ObjectHandle self,
    ObjectHandle other,
    uint64_t gas_limit,
    std::span<const std::pair<String, String>> params)
{
    GameScriptResult out{};
    if (spec.empty()) {
        return out;
    }
    StringView mod = spec;
    StringView fn_name = default_fn;
    if (const size_t colon = spec.find(':'); colon != StringView::npos) {
        mod = spec.substr(0, colon);
        fn_name = spec.substr(colon + 1);
    }
    if (mod.empty() || fn_name.empty()) {
        return out;
    }

    auto* script = rt.get_module(mod);
    if (!script) {
        return out;
    }
    auto* bc = rt.get_or_compile_module(script);
    const auto* fn = bc ? bc->get_function(fn_name) : nullptr;
    if (!bc || !fn) {
        return out;
    }

    auto make_obj_arg = [&](ObjectHandle h) {
        auto v = nw::smalls::Value::make_object(h);
        const auto subtype = (h != ObjectHandle{}) ? rt.object_subtype_for_tag(h.type) : nw::smalls::invalid_type_id;
        v.type_id = (subtype != nw::smalls::invalid_type_id) ? subtype : rt.object_type();
        return v;
    };

    nw::Vector<nw::smalls::Value> args;
    args.reserve(2);
    if (fn->param_count >= 1) {
        args.push_back(make_obj_arg(self));
    }
    if (fn->param_count >= 2) {
        args.push_back(make_obj_arg(other));
    }

    nw::smalls::Runtime::ScopedScriptParams scoped_params{rt, params};
    const auto res = rt.execute_compiled(bc, fn, args, gas_limit);
    out.gas_used = res.gas_used;

    if (res.ok()) {
        out.status = GameScriptStatus::ok;
        if (res.value.type_id == rt.bool_type()) {
            out.bool_value = res.value.data.bval;
        } else if (res.value.type_id == rt.int_type()) {
            out.bool_value = res.value.data.ival != 0;
        } else if (res.value.type_id == rt.vec3_type()) {
            if (auto* data = rt.get_value_data_ptr(res.value)) {
                std::memcpy(&out.position.emplace(), data, sizeof(glm::vec3));
            }
        }
    } else if (res.gas_exhausted) {
        out.status = GameScriptStatus::gas_exhausted;
        out.error = "gas limit exhausted";
        LOG_F(WARNING, "[gameplay/events] script '{}.{}' hit gas limit ({}/{})",
            mod, fn_name, res.gas_used, gas_limit);
    } else {
        out.status = GameScriptStatus::runtime_error;
        out.error = res.error_message;
        LOG_F(WARNING, "[gameplay/events] script '{}.{}' failed: {}",
            mod, fn_name, res.error_message);
    }
    return out;
}

} // namespace nw::gameplay
