#include "sim_runtime.hpp"
#include "workspace_views.hpp"

#include "../kernel/EventSystem.hpp"
#include "../kernel/Kernel.hpp"
#include "../kernel/Rules.hpp"
#include "../nav/NavGeometry.hpp"
#include "../nav/NavTileBuild.hpp"
#include "../objects/Area.hpp"
#include "../objects/AreaSpatialIndex.hpp"
#include "../objects/Creature.hpp"
#include "../objects/Item.hpp"
#include "../objects/Module.hpp"
#include "../objects/ObjectComponentSystem.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/Placeable.hpp"
#include "../resources/ResourceManager.hpp"
#include "../rules/combat_scheduler.hpp"
#include "../serialization/Gff.hpp"
#include "../smalls/PropsetPool.hpp"
#include "../smalls/runtime.hpp"
#include "../util/scope_exit.hpp"

#include <fmt/core.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace nw::server {
namespace {

bool finite_vec3(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

void push_peer_event(SimRuntime& runtime, uint32_t session_index, const SimEventRow& row)
{
    if (session_index >= runtime.peer_events.size()) {
        return;
    }
    auto& events = runtime.peer_events[session_index];
    // Retain up to queue_limit + 1 so any overflow above sim_peer_reliable_event_queue_limit
    // explicitly sets resync_required when flushed instead of silently dropping events.
    if (events.size() > sim_peer_reliable_event_queue_limit) {
        return;
    }
    events.push_back(row);
}

void push_peer_rejection(SimRuntime& runtime, uint32_t session_index,
    const SimCommand& cmd, Status reason)
{
    push_peer_event(runtime, session_index, SimEventRow{
                                                .source = cmd.actor,
                                                .target = cmd.target,
                                                .point = finite_vec3(cmd.point) ? cmd.point : glm::vec3{0.0f},
                                                .value0 = static_cast<int32_t>(cmd.kind),
                                                .value1 = static_cast<int32_t>(cmd.sequence & 0x7FFFFFFFULL),
                                                .value2 = 0,
                                                .kind = SimEventKind::command_rejected,
                                                .status = static_cast<uint8_t>(reason),
                                                .flags = 0,
                                            });
}

void push_area_event(std::vector<SimEventRow>& events, const SimEventRow& row)
{
    // Retain up to queue_limit + 1 so any overflow above sim_peer_reliable_event_queue_limit
    // explicitly triggers resync_required on flush instead of silently dropping events.
    if (events.size() <= sim_peer_reliable_event_queue_limit) {
        events.push_back(row);
    }
}

void ensure_runtime_area_tables(SimRuntime& runtime)
{
    if (runtime.area_nav.size() != runtime.world.areas.size()) {
        runtime.area_nav.resize(runtime.world.areas.size());
    }
    if (runtime.area_nav_assets.size() != runtime.world.areas.size()) {
        runtime.area_nav_assets.resize(runtime.world.areas.size());
    }
    if (runtime.area_nav_attempted.size() != runtime.world.areas.size()) {
        runtime.area_nav_attempted.resize(runtime.world.areas.size(), 0u);
    }
    if (runtime.area_triggers.size() != runtime.world.areas.size()) {
        runtime.area_triggers.resize(runtime.world.areas.size());
    }
    if (runtime.area_document_ids.size() != runtime.world.areas.size()) {
        runtime.area_document_ids.resize(runtime.world.areas.size(), 0u);
    }
    if (runtime.area_events.size() != runtime.world.areas.size()) {
        runtime.area_events.resize(runtime.world.areas.size());
    }
    if (runtime.area_pending_doors.size() != runtime.world.areas.size()) {
        runtime.area_pending_doors.resize(runtime.world.areas.size());
    }
    if (runtime.area_pending_placeables.size() != runtime.world.areas.size()) {
        runtime.area_pending_placeables.resize(runtime.world.areas.size());
    }
}

float horizontal_dist_sq(glm::vec3 a, glm::vec3 b) noexcept
{
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return dx * dx + dy * dy;
}

glm::vec3 nearest_door_approach(const AreaNavDoorState& door, const AreaNavigationState& nav,
    const AreaSimState& area, uint32_t actor) noexcept
{
    const auto& pose = area.poses[actor];
    const float padding = std::max(pose.collision_radius, nav.clearances[area.routes[actor].surface].radius);
    glm::vec3 approach = door.position;
    float best = std::numeric_limits<float>::infinity();
    for (size_t side = 0; side < 2; ++side) {
        if (!door.approach_valid[side]) { continue; }
        const auto point = door_interaction_position(door, door.approach_positions[side], padding, nav.config.cell_size);
        const float distance = horizontal_dist_sq(pose.position, point);
        if (distance < best) {
            best = distance;
            approach = point;
        }
    }
    return approach;
}

bool within_door_interact_reach(const AreaNavDoorState& door, glm::vec3 actor_pos, glm::vec3 approach) noexcept
{
    return horizontal_dist_sq(actor_pos, door.position) <= sim_default_door_interact_reach * sim_default_door_interact_reach
        || horizontal_dist_sq(actor_pos, approach) <= door_approach_tolerance * door_approach_tolerance;
}

void clear_pending_door_interact(std::vector<SimPendingDoorInteract>& pending, ObjectHandle actor) noexcept
{
    std::erase_if(pending, [&](const SimPendingDoorInteract& entry) {
        return entry.actor == actor;
    });
}

void clear_pending_placeable_interact(std::vector<SimPendingPlaceableInteract>& pending, ObjectHandle actor) noexcept
{
    std::erase_if(pending, [&](const SimPendingPlaceableInteract& entry) {
        return entry.actor == actor;
    });
}

bool within_placeable_interact_reach(glm::vec3 plc_pos, glm::vec3 approach_pos,
    glm::vec3 actor_pos, float reach) noexcept
{
    const float reach_sq = reach * reach;
    if (horizontal_dist_sq(actor_pos, plc_pos) <= reach_sq) {
        return true;
    }
    constexpr float approach_arrive_sq = 0.65f * 0.65f;
    return horizontal_dist_sq(actor_pos, approach_pos) <= approach_arrive_sq;
}

} // namespace

glm::vec3 resolve_placeable_approach_position(AreaNavigationState& nav, uint16_t surface,
    glm::vec3 plc_pos, glm::vec3 actor_pos) noexcept
{
    if (!nav.initialized || !finite_vec3(plc_pos) || !finite_vec3(actor_pos)) {
        return plc_pos;
    }

    constexpr std::array<float, 4> k_ring_radii{0.85f, 1.35f, 1.90f, 2.50f};
    constexpr size_t k_dir_count = 8u;
    constexpr size_t k_batch_count = 1u + k_ring_radii.size() * k_dir_count;
    constexpr float k_two_pi = 6.28318530717958647692f;

    const float dx = actor_pos.x - plc_pos.x;
    const float dy = actor_pos.y - plc_pos.y;
    const float base_angle = (dx * dx + dy * dy > 1e-6f) ? std::atan2(dy, dx) : 0.0f;

    auto search_at_z = [&](float sample_z, glm::vec3& out_best) noexcept -> bool {
        std::array<glm::vec3, k_batch_count> samples{};
        std::array<nav::NavStatus, k_batch_count> statuses{};
        samples[0] = glm::vec3{plc_pos.x, plc_pos.y, sample_z};
        size_t idx = 1u;
        for (const float radius : k_ring_radii) {
            for (size_t d = 0; d < k_dir_count; ++d) {
                const float angle = base_angle + (k_two_pi * static_cast<float>(d)) / static_cast<float>(k_dir_count);
                samples[idx++] = glm::vec3{
                    plc_pos.x + std::cos(angle) * radius,
                    plc_pos.y + std::sin(angle) * radius,
                    sample_z,
                };
            }
        }
        (void)nav::validate_nav_positions(actor_nav_world(nav, surface), samples, statuses);
        if (statuses[0] == nav::NavStatus::ok) {
            out_best = samples[0];
            return true;
        }
        bool found = false;
        float best_score = std::numeric_limits<float>::infinity();
        for (size_t i = 1u; i < k_batch_count; ++i) {
            if (statuses[i] != nav::NavStatus::ok) {
                continue;
            }
            const float dist_plc = std::sqrt(horizontal_dist_sq(samples[i], plc_pos));
            const float dist_actor = std::sqrt(horizontal_dist_sq(samples[i], actor_pos));
            const float score = dist_plc + 0.25f * dist_actor;
            if (!found || score < best_score) {
                found = true;
                best_score = score;
                out_best = samples[i];
            }
        }
        return found;
    };

    glm::vec3 best = plc_pos;
    if (search_at_z(plc_pos.z, best)) {
        return best;
    }
    if (std::abs(plc_pos.z - actor_pos.z) > 0.2f && search_at_z(actor_pos.z, best)) {
        return best;
    }
    return plc_pos;
}

namespace {

struct OwnedScriptCall {
    std::string module;
    std::string function;
    ObjectHandle self{};
    ObjectHandle other{};
    AreaInstanceId area{};
    SimScriptKind kind = SimScriptKind::custom;
    std::vector<std::pair<String, String>> params;
};

bool append_owned_script_call(std::vector<OwnedScriptCall>& out, StringView spec,
    StringView default_fn, ObjectHandle self, ObjectHandle other,
    AreaInstanceId area, SimScriptKind kind,
    std::vector<std::pair<String, String>> params = {})
{
    if (spec.empty()) {
        return false;
    }
    StringView mod = spec;
    StringView fn = default_fn;
    if (const size_t colon = spec.find(':'); colon != StringView::npos) {
        mod = spec.substr(0, colon);
        fn = spec.substr(colon + 1);
    }
    if (mod.empty() || fn.empty()) {
        return false;
    }
    out.push_back(OwnedScriptCall{
        .module = std::string(mod),
        .function = std::string(fn),
        .self = self,
        .other = other,
        .area = area,
        .kind = kind,
        .params = std::move(params),
    });
    return true;
}

SimScriptKind sim_script_kind_for_game_event(gameplay::GameEventKind kind) noexcept
{
    using GK = gameplay::GameEventKind;
    switch (kind) {
    case GK::module_load:
    case GK::module_heartbeat:
    case GK::module_client_enter:
    case GK::module_client_leave:
    case GK::module_player_death:
    case GK::module_player_equip:
    case GK::module_player_unequip:
    case GK::module_item_acquire:
    case GK::module_item_unacquire:
    case GK::module_user_defined:
        return SimScriptKind::module_event;
    case GK::area_enter:
        return SimScriptKind::area_enter;
    case GK::area_exit:
        return SimScriptKind::area_exit;
    case GK::area_heartbeat:
        return SimScriptKind::area_heartbeat;
    case GK::creature_heartbeat:
        return SimScriptKind::creature_heartbeat;
    case GK::creature_spawn:
    case GK::creature_death:
    case GK::creature_attacked:
    case GK::creature_damaged:
    case GK::creature_conversation:
    case GK::creature_user_defined:
        return SimScriptKind::creature_event;
    case GK::door_open:
    case GK::door_closed:
    case GK::door_damaged:
    case GK::door_death:
    case GK::door_click:
    case GK::door_heartbeat:
    case GK::door_user_defined:
        return SimScriptKind::door_event;
    case GK::placeable_used:
    case GK::placeable_open:
    case GK::placeable_inventory_disturbed:
    case GK::placeable_closed:
    case GK::placeable_damaged:
    case GK::placeable_death:
    case GK::placeable_heartbeat:
    case GK::placeable_user_defined:
        return SimScriptKind::placeable_event;
    case GK::trigger_enter:
        return SimScriptKind::trigger_enter;
    case GK::trigger_exit:
        return SimScriptKind::trigger_exit;
    case GK::trigger_heartbeat:
        return SimScriptKind::trigger_heartbeat;
    default:
        return SimScriptKind::custom;
    }
}

bool is_user_defined_event(gameplay::GameEventKind kind) noexcept
{
    using GK = gameplay::GameEventKind;
    return kind == GK::module_user_defined
        || kind == GK::area_user_defined
        || kind == GK::creature_user_defined
        || kind == GK::door_user_defined
        || kind == GK::placeable_user_defined
        || kind == GK::trigger_user_defined;
}

// Imported resource references may have no Smalls implementation. Only
// unbound references use profile defaults. Explicit module:function bindings
// and existing modules retain their own diagnostics and return values.
bool has_player_event_override(smalls::Runtime& rt, StringView spec)
{
    return !spec.empty() && (spec.find(':') != StringView::npos || rt.load_module(spec, false));
}

void append_game_events_to_script_batch(const SimRuntime& runtime, nw::smalls::Runtime& rt,
    std::span<const gameplay::GameEvent> events, std::vector<OwnedScriptCall>& out)
{
    if (events.empty()) {
        return;
    }
    std::vector<Resref> resolved(events.size());
    gameplay::resolve_game_event_scripts(rt, events, resolved);

    for (size_t i = 0; i < events.size(); ++i) {
        const auto& ev = events[i];
        StringView spec{};
        if (const auto ov = runtime.script_overrides.find(ev.target.to_ull());
            ov != runtime.script_overrides.end()) {
            using GK = gameplay::GameEventKind;
            if (ev.kind == GK::area_enter || ev.kind == GK::trigger_enter) {
                spec = ov->second.on_enter;
            } else if (ev.kind == GK::area_exit || ev.kind == GK::trigger_exit) {
                spec = ov->second.on_exit;
            } else if (ev.kind == GK::area_heartbeat || ev.kind == GK::creature_heartbeat
                || ev.kind == GK::trigger_heartbeat || ev.kind == GK::module_heartbeat) {
                spec = ov->second.on_heartbeat;
            }
        }
        if (spec.empty()) {
            spec = resolved[i].view();
        }
        if (ev.kind == gameplay::GameEventKind::module_player_death && !has_player_event_override(rt, spec)) {
            append_owned_script_call(out, rt.profile_module_for_hook("on_player_death"), "on_player_death",
                ev.target, ev.actor, AreaInstanceId{}, SimScriptKind::module_event);
            continue;
        }
        if (spec.empty()) { continue; }
        std::vector<std::pair<String, String>> params;
        if (is_user_defined_event(ev.kind)) {
            char id_buf[16];
            const auto [ptr, ec] = std::to_chars(id_buf, id_buf + sizeof(id_buf), ev.user_defined_id);
            if (ec == std::errc{}) {
                params.emplace_back(String{"event_id"}, String{id_buf, static_cast<size_t>(ptr - id_buf)});
            }
        }
        append_owned_script_call(out, spec, runtime.default_script_entrypoint,
            ev.target, ev.actor, AreaInstanceId{},
            sim_script_kind_for_game_event(ev.kind), std::move(params));
    }
}

// Explicit server health edits must reach the rules that apply the next hit
// as well as the replicated vitals row. Ordinary damage uses the profile directly.
bool set_creature_vitals(ObjectHandle actor, int32_t current, int32_t maximum)
{
    if (actor.type != ObjectType::creature || maximum <= 0) { return false; }
    auto& rt = kernel::runtime();
    const auto profile = rt.profile_module_for_hook("set_creature_vitals");
    if (profile.empty()) { return kernel::objects().components().set_vitals(actor, current, maximum); }
    auto creature = smalls::Value::make_object(actor);
    creature.type_id = rt.object_subtype_for_tag(actor.type);
    const auto result = rt.execute_script(profile, "set_creature_vitals",
        {creature, smalls::Value::make_int(current), smalls::Value::make_int(maximum)}, sim_default_per_call_gas_limit);
    return result.ok() && result.value.type_id == rt.bool_type() && result.value.data.bval;
}

// The button is a synchronous decision for one authenticated avatar. Only
// the server chooses the area and commits an admitted landing in the jump batch.
std::optional<glm::vec3> respawn_position(const SimRuntime& runtime, smalls::Runtime& rt, ObjectHandle actor)
{
    const auto* module = kernel::objects().get<Module>(runtime.module_handle);
    const auto custom = module && has_player_event_override(rt, module->scripts.on_spawnbtndn.view());
    const auto fallback = custom ? StringView{} : rt.profile_module_for_hook("on_spawn_button_down");
    if (!custom && fallback.empty()) { return runtime.entry_position; }

    const auto limit = runtime.script_budget.per_call_gas_limit;
    const auto result = gameplay::execute_game_script(rt,
        custom ? module->scripts.on_spawnbtndn.view() : fallback,
        custom ? runtime.default_script_entrypoint : "on_spawn_button_down", runtime.module_handle, actor,
        limit ? limit : sim_default_per_call_gas_limit);
    if (result.status != gameplay::GameScriptStatus::ok) { return std::nullopt; }
    if (result.bool_value) { return runtime.entry_position; }
    return result.position;
}

constexpr float default_server_melee_attack_range = 2.5f;
constexpr float default_server_ability_range = 12.0f;

gameplay::ActorActionRequest make_attack_request(uint32_t index, ObjectHandle actor, ObjectHandle target)
{
    const auto* attacker = kernel::objects().get<Creature>(actor);
    return {.actor_index = index, .kind = gameplay::ActionKind::attack, .target = target, .ability_range = combat::resolve_attack_range(attacker, default_server_melee_attack_range, target)};
}

ObjectHandle active_attack_target(const gameplay::ActorActionState& action)
{
    return action.kind == gameplay::ActionKind::attack && action.phase != gameplay::ActionPhase::finished
            && action.phase != gameplay::ActionPhase::idle
        ? action.target
        : ObjectHandle{};
}

bool has_ground_model(ObjectHandle item)
{
    if (item.type != ObjectType::item) { return false; }
    const auto* visual = kernel::objects().components().find_visual(item);
    return visual && visual->owner == item
        && std::ranges::any_of(visual->models, [](const auto& model) {
               return !model.model.empty() && object_visual_model_visible_in_mode(model, ObjectVisualRenderMode::game);
           });
}

bool enemy_factions(int32_t viewer, int32_t other)
{
    return viewer >= 0 && other >= 0 && viewer != other;
}

// Read the settled death flags and the same hostility inputs used for pose
// publication. Choose every replacement before changing any player's action.
void collect_followup_attacks(const SimRuntime& runtime, const AreaSimState& area,
    std::vector<gameplay::ActorActionRequest>& requests)
{
    requests.clear();
    const float radius = runtime.aoi_radius > 0 ? runtime.aoi_radius : sim_default_aoi_radius;
    std::vector<int32_t> factions;
    for (size_t s = 0; s < runtime.world.session_controls.size() && s < runtime.sessions.size(); ++s) {
        const auto& player = runtime.world.session_controls[s];
        const auto idx = player.actor_index;
        if (runtime.sessions[s].role != SimSessionRole::player || player.area != area.instance_id
            || idx >= area.poses.size() || (area.poses[idx].flags & pose_flag_dead)) { continue; }
        const auto previous = active_attack_target(area.actions[idx]);
        if (previous.type != ObjectType::creature) { continue; }
        const auto target = area.actor_index_by_handle.find(previous.to_ull());
        if (target == area.actor_index_by_handle.end() || !(area.poses[target->second].flags & pose_flag_dead)) { continue; }

        if (factions.empty()) {
            factions.resize(area.actor_handles.size());
            kernel::runtime().profile_enemy_factions(area.actor_handles, factions);
        }
        ObjectHandle nearest{};
        float best = std::numeric_limits<float>::infinity();
        for (size_t i = 0; i < area.poses.size(); ++i) {
            const auto candidate = area.actor_handles[i];
            if (i == idx || candidate.type != ObjectType::creature || (area.poses[i].flags & pose_flag_dead)) { continue; }
            const auto delta = area.poses[i].position - area.poses[idx].position;
            const float distance = glm::dot(delta, delta);
            if (!std::isfinite(distance) || delta.x * delta.x + delta.y * delta.y > radius * radius
                || distance > best || (distance == best && candidate.to_ull() >= nearest.to_ull())) { continue; }
            if (!enemy_factions(factions[idx], factions[i]) && active_attack_target(area.actions[i]) != player.actor) { continue; }
            nearest = candidate;
            best = distance;
        }
        if (nearest != ObjectHandle{}) {
            requests.push_back(make_attack_request(idx, player.actor, nearest));
        }
    }
}

// Stages one reliable Lane B event into a session's bounded FIFO.
// Overflow NEVER silently drops state: exceeding sim_peer_reliable_event_queue_limit
// marks resync_required = true, needs_pose_baseline = true, and drops partial deltas
// so the peer recovers atomically via build_sim_resync_event_batches.
bool stage_session_reliable_event(SimSessionInputState& session, const SimEventRow& row)
{
    if (session.resync_required) {
        return false;
    }
    if (session.pending_reliable_events.size() >= sim_peer_reliable_event_queue_limit) {
        session.resync_required = true;
        session.needs_pose_baseline = true;
        session.pending_reliable_events.clear();
        return false;
    }
    session.pending_reliable_events.push_back(row);
    return true;
}

// The private view is per player. Publish the union of open lids in each
// area, including to late arrivals, and close only after the last viewer.
void flush_sim_tick_events_to_sessions(SimRuntime& runtime)
{
    std::vector<std::pair<AreaInstanceId, ObjectHandle>> open;
    for (size_t i = 0; i < runtime.sessions.size() && i < runtime.world.session_controls.size(); ++i) {
        const auto& loot = runtime.sessions[i].loot;
        if (loot.chest.type != ObjectType::placeable) { continue; }
        const auto& binding = runtime.world.session_controls[i];
        if (binding.bound() && binding.actor == loot.actor) { open.emplace_back(binding.area, loot.chest); }
    }
    std::ranges::sort(open, {}, &decltype(open)::value_type::second);
    std::vector<ObjectHandle> current;
    for (size_t s = 0; s < runtime.sessions.size(); ++s) {
        auto& session = runtime.sessions[s];
        if (s < runtime.peer_events.size() && !runtime.peer_events[s].empty()) {
            for (const auto& ev : runtime.peer_events[s]) {
                if (ev.kind == SimEventKind::control_changed || ev.kind == SimEventKind::area_changed) {
                    if (ev.kind == SimEventKind::area_changed) { session.visible_open_containers.clear(); }
                    if (ev.kind == SimEventKind::control_changed) {
                        session.quick_items = {};
                        session.quickbar_request = 0;
                    }
                    session.inventory_page = 0;
                    session.inventory_dirty = session.equipment_visual_dirty = true;
                }
                if (!stage_session_reliable_event(session, ev)) {
                    break;
                }
            }
        }
        if (s < runtime.world.session_controls.size()) {
            const auto& binding = runtime.world.session_controls[s];
            auto& previous = session.visible_open_containers;
            if (binding.bound() && (!open.empty() || !previous.empty()) && !session.resync_required) {
                current.clear();
                for (const auto& [area, chest] : open) {
                    if (area == binding.area && (current.empty() || current.back() != chest)) { current.push_back(chest); }
                }
                if (const auto* area = find_sim_area(runtime.world, binding.area); area && previous != current) {
                    const auto changes = [&](const auto& from, const auto& to, bool opened) {
                        for (const auto chest : from) {
                            if (std::ranges::binary_search(to, chest)) { continue; }
                            if (!stage_session_reliable_event(session, {.source = area->area_handle, .target = chest, .value0 = int(opened), .kind = SimEventKind::container_state_changed, .status = static_cast<uint8_t>(Status::ok)})) { return false; }
                        }
                        return true;
                    };
                    if (changes(previous, current, false) && changes(current, previous, true)) { previous = current; }
                }
            }
            if (binding.bound() && binding.area.slot < runtime.area_events.size()
                && !runtime.area_events[binding.area.slot].empty()) {
                for (const auto& ev : runtime.area_events[binding.area.slot]) {
                    if (ev.source == binding.actor && (ev.kind == SimEventKind::item_transferred || ev.kind == SimEventKind::item_used || ev.kind == SimEventKind::ability_resolved || ev.kind == SimEventKind::equipment_changed)) {
                        session.inventory_dirty = true;
                        session.equipment_visual_dirty |= ev.kind == SimEventKind::equipment_changed && ev.value2 != 0;
                    }
                    if (!stage_session_reliable_event(session, ev)) {
                        break;
                    }
                }
            }
        }
    }
    for (auto& evs : runtime.peer_events) {
        evs.clear();
    }
    for (auto& evs : runtime.area_events) {
        evs.clear();
    }
}

std::string truncate_utf8(std::string_view input, size_t max_bytes)
{
    if (input.size() <= max_bytes) {
        return std::string{input};
    }
    size_t end = max_bytes;
    while (end > 0 && (static_cast<unsigned char>(input[end]) & 0xC0u) == 0x80u) {
        --end;
    }
    return std::string{input.substr(0, end)};
}

SimConversationSnapshot make_conversation_snapshot(uint64_t world, uint64_t tick,
    const gameplay::ConversationView& view)
{
    SimConversationSnapshot snap;
    snap.world = world;
    snap.tick = tick;
    snap.conversation_id = view.conversation_id;
    snap.listener = view.listener;
    snap.speaker = view.speaker;
    snap.status = static_cast<uint8_t>(view.status);
    snap.role = static_cast<uint8_t>(view.observing ? SimConversationRole::observer : SimConversationRole::controller);
    snap.entry_node_index = view.entry_node_index;
    snap.animation = static_cast<uint16_t>(view.animation);
    snap.delay = view.delay;
    snap.entry_text = truncate_utf8(view.entry_text, sim_conversation_text_limit);
    snap.speaker_tag = truncate_utf8(view.speaker_tag, sim_conversation_tag_limit);
    snap.sound = truncate_utf8(view.sound.view(), sim_conversation_tag_limit);

    // Reserve the extended row budget even when the legacy encoder can omit the labels.
    constexpr size_t rncv_fixed_header = 64;
    size_t wire_bytes = rncv_fixed_header
        + sizeof(uint32_t) + snap.entry_text.size()
        + sizeof(uint16_t) + snap.speaker_tag.size()
        + sizeof(uint16_t) + snap.sound.size();

    const size_t max_replies = std::min<size_t>(view.replies.size(), sim_conversation_reply_limit);
    snap.replies.reserve(max_replies);
    for (size_t i = 0; i < max_replies; ++i) {
        const auto& src = view.replies[i];
        SimConversationReplyRow row{
            .reply_index = src.reply_index,
            .text = truncate_utf8(src.text, sim_conversation_text_limit),
            .speaker_tag = truncate_utf8(src.speaker_tag, sim_conversation_tag_limit),
            .tag = truncate_utf8(src.tag, sim_conversation_tag_limit),
            .check = truncate_utf8(src.check, sim_conversation_tag_limit),
            .locked_reason = truncate_utf8(src.locked_reason, sim_conversation_tag_limit),
        };
        const size_t row_bytes = sizeof(uint32_t)
            + sizeof(uint32_t) + row.text.size()
            + sizeof(uint16_t) + row.speaker_tag.size()
            + 3 * sizeof(uint16_t) + row.tag.size() + row.check.size() + row.locked_reason.size();
        if (row_bytes > sim_conversation_wire_bytes_limit - wire_bytes) {
            break;
        }
        wire_bytes += row_bytes;
        snap.replies.push_back(std::move(row));
    }
    return snap;
}

bool stage_session_conversation_snapshot(SimSessionInputState& session, SimConversationSnapshot snapshot)
{
    if (session.resync_required) {
        return false;
    }
    if (session.pending_conversation_snapshots.size() >= sim_peer_conversation_snapshot_queue_limit) {
        session.resync_required = true;
        session.needs_pose_baseline = true;
        session.pending_reliable_events.clear();
        session.pending_conversation_snapshots.clear();
        return false;
    }
    session.pending_conversation_snapshots.push_back(std::move(snapshot));
    return true;
}

void sync_dirty_journals_to_sessions(SimRuntime& runtime)
{
    if (runtime.journal.shared_dirty) {
        for (auto& session : runtime.sessions) {
            session.journal_snapshot_dirty = true;
        }
        runtime.journal.shared_dirty = false;
        runtime.journal.dirty_actors.clear();
        return;
    }
    if (runtime.journal.dirty_actors.empty()) { return; }
    std::vector<ObjectHandle> dirty_actors;
    gameplay::drain_dirty_journal_actors(runtime.journal, dirty_actors);
    for (const ObjectHandle actor : dirty_actors) {
        for (size_t s = 0; s < runtime.world.session_controls.size() && s < runtime.sessions.size(); ++s) {
            const auto& binding = runtime.world.session_controls[s];
            if (binding.bound() && binding.actor == actor) {
                runtime.sessions[s].journal_snapshot_dirty = true;
            }
        }
    }
}

SimJournalSnapshot build_actor_journal_snapshot(const SimRuntime& runtime, ObjectHandle actor, bool baseline)
{
    SimJournalSnapshot snap;
    snap.world = runtime.world.incarnation;
    snap.tick = runtime.world.clock.current_tick;
    snap.actor = actor;
    snap.flags = baseline ? sim_journal_flag_baseline : 0u;

    std::vector<gameplay::JournalEntryView> entries;
    gameplay::collect_actor_journal(runtime.journal, actor, entries);
    std::sort(entries.begin(), entries.end(),
        [](const gameplay::JournalEntryView& a, const gameplay::JournalEntryView& b) {
            return std::tie(a.quest_tag, a.objective.scope, a.objective.name)
                < std::tie(b.quest_tag, b.objective.scope, b.objective.name);
        });

    constexpr size_t rnjv_fixed_header = 36;
    size_t wire_bytes = rnjv_fixed_header;
    const size_t limit = std::min<size_t>(entries.size(), sim_journal_entry_limit);
    snap.entries.reserve(limit);
    for (size_t i = 0; i < limit; ++i) {
        std::string tag = truncate_utf8(entries[i].quest_tag, sim_journal_tag_limit);
        if (tag.empty()) {
            continue;
        }
        const size_t row_bytes = sizeof(uint16_t) + tag.size()
            + sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint8_t) + sizeof(uint8_t)
            + journal_objective_wire_bytes(entries[i].objective);
        if (row_bytes > sim_journal_wire_bytes_limit - wire_bytes) {
            break;
        }
        wire_bytes += row_bytes;
        snap.entries.push_back(SimJournalEntryRow{
            .quest_tag = std::move(tag),
            .entry_id = entries[i].entry_id,
            .xp_awarded = entries[i].xp_awarded,
            .completed = entries[i].completed,
            .objective = std::move(entries[i].objective),
        });
    }
    return snap;
}

void execute_owned_script_batch(nw::smalls::Runtime& rt, const SimScriptBudget& budget,
    const std::vector<OwnedScriptCall>& owned_calls, SimScriptTickStats& out_stats,
    std::vector<SimScriptAttack>* attacks = nullptr)
{
    if (owned_calls.empty()) {
        return;
    }
    std::vector<SimScriptCall> views;
    views.reserve(owned_calls.size());
    for (const auto& c : owned_calls) {
        views.push_back(SimScriptCall{
            .module = c.module,
            .function = c.function,
            .self = c.self,
            .other = c.other,
            .area = c.area,
            .kind = c.kind,
            .params = c.params,
        });
    }
    std::vector<SimScriptStatus> statuses(views.size(), SimScriptStatus::missing);
    dispatch_sim_scripts(rt, budget, views, statuses, out_stats, attacks);
}

bool find_actor_in_sim_areas(SimRuntime& runtime, ObjectHandle actor, AreaInstanceId hint,
    AreaSimState*& out_area, uint32_t& out_index) noexcept
{
    out_area = nullptr;
    out_index = sim_invalid_slot;
    if (actor == ObjectHandle{}) {
        return false;
    }
    const uint64_t key = actor.to_ull();
    if (auto* hinted = find_sim_area(runtime.world, hint)) {
        if (const auto it = hinted->actor_index_by_handle.find(key);
            it != hinted->actor_index_by_handle.end()) {
            out_area = hinted;
            out_index = it->second;
            return true;
        }
    }
    if (kernel::services().mode() == kernel::ServiceMode::game && kernel::services().generation()) {
        if (const auto* sp = nw::kernel::objects().components().find_spatial(actor);
            sp && sp->area != object_invalid) {
            for (auto& area : runtime.world.areas) {
                if (area.occupied && area.area_handle.id == sp->area) {
                    if (const auto it = area.actor_index_by_handle.find(key);
                        it != area.actor_index_by_handle.end()) {
                        out_area = &area;
                        out_index = it->second;
                        return true;
                    }
                    break;
                }
            }
        }
    }
    for (auto& area : runtime.world.areas) {
        if (!area.occupied) {
            continue;
        }
        if (const auto it = area.actor_index_by_handle.find(key);
            it != area.actor_index_by_handle.end()) {
            out_area = &area;
            out_index = it->second;
            return true;
        }
    }
    return false;
}

uint32_t area_document_id_for_slot(const SimRuntime& runtime, uint16_t slot) noexcept
{
    return slot < runtime.area_document_ids.size() ? runtime.area_document_ids[slot] : 0u;
}

void publish_conversation_exits(SimRuntime& runtime, std::span<const gameplay::ConversationExit> exits)
{
    for (const auto& exit : exits) {
        for (uint32_t s = 0; s < runtime.world.session_controls.size() && s < runtime.sessions.size(); ++s) {
            const auto& binding = runtime.world.session_controls[s];
            if (!binding.bound() || binding.actor != exit.actor) { continue; }
            push_peer_event(runtime, s, SimEventRow{.source = exit.actor, .target = exit.speaker, .value0 = 1, .value1 = -1, .kind = SimEventKind::conversation_ended, .status = static_cast<uint8_t>(Status::ok)});
            stage_session_conversation_snapshot(runtime.sessions[s], SimConversationSnapshot{.world = runtime.world.incarnation, .tick = runtime.world.clock.current_tick, .conversation_id = exit.conversation_id, .listener = exit.actor, .speaker = exit.speaker, .status = static_cast<uint8_t>(gameplay::ConversationStatus::aborted), .role = static_cast<uint8_t>(exit.observing ? SimConversationRole::observer : SimConversationRole::controller)});
        }
    }
}

void prune_session_conversations(SimRuntime& runtime, smalls::Runtime& rt, ObjectHandle departing = ObjectHandle{})
{
    if (runtime.conversations.active.empty()) { return; }
    std::vector<gameplay::ConversationExit> exits;
    gameplay::prune_conversations(runtime.conversations, rt, &runtime.journal, runtime.world.clock.current_tick,
        &exits, departing);
    publish_conversation_exits(runtime, exits);
}

bool is_controlled(const SimWorld& world, ObjectHandle actor)
{
    return std::ranges::any_of(world.session_controls, [&](const auto& binding) {
        return binding.bound() && binding.actor == actor;
    });
}

void face_actor(AreaSimState& area, uint32_t idx, uint32_t target)
{
    auto& pose = area.poses[idx];
    const auto delta = area.poses[target].position - pose.position;
    if (delta.x * delta.x + delta.y * delta.y <= 1e-6f) { return; }
    const float yaw = std::atan2(delta.y, delta.x);
    if (pose.yaw == yaw) { return; }
    pose.yaw = yaw;
    kernel::objects().components().set_orientation(area.actor_handles[idx], {std::cos(yaw), std::sin(yaw), 0.0f});
    mark_sim_actor_pose_dirty(area, idx);
}

// A greeting turns an idle NPC once. A later observer, an authored action
// or a player controlling the speaker must never compete for its facing.
void face_conversation_speakers(SimRuntime& runtime, AreaSimState& area,
    std::span<const gameplay::ConversationStartRequest> greetings)
{
    for (const auto& greeting : greetings) {
        if (greeting.speaker.type != ObjectType::creature) { continue; }
        const auto actor = area.actor_index_by_handle.find(greeting.speaker.to_ull());
        const auto listener = area.actor_index_by_handle.find(greeting.listener.to_ull());
        if (actor == area.actor_index_by_handle.end() || listener == area.actor_index_by_handle.end()) { continue; }
        const auto idx = actor->second;
        const auto phase = area.actions[idx].phase;
        auto& pose = area.poses[idx];
        if ((phase != gameplay::ActionPhase::idle && phase != gameplay::ActionPhase::finished)
            || area.actions[idx].previous.kind != gameplay::ActionKind::cancel
            || (pose.flags & (pose_flag_moving | pose_flag_dead))) { continue; }
        if (is_controlled(runtime.world, greeting.speaker)) { continue; }
        face_actor(area, idx, listener->second);
    }
}

void publish_conversation_turn(SimRuntime& runtime, uint32_t controller,
    const gameplay::ConversationView& view, std::span<const ObjectHandle> observers, uint32_t selected_reply)
{
    auto snapshot = make_conversation_snapshot(runtime.world.incarnation, runtime.world.clock.current_tick, view);
    if (view.status != gameplay::ConversationStatus::aborted) { snapshot.selected_reply = selected_reply; }
    for (auto actor : observers) {
        for (size_t s = 0; s < runtime.world.session_controls.size() && s < runtime.sessions.size(); ++s) {
            const auto& binding = runtime.world.session_controls[s];
            if (!binding.bound() || binding.actor != actor) { continue; }
            auto copy = snapshot;
            copy.listener = actor;
            copy.role = static_cast<uint8_t>(SimConversationRole::observer);
            stage_session_conversation_snapshot(runtime.sessions[s], std::move(copy));
        }
    }
    stage_session_conversation_snapshot(runtime.sessions[controller], std::move(snapshot));
}

} // namespace

bool initialize_sim_runtime(SimRuntime& runtime, const World& world, RunMode mode,
    uint64_t seed, uint64_t initial_wall_ns,
    uint32_t area_capacity, uint32_t max_catchup_ticks)
{
    if (runtime.initialized) {
        return false;
    }
    SimRuntime staged;
    if (!initialize_sim_world(staged.world, world, mode, seed, initial_wall_ns,
            area_capacity, max_catchup_ticks)) {
        return false;
    }
    staged.area_nav.resize(staged.world.areas.size());
    staged.area_nav_attempted.resize(staged.world.areas.size(), 0u);
    staged.area_triggers.resize(staged.world.areas.size());
    staged.area_document_ids.resize(staged.world.areas.size(), 0u);
    staged.area_events.resize(staged.world.areas.size());
    staged.area_pending_doors.resize(staged.world.areas.size());
    staged.area_pending_placeables.resize(staged.world.areas.size());
    staged.sessions.resize(staged.world.session_controls.size());
    staged.peer_events.resize(staged.world.session_controls.size());
    staged.initialized = true;
    runtime = std::move(staged);
    return true;
}

bool populate_sim_runtime_from_module(SimRuntime& runtime, nw::Module& module,
    std::string& diagnostic, SimModuleBootstrapStats* out_stats, std::span<AreaNavAsset> assets)
{
    diagnostic.clear();
    if (out_stats) {
        *out_stats = {};
    }
    if (!runtime.initialized) {
        diagnostic = "SimRuntime must be initialized before module bootstrap";
        return false;
    }
    if (!module.instantiated_ && !module.instantiate()) {
        diagnostic = "Failed to instantiate module areas for simulation";
        return false;
    }

    const size_t area_count = module.area_count();
    if (area_count == 0) {
        diagnostic = "Module contains no areas to simulate";
        return false;
    }
    if (area_count > runtime.world.areas.size()) {
        diagnostic = fmt::format("Module has {} areas, exceeding SimWorld capacity ({})",
            area_count, runtime.world.areas.size());
        return false;
    }

    ensure_runtime_area_tables(runtime);

    std::vector<SimAreaRegistration> regs;
    std::vector<nw::Area*> area_ptrs;
    regs.reserve(area_count);
    area_ptrs.reserve(area_count);
    for (size_t i = 0; i < area_count; ++i) {
        nw::Area* area_obj = module.get_area(i);
        if (!area_obj || area_obj->handle().type != ObjectType::area) {
            diagnostic = fmt::format("Module area index {} is null or invalid", i);
            return false;
        }
        regs.push_back(SimAreaRegistration{
            .area_handle = area_obj->handle(),
            .template_resref = area_obj->resref,
        });
        area_ptrs.push_back(area_obj);
    }

    // Embedded callers can supply raw, unpackaged modules. Finish their entire
    // build before registering any areas, including ones activated much later.
    std::vector<AreaNavAsset> unpackaged;
    if (assets.empty()) {
        NavigationBakeStats bake_stats;
        unpackaged.resize(area_count);
        if (!bake_area_navigation(area_ptrs, {}, unpackaged, bake_stats, diagnostic)) { return false; }
        assets = unpackaged;
    }
    if (assets.size() != area_count) {
        diagnostic = "Navigation asset count differs from module area count";
        return false;
    }
    std::vector<AreaInstanceId> area_ids(regs.size());
    std::vector<Status> reg_statuses(regs.size(), Status::invalid_input);
    if (!register_sim_areas(runtime.world, regs, area_ids, reg_statuses)) {
        diagnostic = "Batch SimWorld area registration failed";
        return false;
    }
    for (size_t i = 0; i < reg_statuses.size(); ++i) {
        if (reg_statuses[i] != Status::ok || !area_ids[i].valid()) {
            diagnostic = fmt::format("Failed to register module area '{}' (status {})",
                area_ptrs[i]->resref.view(), static_cast<uint32_t>(reg_statuses[i]));
            return false;
        }
    }

    SimModuleBootstrapStats stats{};
    stats.areas_registered = area_ids.size();

    runtime.module_handle = module.handle();
    runtime.module_time = SimModuleTimeConfig{
        .start_hour = module.start_hour < 24u ? module.start_hour : uint8_t{13},
        .dawn_hour = (module.dawn_hour < 24u && module.dusk_hour < 24u && module.dawn_hour != module.dusk_hour)
            ? module.dawn_hour
            : uint8_t{6},
        .dusk_hour = (module.dawn_hour < 24u && module.dusk_hour < 24u && module.dawn_hour != module.dusk_hour)
            ? module.dusk_hour
            : uint8_t{18},
        .minutes_per_hour = (module.minutes_per_hour >= 1u && module.minutes_per_hour <= 60u)
            ? module.minutes_per_hour
            : uint8_t{2},
    };
    if (runtime.module_handle != ObjectHandle{}) {
        const gameplay::GameEvent load_ev{
            .target = runtime.module_handle,
            .actor = ObjectHandle{},
            .kind = gameplay::GameEventKind::module_load,
        };
        gameplay::enqueue_game_events(runtime.game_events, std::span{&load_ev, 1});
    }

    // Load module.jrl catalog when present in ResourceManager.
    if (!runtime.journal.has_catalog) {
        if (auto* resman = nw::kernel::services().get_mut<nw::ResourceManager>()) {
            auto jrl_data = resman->demand(Resource{Resref{"module"}, ResourceType::jrl});
            if (jrl_data.bytes.size() >= 8) {
                Gff gff(std::move(jrl_data));
                if (gff.valid()) {
                    nw::Journal parsed(gff.toplevel());
                    if (parsed.valid()) {
                        gameplay::set_journal_catalog(runtime.journal, std::move(parsed));
                    }
                }
            }
        }
    }

    // Resolve authoritative entry area & location from Module metadata.
    AreaInstanceId resolved_entry = area_ids[0];
    if (!module.entry_area.empty()) {
        for (size_t i = 0; i < area_ptrs.size(); ++i) {
            if (area_ptrs[i]->resref == module.entry_area) {
                resolved_entry = area_ids[i];
                break;
            }
        }
    }
    runtime.entry_area = resolved_entry;
    runtime.entry_position = finite_vec3(module.entry_position)
        ? module.entry_position
        : glm::vec3{0.0f};
    if (std::isfinite(module.entry_orientation.x) && std::isfinite(module.entry_orientation.y)
        && (module.entry_orientation.x != 0.0f || module.entry_orientation.y != 0.0f)) {
        runtime.entry_yaw = std::atan2(module.entry_orientation.y, module.entry_orientation.x);
    } else {
        runtime.entry_yaw = 0.0f;
    }

    auto& components = nw::kernel::objects().components();
    std::vector<ObjectID> spatial_area_ids;
    spatial_area_ids.reserve(area_ids.size());

    const bool eager_all_nav = area_ptrs.size() <= sim_eager_nav_area_threshold;
    for (size_t i = 0; i < area_ptrs.size(); ++i) {
        nw::Area* area_obj = area_ptrs[i];
        const AreaInstanceId area_id = area_ids[i];
        auto* sim_area = find_sim_area(runtime.world, area_id);
        if (!sim_area) {
            continue;
        }
        spatial_area_ids.push_back(area_obj->handle().id);

        // Initialize area navigation & doors eagerly for small modules or the entry area;
        // defer non-entry areas on large modules until first player/DM entry or restore.
        if (eager_all_nav || area_id == runtime.entry_area) {
            runtime.area_nav_attempted[area_id.slot] = 1u;
            auto& navigation = runtime.area_nav[area_id.slot];
            if (assets[i].receipt.bytes) {
                if (!load_area_navigation(*area_obj, assets[i], navigation)) {
                    diagnostic = fmt::format("Failed to load baked navigation for '{}'", area_obj->resref.view());
                    return false;
                }
                ++stats.areas_with_nav;
                stats.doors_registered += navigation.doors.size();
            } else {
                ++stats.areas_without_nav;
            }
        } else {
            runtime.area_nav_assets[area_id.slot] = std::move(assets[i]);
            ++stats.areas_nav_deferred;
        }

        // Batch-spawn authored area creatures in deterministic authored order.
        std::vector<SimActorSpawn> spawns;
        spawns.reserve(area_obj->creatures.size());
        for (nw::Creature* cre : area_obj->creatures) {
            if (!cre || cre->handle().id == object_invalid) {
                continue;
            }
            glm::vec3 pos{0.0f};
            float yaw = 0.0f;
            if (const auto* sp = components.find_spatial(cre->handle())) {
                if (finite_vec3(sp->position)) {
                    pos = sp->position;
                }
                if (std::isfinite(sp->orientation.x) && std::isfinite(sp->orientation.y)
                    && (sp->orientation.x != 0.0f || sp->orientation.y != 0.0f)) {
                    yaw = std::atan2(sp->orientation.y, sp->orientation.x);
                }
            }
            components.set_area(cre->handle(), area_obj->handle().id);
            components.set_position(cre->handle(), pos);
            spawns.push_back(SimActorSpawn{
                .area = area_id,
                .actor = cre->handle(),
                .position = pos,
                .yaw = yaw,
            });
        }

        if (!spawns.empty()) {
            std::vector<uint32_t> actor_indices(spawns.size(), sim_invalid_slot);
            std::vector<Status> spawn_statuses(spawns.size(), Status::invalid_input);
            if (!spawn_sim_actors(runtime.world, spawns, actor_indices, spawn_statuses)) {
                diagnostic = fmt::format("Batch actor spawn failed for area '{}'", area_obj->resref.view());
                return false;
            }
            std::vector<uint32_t> valid_indices;
            valid_indices.reserve(spawns.size());
            std::vector<gameplay::GameEvent> spawn_events;
            spawn_events.reserve(spawns.size());
            for (size_t c = 0; c < spawn_statuses.size(); ++c) {
                if (spawn_statuses[c] == Status::ok && actor_indices[c] != sim_invalid_slot) {
                    valid_indices.push_back(actor_indices[c]);
                    spawn_events.push_back(gameplay::GameEvent{
                        .target = spawns[c].actor,
                        .actor = ObjectHandle{},
                        .kind = gameplay::GameEventKind::creature_spawn,
                    });
                    ++stats.actors_spawned;
                }
            }
            if (!spawn_events.empty()) {
                gameplay::enqueue_game_events(runtime.game_events, spawn_events);
            }
            if (runtime.area_nav[area_id.slot].initialized && !valid_indices.empty()) {
                std::vector<nw::nav::NavStatus> nav_results(valid_indices.size());
                if (register_area_nav_actors(*sim_area, runtime.area_nav[area_id.slot],
                        valid_indices, nav_results)) {
                    for (const auto ns : nav_results) {
                        if (ns == nw::nav::NavStatus::ok || ns == nw::nav::NavStatus::clamped) {
                            ++stats.nav_actors_registered;
                        }
                    }
                }
            }
        }
    }

    stats.triggers_synced = sync_sim_area_triggers(runtime, area_ids);
    if (!spatial_area_ids.empty()) {
        stats.spatial_areas_reindexed = nw::reindex_area_spatials(components, spatial_area_ids);
    }
    if (out_stats) {
        *out_stats = stats;
    }
    return true;
}

bool ensure_sim_areas_nav_initialized(SimRuntime& runtime,
    std::span<const AreaInstanceId> areas,
    SimAreaNavInitStats* out_stats)
{
    SimAreaNavInitStats stats{};
    if (out_stats) {
        *out_stats = stats;
    }
    if (!runtime.initialized) {
        return false;
    }
    if (areas.empty()) {
        return true;
    }
    ensure_runtime_area_tables(runtime);
    auto& objects = nw::kernel::objects();
    std::vector<uint32_t> actor_indices;
    std::vector<nw::nav::NavStatus> nav_results;

    for (const AreaInstanceId area_id : areas) {
        auto* sim_area = find_sim_area(runtime.world, area_id);
        if (!sim_area) {
            continue;
        }
        const uint16_t slot = area_id.slot;
        if (runtime.area_nav[slot].initialized || runtime.area_nav_attempted[slot] != 0u) {
            continue;
        }
        auto& asset = runtime.area_nav_assets[slot];
        if (!asset.receipt.bytes) {
            runtime.area_nav_attempted[slot] = 1u;
            ++stats.areas_without_nav;
            continue;
        }
        nw::Area* area_obj = objects.get<nw::Area>(sim_area->area_handle);
        if (!area_obj || !load_area_navigation(*area_obj, asset, runtime.area_nav[slot])) {
            LOG_F(ERROR, "Failed to load baked navigation for area slot %u", static_cast<unsigned>(slot));
            return false;
        }
        runtime.area_nav_attempted[slot] = 1u;
        asset = {};
        ++stats.areas_initialized;
        stats.doors_registered += runtime.area_nav[slot].doors.size();

        const size_t actor_count = sim_area->actor_handles.size();
        if (actor_count > 0) {
            actor_indices.resize(actor_count);
            for (size_t i = 0; i < actor_count; ++i) {
                actor_indices[i] = static_cast<uint32_t>(i);
            }
            nav_results.assign(actor_count, nw::nav::NavStatus::rejected);
            if (register_area_nav_actors(*sim_area, runtime.area_nav[slot], actor_indices, nav_results)) {
                for (const auto ns : nav_results) {
                    if (ns == nw::nav::NavStatus::ok || ns == nw::nav::NavStatus::clamped) {
                        ++stats.nav_actors_registered;
                    }
                }
            }
        }
    }

    if (out_stats) {
        *out_stats = stats;
    }
    return true;
}

Status resolve_ability_requests(ObjectHandle actor, uint32_t actor_index,
    std::span<const SimCommand> commands, std::span<gameplay::ActorActionRequest> requests)
{
    if (commands.size() != requests.size()) { return Status::invalid_input; }
    auto& rt = kernel::runtime();
    for (size_t i = 0; i < commands.size(); ++i) {
        const auto& cmd = commands[i];
        if (cmd.kind != SimCommandKind::use_ability || cmd.param0 < 0 || cmd.param0 > 3
            || cmd.param1 < 0 || cmd.param2 < -1) { return Status::invalid_input; }
        // Only the low word carries the source. Range, radius and timing
        // always come from the active profile, including for local preview.
        const int32_t source = cmd.param2 >= 0 ? (cmd.param2 & 0xffff) : -1;
        smalls::ProfileAbilityPolicy policy{};
        if (rt.profile_has_ability_policy_hook()
            && (!rt.profile_resolve_ability_policy(actor, cmd.param0, cmd.param1, source, 0, policy)
                || !policy.valid)) { return Status::rejected; }
        requests[i] = {
            .actor_index = actor_index,
            .kind = gameplay::ActionKind::use_ability,
            .target = cmd.target,
            .destination = cmd.point,
            .ability_domain = cmd.param0,
            .ability_id = cmd.param1,
            .ability_source = source,
            .ability_range = policy.range > 0.0f ? policy.range : default_server_ability_range,
            .ability_aoe_radius = policy.aoe_radius > 0.f ? policy.aoe_radius : 0.f,
            .cast_ticks = policy.cast_ticks,
            .ability_flags = cmd.flags,
        };
    }
    return Status::ok;
}

bool bind_sim_session_on_join(SimRuntime& runtime, uint32_t session_index,
    ObjectHandle& out_actor, AreaInstanceId& out_area, std::string& diagnostic)
{
    out_actor = ObjectHandle{};
    out_area = AreaInstanceId{};
    diagnostic.clear();
    if (!runtime.initialized
        || session_index >= runtime.sessions.size()
        || session_index >= runtime.world.session_controls.size()) {
        diagnostic = "Invalid session index for simulation join";
        return false;
    }

    auto& session = runtime.sessions[session_index];
    const auto& existing = runtime.world.session_controls[session_index];
    if (existing.bound()) {
        if (session.own_avatar == ObjectHandle{}) {
            session.own_avatar = existing.actor;
            session.own_avatar_area = existing.area;
        }
        session.needs_pose_baseline = true;
        session.journal_snapshot_dirty = true;
        session.journal_snapshot_baseline = true;
        out_actor = existing.actor;
        out_area = existing.area;
        return true;
    }

    if (!runtime.entry_area.valid()) {
        diagnostic = "Simulation runtime has no entry area configured";
        return false;
    }

    auto* sim_area = find_sim_area(runtime.world, runtime.entry_area);
    if (!sim_area) {
        diagnostic = "Simulation entry area is no longer active";
        return false;
    }
    // Module activation prepares the entry area before the first join.
    // Binding a player may consume an existing surface but cannot build one.
    ensure_runtime_area_tables(runtime);

    auto& objects = nw::kernel::objects();
    auto* area_obj = objects.get<nw::Area>(sim_area->area_handle);
    if (area_obj && !area_obj->tiles.empty() && !runtime.area_nav[runtime.entry_area.slot].initialized) {
        diagnostic = "Entry area has no walkable navigation surface";
        return false;
    }
    nw::Creature* actor = nullptr;
    bool loaded_from_template = false;
    if (!runtime.player_template_resref.empty()) {
        actor = objects.load<nw::Creature>(runtime.player_template_resref);
        loaded_from_template = actor != nullptr;
    }
    if (!actor) {
        actor = objects.make<nw::Creature>();
    }
    if (!actor) {
        diagnostic = "Failed to allocate player-controlled actor";
        return false;
    }

    const ObjectHandle actor_handle = actor->handle();
    if (actor->inventory().pages() <= 0) {
        actor->inventory() = nw::Inventory{6, 10, 6, actor};
    }

    auto& components = objects.components();
    const glm::vec3 spawn_pos = finite_vec3(runtime.entry_position)
        ? runtime.entry_position
        : glm::vec3{0.0f};
    const float spawn_yaw = std::isfinite(runtime.entry_yaw) ? runtime.entry_yaw : 0.0f;
    components.set_area(actor_handle, sim_area->area_handle.id);
    components.set_position(actor_handle, spawn_pos);
    components.set_orientation(actor_handle, {std::cos(spawn_yaw), std::sin(spawn_yaw), 0.0f});

    if (!loaded_from_template) {
        if (auto* rt = nw::kernel::services().get_mut<nw::smalls::Runtime>()) {
            const std::string_view avatar_name = (session.role == SimSessionRole::dm) ? "DM" : "Player";
            constexpr std::array<std::pair<int32_t, int32_t>, 2> default_profiles{{{6, 4}, {0, 0}}};
            for (const auto& [race_id, class_id] : default_profiles) {
                const nw::smalls::ProfileBlueprintInitialization init{
                    .object = actor_handle,
                    .name = avatar_name,
                    .last_name = {},
                    .race = race_id,
                    .class_id = class_id,
                    .base_item = -1,
                };
                String init_err;
                if (rt->profile_initialize_blueprints(std::span{&init, 1}, init_err)) {
                    break;
                }
            }
            rt->profile_object_instantiated(actor_handle);
        }
    }
    if (auto* visual = components.get_or_create_visual(actor_handle)) {
        if (visual->appearance < 0) {
            visual->appearance = 0;
        }
    }
    auto* vitals = components.get_or_create_vitals(actor_handle);
    if (vitals && vitals->hp_max <= 0) {
        vitals->hp_max = 20;
        vitals->hp_current = 20;
    }
    if (session.role == SimSessionRole::dm) {
        components.set_movement_rate(actor_handle, sim_default_dm_walk_rate);
    }

    const SimActorSpawn spawn_req{
        .area = runtime.entry_area,
        .actor = actor_handle,
        .position = spawn_pos,
        .yaw = spawn_yaw,
    };
    uint32_t actor_index = sim_invalid_slot;
    Status spawn_status = Status::invalid_input;
    if (!spawn_sim_actors(runtime.world, std::span{&spawn_req, 1},
            std::span{&actor_index, 1}, std::span{&spawn_status, 1})
        || spawn_status != Status::ok) {
        objects.destroy(actor_handle);
        diagnostic = "Failed to spawn player-controlled actor into entry area";
        return false;
    }

    if (area_obj) {
        area_obj->creatures.push_back(actor);
    }
    bool placed = true;
    if (runtime.entry_area.slot < runtime.area_nav.size()
        && runtime.area_nav[runtime.entry_area.slot].initialized) {
        auto& entry_nav = runtime.area_nav[runtime.entry_area.slot];
        nw::nav::NavStatus nav_res = nw::nav::NavStatus::rejected;
        placed = register_area_nav_actors(*sim_area, entry_nav,
                     std::span{&actor_index, 1}, std::span{&nav_res, 1})
            && (nav_res == nav::NavStatus::ok || nav_res == nav::NavStatus::clamped);
        if (session.role == SimSessionRole::dm && actor_index < entry_nav.actor_walk_rates.size()) {
            entry_nav.actor_walk_rates[actor_index] = sim_default_dm_walk_rate;
        }
    }

    const SimSessionControlRequest bind_req{
        .session_index = session_index,
        .area = runtime.entry_area,
        .actor = actor_handle,
    };
    Status bind_status = Status::invalid_input;
    if (!placed || !bind_sim_sessions(runtime.world, std::span{&bind_req, 1}, std::span{&bind_status, 1})
        || bind_status != Status::ok) {
        if (runtime.entry_area.slot < runtime.area_nav.size()
            && runtime.area_nav[runtime.entry_area.slot].initialized) {
            release_area_nav_actors(*sim_area, runtime.area_nav[runtime.entry_area.slot],
                std::span{&actor_index, 1});
        }
        const SimActorDespawn despawn{.area = runtime.entry_area, .actor = actor_handle};
        Status despawn_status{};
        despawn_sim_actors(runtime.world, std::span{&despawn, 1}, std::span{&despawn_status, 1});
        if (area_obj) {
            std::erase(area_obj->creatures, actor);
        }
        objects.destroy(actor_handle);
        diagnostic = placed ? "Failed to bind session to spawned actor" : "No safe location near the entry point";
        return false;
    }

    session.owns_spawned_actor = true;
    session.own_avatar = actor_handle;
    session.own_avatar_area = runtime.entry_area;
    session.needs_pose_baseline = true;
    session.journal_snapshot_dirty = true;
    session.journal_snapshot_baseline = true;
    sim_area->spatial_dirty = true;
    const ObjectID area_id_raw = sim_area->area_handle.id;
    if (area_id_raw != object_invalid) {
        nw::reindex_area_spatials(components, std::span{&area_id_raw, 1});
    }

    std::array<gameplay::GameEvent, 2> join_events{};
    size_t join_event_count = 0;
    if (runtime.module_handle != ObjectHandle{}) {
        join_events[join_event_count++] = gameplay::GameEvent{
            .target = runtime.module_handle,
            .actor = actor_handle,
            .kind = gameplay::GameEventKind::module_client_enter,
        };
    }
    if (sim_area->area_handle != ObjectHandle{}) {
        join_events[join_event_count++] = gameplay::GameEvent{
            .target = sim_area->area_handle,
            .actor = actor_handle,
            .kind = gameplay::GameEventKind::area_enter,
        };
    }
    if (join_event_count > 0) {
        gameplay::enqueue_game_events(runtime.game_events, std::span{join_events.data(), join_event_count});
    }

    out_actor = actor_handle;
    out_area = runtime.entry_area;
    return true;
}

void release_sim_session_on_disconnect(SimRuntime& runtime, uint32_t session_index) noexcept
{
    if (!runtime.initialized || session_index >= runtime.sessions.size()) {
        return;
    }
    const bool owns_actor = runtime.sessions[session_index].owns_spawned_actor;
    const ObjectHandle own_avatar = runtime.sessions[session_index].own_avatar;
    const AreaInstanceId own_avatar_area = runtime.sessions[session_index].own_avatar_area;
    const SessionControlBinding binding = session_index < runtime.world.session_controls.size()
        ? runtime.world.session_controls[session_index]
        : SessionControlBinding{};

    const ObjectHandle avatar_to_cleanup = (own_avatar != ObjectHandle{}) ? own_avatar : binding.actor;

    if (binding.bound() || avatar_to_cleanup != ObjectHandle{}) {
        // Abort any active conversations and dispatch leave hooks while actors are still live.
        if (auto* rt = nw::kernel::services().get_mut<nw::smalls::Runtime>()) {
            try {
                SimExecutionScope scope{runtime.world};
                if (binding.bound()) { prune_session_conversations(runtime, *rt, binding.actor); }
                if (avatar_to_cleanup != ObjectHandle{} && avatar_to_cleanup != binding.actor) {
                    prune_session_conversations(runtime, *rt, avatar_to_cleanup);
                }

                if (avatar_to_cleanup != ObjectHandle{}) {
                    AreaSimState* leave_area = nullptr;
                    uint32_t leave_idx = sim_invalid_slot;
                    find_actor_in_sim_areas(runtime, avatar_to_cleanup,
                        own_avatar != ObjectHandle{} ? own_avatar_area : binding.area,
                        leave_area, leave_idx);

                    std::array<gameplay::GameEvent, 3> leave_events{};
                    size_t leave_count = 0;
                    const auto& loot = runtime.sessions[session_index].loot;
                    if (loot.chest.type == ObjectType::placeable) {
                        leave_events[leave_count++] = gameplay::GameEvent{
                            .target = loot.chest, .actor = loot.actor, .kind = gameplay::GameEventKind::placeable_closed};
                    }
                    if (leave_area && leave_area->area_handle != ObjectHandle{}) {
                        leave_events[leave_count++] = gameplay::GameEvent{
                            .target = leave_area->area_handle,
                            .actor = avatar_to_cleanup,
                            .kind = gameplay::GameEventKind::area_exit,
                        };
                    }
                    if (runtime.module_handle != ObjectHandle{}) {
                        leave_events[leave_count++] = gameplay::GameEvent{
                            .target = runtime.module_handle,
                            .actor = avatar_to_cleanup,
                            .kind = gameplay::GameEventKind::module_client_leave,
                        };
                    }
                    if (leave_count > 0) {
                        gameplay::ScopedJournalRuntimeBinding journal_scope{*rt, &runtime.journal, runtime.world.clock.current_tick};
                        std::vector<OwnedScriptCall> leave_calls;
                        append_game_events_to_script_batch(runtime, *rt,
                            std::span{leave_events.data(), leave_count}, leave_calls);
                        SimScriptTickStats leave_stats{};
                        execute_owned_script_batch(*rt, runtime.script_budget, leave_calls, leave_stats);
                    }
                }
            } catch (...) {
                // Disconnect cleanup is noexcept; swallow any unexpected host exception.
            }
        }
    }

    // ALWAYS despawn/destroy only own_avatar when owns_spawned_actor is true,
    // NEVER a possessed authored NPC.
    if (owns_actor && avatar_to_cleanup != ObjectHandle{}) {
        AreaSimState* avatar_area = nullptr;
        uint32_t avatar_idx = sim_invalid_slot;
        if (find_actor_in_sim_areas(runtime, avatar_to_cleanup, own_avatar_area, avatar_area, avatar_idx)) {
            const AreaInstanceId area_id = avatar_area->instance_id;
            if (area_id.slot < runtime.area_nav.size()
                && runtime.area_nav[area_id.slot].initialized
                && avatar_idx < avatar_area->actor_handles.size()
                && avatar_area->actor_handles[avatar_idx] == avatar_to_cleanup) {
                release_area_nav_actors(*avatar_area, runtime.area_nav[area_id.slot],
                    std::span{&avatar_idx, 1});
            }
            const SimActorDespawn despawn{.area = area_id, .actor = avatar_to_cleanup};
            Status despawn_status{};
            despawn_sim_actors(runtime.world, std::span{&despawn, 1}, std::span{&despawn_status, 1});
            avatar_area->spatial_dirty = true;

            auto& objects = nw::kernel::objects();
            if (auto* area_obj = objects.get<nw::Area>(avatar_area->area_handle)) {
                if (auto* cre = objects.get<nw::Creature>(avatar_to_cleanup)) {
                    std::erase(area_obj->creatures, cre);
                }
            }
            objects.destroy(avatar_to_cleanup);
            gameplay::clear_actor_journal(runtime.journal, avatar_to_cleanup);
        }
    }

    reset_sim_session_state(runtime, session_index);
}

bool transfer_sim_actors_between_areas(SimRuntime& runtime,
    std::span<const SimActorAreaTransfer> transfers,
    std::span<Status> out_status)
{
    if (!runtime.initialized || transfers.size() != out_status.size()) {
        return false;
    }
    std::fill(out_status.begin(), out_status.end(), Status::invalid_input);
    if (kernel::services().mode() != kernel::ServiceMode::game
        || runtime.world.service_generation != kernel::services().generation()) {
        std::fill(out_status.begin(), out_status.end(), Status::wrong_world);
        return true;
    }
    if (transfers.empty()) {
        return true;
    }

    ensure_runtime_area_tables(runtime);
    auto& objects = nw::kernel::objects();
    auto& components = objects.components();

    std::vector<ObjectID> dirty_spatial_area_ids;
    dirty_spatial_area_ids.reserve(transfers.size() * 2u);
    std::vector<gameplay::GameEvent> transition_events;
    transition_events.reserve(transfers.size() * 2u);
    std::vector<uint32_t> bound_sessions;

    const auto record_dirty_area = [&](ObjectID area_id) {
        if (area_id != object_invalid
            && std::find(dirty_spatial_area_ids.begin(), dirty_spatial_area_ids.end(), area_id)
                == dirty_spatial_area_ids.end()) {
            dirty_spatial_area_ids.push_back(area_id);
        }
    };

    for (size_t i = 0; i < transfers.size(); ++i) {
        const auto& req = transfers[i];
        if (req.actor == ObjectHandle{}
            || (req.actor.type != ObjectType::creature && req.actor.type != ObjectType::player)
            || !finite_vec3(req.position)
            || !std::isfinite(req.yaw)) {
            out_status[i] = Status::invalid_input;
            continue;
        }
        if (!objects.valid(req.actor)) {
            out_status[i] = Status::unknown_target;
            continue;
        }
        auto* target_area = find_sim_area(runtime.world, req.target_area);
        if (!target_area) {
            out_status[i] = Status::unknown_target;
            continue;
        }
        AreaSimState* src_area = nullptr;
        uint32_t src_idx = sim_invalid_slot;
        if (!find_actor_in_sim_areas(runtime, req.actor, AreaInstanceId{}, src_area, src_idx)) {
            out_status[i] = Status::unknown_target;
            continue;
        }

        if (src_area != target_area) {
            if (target_area->actor_index_by_handle.contains(req.actor.to_ull())) {
                out_status[i] = Status::duplicate_conflict;
                continue;
            }
            if (target_area->actor_handles.size() >= sim_max_actors_per_area) {
                out_status[i] = Status::capacity;
                continue;
            }
        }

        // Resolve before cancelling interactions, combat, routes or controls.
        // Ordered commits make earlier landings visible to later requests.
        if (!ensure_sim_areas_nav_initialized(runtime, std::span{&req.target_area, 1})) {
            out_status[i] = Status::unavailable;
            continue;
        }
        auto& target_nav = runtime.area_nav[req.target_area.slot];
        const bool was_dead = (src_area->poses[src_idx].flags & pose_flag_dead) != 0;
        AreaSafeLocation location{.position = req.position};
        if (target_nav.initialized) {
            refresh_area_actor_dimensions(*target_area, target_nav);
            const AreaLocationRequest query{req.actor, req.position, was_dead && !req.respawn, req.search_area};
            if (!find_safe_actor_locations(*target_area, target_nav, {&query, 1}, {&location, 1}, true)
                || !location.valid()) {
                out_status[i] = Status::rejected;
                continue;
            }
        } else if (const auto* map = objects.get<nw::Area>(target_area->area_handle); map && !map->tiles.empty()) {
            // Tileless simulation areas have no terrain contract. An authored
            // map without baked navigation cannot accept a safe jump.
            out_status[i] = Status::unavailable;
            continue;
        }
        const auto release_unused = create_scope_exit([&] {
            if (location.agent != sim_invalid_slot) {
                release_area_nav_locations(target_nav, {&location, 1});
            }
        });
        // No change to health until the destination and living radius are
        // admitted. The normal end-of-tick vitals pass clears the dead pose.
        if (req.respawn) {
            const auto* vitals = components.find_vitals(req.actor);
            if (!was_dead || !vitals || vitals->hp_current > 0
                || !set_creature_vitals(req.actor, vitals->hp_max, vitals->hp_max)) {
                out_status[i] = Status::rejected;
                continue;
            }
        }
        const auto destination = location.position;

        const uint16_t src_slot = src_area->instance_id.slot;
        if (src_slot < runtime.area_pending_doors.size()) {
            clear_pending_door_interact(runtime.area_pending_doors[src_slot], req.actor);
        }
        if (src_slot < runtime.area_pending_placeables.size()) {
            clear_pending_placeable_interact(runtime.area_pending_placeables[src_slot], req.actor);
        }

        const glm::vec3 orientation{std::cos(req.yaw), std::sin(req.yaw), 0.0f};

        // Same-area teleport.
        if (src_area == target_area) {
            const uint16_t slot = src_area->instance_id.slot;
            src_area->actions[src_idx] = gameplay::ActorActionState{.actor = req.actor};
            runtime.world.combat_scheduler.remove(req.actor);
            if (slot < runtime.area_nav.size() && runtime.area_nav[slot].initialized) {
                release_area_nav_actors(*src_area, runtime.area_nav[slot], std::span{&src_idx, 1});
            } else {
                src_area->routes[src_idx] = AreaRouteState{};
            }

            auto& pose = src_area->poses[src_idx];
            pose.position = destination;
            pose.yaw = req.yaw;
            pose.speed = 0.0f;
            pose.locomotion = locomotion_idle;
            pose.flags = static_cast<uint16_t>(pose.flags & ~pose_flag_moving);

            components.set_area(req.actor, src_area->area_handle.id);
            components.set_position(req.actor, destination);
            components.set_orientation(req.actor, orientation);
            components.set_velocity(req.actor, glm::vec3{0.0f});

            if (target_nav.initialized) {
                install_area_nav_actors(*src_area, target_nav, {&src_idx, 1}, {&location, 1});
            }
            mark_sim_actor_pose_dirty(*src_area, src_idx);
            src_area->spatial_dirty = true;
            record_dirty_area(src_area->area_handle.id);
            out_status[i] = Status::ok;
            continue;
        }

        const AreaInstanceId old_area_id = src_area->instance_id;
        const ObjectHandle old_area_handle = src_area->area_handle;
        bound_sessions.clear();
        for (uint32_t s = 0; s < runtime.world.session_controls.size() && s < runtime.sessions.size(); ++s) {
            const auto& binding = runtime.world.session_controls[s];
            if (binding.bound() && binding.actor == req.actor) {
                bound_sessions.push_back(s);
            }
        }

        if (auto* scripts = kernel::services().get_mut<smalls::Runtime>()) {
            SimExecutionScope execution{runtime.world};
            prune_session_conversations(runtime, *scripts, req.actor);
        }

        if (old_area_id.slot < runtime.area_nav.size() && runtime.area_nav[old_area_id.slot].initialized) {
            release_area_nav_actors(*src_area, runtime.area_nav[old_area_id.slot], std::span{&src_idx, 1});
        }

        const SimActorDespawn despawn_req{.area = old_area_id, .actor = req.actor};
        Status despawn_status = Status::invalid_input;
        if (!despawn_sim_actors(runtime.world, std::span{&despawn_req, 1}, std::span{&despawn_status, 1})
            || despawn_status != Status::ok) {
            out_status[i] = despawn_status;
            continue;
        }

        if (auto* cre = objects.get<nw::Creature>(req.actor)) {
            if (auto* old_area_obj = objects.get<nw::Area>(old_area_handle)) {
                std::erase(old_area_obj->creatures, cre);
            }
            if (auto* new_area_obj = objects.get<nw::Area>(target_area->area_handle)) {
                if (std::find(new_area_obj->creatures.begin(), new_area_obj->creatures.end(), cre)
                    == new_area_obj->creatures.end()) {
                    new_area_obj->creatures.push_back(cre);
                }
            }
        }

        components.set_area(req.actor, target_area->area_handle.id);
        components.set_position(req.actor, destination);
        components.set_orientation(req.actor, orientation);
        components.set_velocity(req.actor, glm::vec3{0.0f});

        const SimActorSpawn spawn_req{
            .area = req.target_area,
            .actor = req.actor,
            .position = destination,
            .yaw = req.yaw,
        };
        uint32_t new_idx = sim_invalid_slot;
        Status spawn_status = Status::invalid_input;
        if (!spawn_sim_actors(runtime.world, std::span{&spawn_req, 1},
                std::span{&new_idx, 1}, std::span{&spawn_status, 1})
            || spawn_status != Status::ok) {
            out_status[i] = spawn_status;
            continue;
        }

        if (was_dead && new_idx < target_area->poses.size()) {
            target_area->poses[new_idx].flags |= pose_flag_dead;
            mark_sim_actor_pose_dirty(*target_area, new_idx);
        }

        if (target_nav.initialized) {
            install_area_nav_actors(*target_area, target_nav, {&new_idx, 1}, {&location, 1});
            if (new_idx < target_nav.actor_walk_rates.size()) {
                for (const auto& sess : runtime.sessions) {
                    if (sess.role == SimSessionRole::dm && sess.own_avatar == req.actor) {
                        target_nav.actor_walk_rates[new_idx] = sim_default_dm_walk_rate;
                        break;
                    }
                }
            }
        }

        for (auto& sess : runtime.sessions) {
            if (sess.own_avatar == req.actor) {
                sess.own_avatar_area = req.target_area;
            }
        }

        const uint32_t doc_id = area_document_id_for_slot(runtime, req.target_area.slot);
        const glm::vec3 final_pos = target_area->poses[new_idx].position;
        for (const uint32_t s : bound_sessions) {
            runtime.world.session_controls[s] = SessionControlBinding{
                .actor = req.actor,
                .area = req.target_area,
                .actor_index = new_idx,
            };
            auto& sess = runtime.sessions[s];
            sess.needs_pose_baseline = true;
            sess.visible_actors.clear();
            sess.pose_keyframe_cursor = 0;
            sess.pose_overflow_cursor = 0;
            sess.has_coalesced_move_axis = false;
            sess.move_axis_hold_ticks = 0;
            push_peer_event(runtime, s, SimEventRow{
                                            .source = req.actor,
                                            .target = target_area->area_handle,
                                            .point = final_pos,
                                            .value0 = static_cast<int32_t>(req.target_area.slot),
                                            .value1 = static_cast<int32_t>(doc_id),
                                            .value2 = 0,
                                            .kind = SimEventKind::area_changed,
                                            .status = static_cast<uint8_t>(Status::ok),
                                            .flags = 0,
                                        });
        }

        src_area->spatial_dirty = true;
        target_area->spatial_dirty = true;
        record_dirty_area(old_area_handle.id);
        record_dirty_area(target_area->area_handle.id);

        if (old_area_handle != ObjectHandle{}) {
            transition_events.push_back(gameplay::GameEvent{
                .target = old_area_handle,
                .actor = req.actor,
                .kind = gameplay::GameEventKind::area_exit,
            });
        }
        if (target_area->area_handle != ObjectHandle{}) {
            transition_events.push_back(gameplay::GameEvent{
                .target = target_area->area_handle,
                .actor = req.actor,
                .kind = gameplay::GameEventKind::area_enter,
            });
        }
        out_status[i] = Status::ok;
    }

    if (!transition_events.empty()) {
        gameplay::enqueue_game_events(runtime.game_events, transition_events);
    }
    if (!dirty_spatial_area_ids.empty()) {
        nw::reindex_area_spatials(components, dirty_spatial_area_ids);
    }
    return true;
}

bool enqueue_sim_commands(SimRuntime& runtime, uint32_t session_index,
    std::span<const SimCommand> commands, std::span<Status> results,
    SimCommandAdmissionStats* out_stats)
{
    if (!runtime.initialized || commands.size() != results.size()) {
        return false;
    }
    std::fill(results.begin(), results.end(), Status::invalid_input);
    if (session_index >= runtime.sessions.size()
        || session_index >= runtime.world.session_controls.size()) {
        std::fill(results.begin(), results.end(), Status::forbidden);
        if (out_stats) {
            out_stats->rejected_unauthorized += commands.size();
        }
        return true;
    }

    auto& session = runtime.sessions[session_index];
    const auto& binding = runtime.world.session_controls[session_index];

    for (size_t i = 0; i < commands.size(); ++i) {
        const auto& cmd = commands[i];
        const uint8_t raw_kind = static_cast<uint8_t>(cmd.kind);

        if (is_dm_command_kind(cmd.kind) && session.role != SimSessionRole::dm) {
            results[i] = Status::forbidden;
            if (out_stats) { ++out_stats->rejected_unauthorized; }
            push_peer_rejection(runtime, session_index, cmd, Status::forbidden);
            continue;
        }

        if (runtime.world.clock.paused && cmd.kind != SimCommandKind::dm_set_paused) {
            results[i] = Status::rejected;
            if (out_stats) { ++out_stats->rejected_paused; }
            push_peer_rejection(runtime, session_index, cmd, Status::rejected);
            continue;
        }

        if (!binding.bound() || cmd.actor != binding.actor) {
            results[i] = Status::forbidden;
            if (out_stats) { ++out_stats->rejected_unauthorized; }
            push_peer_rejection(runtime, session_index, cmd, Status::forbidden);
            continue;
        }

        if (cmd.sequence == 0 || cmd.sequence <= session.last_sequence) {
            results[i] = Status::expired_sequence;
            if (out_stats) { ++out_stats->rejected_stale; }
            push_peer_rejection(runtime, session_index, cmd, Status::expired_sequence);
            continue;
        }

        if (!is_valid_command_kind(raw_kind) || !finite_vec3(cmd.point)) {
            results[i] = Status::invalid_input;
            if (out_stats) { ++out_stats->rejected_invalid; }
            push_peer_rejection(runtime, session_index, cmd, Status::invalid_input);
            continue;
        }

        // Character presentation is independent of movement and combat.
        if (cmd.kind == SimCommandKind::equipment_visibility) {
            gameplay::EquipmentVisibility change{binding.actor, cmd.target, cmd.param0, cmd.param1 == 1};
            if ((cmd.param1 == 0 || cmd.param1 == 1) && !cmd.flags) {
                gameplay::set_equipment_visibility({&change, 1});
            }
            if (!change.applied) {
                results[i] = Status::invalid_input;
                if (out_stats) { ++out_stats->rejected_invalid; }
                push_peer_rejection(runtime, session_index, cmd, Status::invalid_input);
                continue;
            }
            session.inventory_dirty = session.equipment_visual_dirty = true;
            session.last_sequence = cmd.sequence;
            results[i] = Status::ok;
            if (out_stats) { ++out_stats->admitted; }
            continue;
        }

        // Inventory reads must never interrupt an action. Resolve current
        // membership at publication so an intervening transfer cannot leak data.
        if (cmd.kind == SimCommandKind::inspect_item) {
            if (cmd.target.type != ObjectType::item || cmd.target.id == object_invalid
                || cmd.target.version == ObjectHandle::max_version || cmd.param0 < -2 || cmd.param0 >= 14
                || cmd.param1 <= 0 || cmd.flags) {
                results[i] = Status::invalid_input;
                if (out_stats) { ++out_stats->rejected_invalid; }
                push_peer_rejection(runtime, session_index, cmd, Status::invalid_input);
                continue;
            }
            session.inspection = cmd;
            session.inspection_dirty = true;
            session.last_sequence = cmd.sequence;
            results[i] = Status::ok;
            if (out_stats) { ++out_stats->admitted; }
            continue;
        }

        // A shortcut subscribes to an owned item's display. Like inspection,
        // membership is checked at publication and confers no permission to use it.
        if (cmd.kind == SimCommandKind::bind_quickslot) {
            if (cmd.param0 < 0 || size_t(cmd.param0) >= quickbar_capacity || cmd.param1 <= 0 || cmd.flags
                || (cmd.target != ObjectHandle{} && (cmd.target.type != ObjectType::item || cmd.target.id == object_invalid || cmd.target.version == ObjectHandle::max_version))) {
                results[i] = Status::invalid_input;
                if (out_stats) { ++out_stats->rejected_invalid; }
                push_peer_rejection(runtime, session_index, cmd, Status::invalid_input);
                continue;
            }
            session.quick_items[cmd.param0] = cmd.target;
            session.quickbar_request = cmd.param1;
            session.inventory_dirty = true;
            session.last_sequence = cmd.sequence;
            results[i] = Status::ok;
            if (out_stats) { ++out_stats->admitted; }
            continue;
        }

        // A page read cannot replace a queued action or interrupt an approach.
        if (cmd.kind == SimCommandKind::inventory_page) {
            const auto* actor = kernel::objects().get<Creature>(binding.actor);
            if (!actor || cmd.param0 < 0 || cmd.param0 > UINT8_MAX
                || cmd.param0 >= actor->inventory().pages() || cmd.target != ObjectHandle{}) {
                results[i] = Status::invalid_input;
                if (out_stats) { ++out_stats->rejected_invalid; }
                push_peer_rejection(runtime, session_index, cmd, Status::invalid_input);
                continue;
            }
            session.inventory_page = static_cast<uint8_t>(cmd.param0);
            session.inventory_dirty = true;
            session.last_sequence = cmd.sequence;
            results[i] = Status::ok;
            if (out_stats) { ++out_stats->admitted; }
            continue;
        }

        if (cmd.kind == SimCommandKind::dm_set_paused) {
            if (cmd.param0 != 0 && cmd.param0 != 1) {
                results[i] = Status::invalid_input;
                if (out_stats) { ++out_stats->rejected_invalid; }
                push_peer_rejection(runtime, session_index, cmd, Status::invalid_input);
                continue;
            }
            session.last_sequence = cmd.sequence;
            set_sim_clock_paused(runtime.world.clock, cmd.param0 != 0, 0);
            for (auto& sess : runtime.sessions) {
                sess.needs_pose_baseline = true;
            }
            results[i] = Status::ok;
            if (out_stats) { ++out_stats->admitted; }
            continue;
        }

        SimCommand admitted = cmd;
        admitted.session_index = session_index;
        admitted.area_slot = binding.area.slot;

        if (cmd.kind == SimCommandKind::move_axis) {
            // Latest-wins coalescing for held direct movement: never builds backlog.
            session.last_sequence = cmd.sequence;
            if (session.has_coalesced_move_axis && out_stats) {
                ++out_stats->coalesced_moves;
            }
            const bool nonzero = std::abs(admitted.point.x) > 1.0e-4f
                || std::abs(admitted.point.y) > 1.0e-4f
                || std::abs(admitted.point.z) > 1.0e-4f;
            session.coalesced_move_axis = admitted;
            session.has_coalesced_move_axis = nonzero;
            session.move_axis_hold_ticks = nonzero ? sim_move_axis_hold_ticks : 0u;
            results[i] = Status::ok;
            if (out_stats) { ++out_stats->admitted; }
            continue;
        }

        if (session.pending_commands.size() >= sim_peer_command_queue_limit) {
            results[i] = Status::capacity;
            if (out_stats) { ++out_stats->rejected_overflow; }
            push_peer_rejection(runtime, session_index, cmd, Status::capacity);
            continue;
        }

        session.last_sequence = cmd.sequence;
        session.pending_commands.push_back(admitted);
        results[i] = Status::ok;
        if (out_stats) { ++out_stats->admitted; }
    }

    return true;
}

void reset_sim_session_state(SimRuntime& runtime, uint32_t session_index) noexcept
{
    if (!runtime.initialized || session_index >= runtime.sessions.size()) {
        return;
    }
    auto& session = runtime.sessions[session_index];
    session.last_sequence = 0;
    session.pending_commands.clear();
    session.approaching_speaker = {};
    session.role = SimSessionRole::player;
    session.own_avatar = ObjectHandle{};
    session.own_avatar_area = AreaInstanceId{};
    session.has_coalesced_move_axis = false;
    session.move_axis_hold_ticks = 0;
    session.needs_pose_baseline = true;
    session.resync_required = false;
    session.owns_spawned_actor = false;
    session.inventory_sequence = 0;
    session.loot = {};
    session.visible_open_containers.clear();
    session.inventory_page = 0;
    session.quick_items = {};
    session.quickbar_request = 0;
    session.inventory_dirty = session.equipment_visual_dirty = false;
    session.journal_snapshot_dirty = false;
    session.journal_snapshot_baseline = true;
    session.pose_keyframe_cursor = 0;
    session.pose_overflow_cursor = 0;
    session.visible_actors.clear();
    session.pending_equipment_visuals.clear();
    session.pending_reliable_events.clear();
    session.pending_conversation_snapshots.clear();
    if (session_index < runtime.peer_events.size()) {
        runtime.peer_events[session_index].clear();
    }
    if (session_index < runtime.world.session_controls.size()) {
        runtime.world.session_controls[session_index] = SessionControlBinding{};
    }
}

bool step_sim_world(SimRuntime& runtime, SimTickStats& out_stats, SimTickTimings* out_timings)
{
    out_stats = {};
    if (out_timings) {
        *out_timings = {};
    }
    if (!runtime.initialized || runtime.world.clock.paused) {
        return false;
    }

    using SteadyClock = std::chrono::steady_clock;
    const auto now_if = [out_timings]() noexcept -> SteadyClock::time_point {
        return out_timings ? SteadyClock::now() : SteadyClock::time_point{};
    };
    const auto elapsed_ns = [](SteadyClock::time_point a, SteadyClock::time_point b) noexcept -> uint64_t {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count());
    };
    const auto tick_start = now_if();

    ensure_runtime_area_tables(runtime);
    SimExecutionScope scope{runtime.world};
    const auto meshes = [&](ObjectHandle area) -> gameplay::GroundMesh {
        const auto it = runtime.world.area_slot_by_handle.find(area.to_ull());
        if (it == runtime.world.area_slot_by_handle.end() || it->second >= runtime.area_nav.size()) { return {}; }
        return runtime.area_nav[it->second].ground_mesh();
    };
    const gameplay::ScopedGroundQuery::Lookup lookup{meshes};
    const gameplay::ScopedGroundQuery ground{lookup};

    const uint64_t tick = runtime.world.clock.current_tick;
    auto& rt = nw::kernel::runtime();
    gameplay::ScopedJournalRuntimeBinding journal_scope{rt, &runtime.journal, tick};
    out_stats.tick = tick;
    const float dt = 1.0f / static_cast<float>(runtime.world.clock.ticks_per_second);

    const size_t area_slots = runtime.world.areas.size();
    const auto refresh_dimensions = [&] {
        for (size_t slot = 0; slot < area_slots; ++slot) {
            auto& area = runtime.world.areas[slot];
            if (area.occupied) { refresh_area_actor_dimensions(area, runtime.area_nav[slot]); }
        }
    };
    refresh_dimensions();
    std::vector<std::vector<gameplay::ActorActionRequest>> per_area_actions(area_slots);
    std::vector<std::vector<AreaDirectMoveInput>> per_area_direct(area_slots);
    std::vector<std::vector<AreaDoorToggleRequest>> per_area_doors(area_slots);
    std::vector<ObjectHandle> stop_attack_actors;

    for (auto& ev_list : runtime.area_events) {
        ev_list.clear();
    }
    runtime.last_tick_trigger_crossings.clear();
    runtime.world.combat_scheduler.recent_attacks.clear();

    // S1a: Execute respawns and structural DM commands
    // before collecting dense per-area actor_index batches so swap-remove transfers
    // never invalidate actor indices for any session in S1b.
    const auto s1_start = now_if();
    size_t drained_total = 0;
    {
        struct QueuedJumpMeta {
            uint32_t session_index = UINT32_MAX;
            SimCommand cmd{};
        };
        std::vector<SimActorAreaTransfer> pending_jumps;
        std::vector<QueuedJumpMeta> pending_jump_meta;

        const auto flush_pending_jumps = [&]() {
            if (pending_jumps.empty()) {
                return;
            }
            std::vector<Status> statuses(pending_jumps.size(), Status::invalid_input);
            transfer_sim_actors_between_areas(runtime, pending_jumps, statuses);
            for (size_t k = 0; k < statuses.size(); ++k) {
                if (statuses[k] == Status::ok) {
                    const auto s = pending_jump_meta[k].session_index;
                    if (pending_jumps[k].actor == runtime.world.session_controls[s].actor) {
                        runtime.sessions[s].has_coalesced_move_axis = false;
                        runtime.sessions[s].move_axis_hold_ticks = 0;
                    }
                    ++out_stats.admission.admitted;
                } else {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, pending_jump_meta[k].session_index,
                        pending_jump_meta[k].cmd, statuses[k]);
                }
            }
            pending_jumps.clear();
            pending_jump_meta.clear();
        };

        const auto structural = [](const SimCommand& cmd) {
            return is_dm_command_kind(cmd.kind) || cmd.kind == SimCommandKind::respawn;
        };
        for (uint32_t s = 0; s < runtime.sessions.size() && drained_total < sim_tick_command_batch_limit; ++s) {
            auto& session = runtime.sessions[s];
            if (session.pending_commands.empty()) {
                continue;
            }
            if (!std::ranges::any_of(session.pending_commands, structural)) {
                continue;
            }

            bool requested_respawn = false;
            std::deque<SimCommand> remaining;
            while (!session.pending_commands.empty() && drained_total < sim_tick_command_batch_limit) {
                const SimCommand cmd = session.pending_commands.front();
                session.pending_commands.pop_front();
                if (!structural(cmd)) {
                    remaining.push_back(cmd);
                    continue;
                }
                ++drained_total;

                const auto& binding = runtime.world.session_controls[s];
                if (!binding.bound() || cmd.actor != binding.actor
                    || (is_dm_command_kind(cmd.kind) && session.role != SimSessionRole::dm)) {
                    ++out_stats.admission.rejected_unauthorized;
                    push_peer_rejection(runtime, s, cmd, Status::forbidden);
                    continue;
                }

                if (cmd.kind == SimCommandKind::respawn) {
                    const auto* area = find_sim_area(runtime.world, binding.area);
                    const auto* vitals = kernel::objects().components().find_vitals(cmd.actor);
                    if (requested_respawn || session.own_avatar != cmd.actor || cmd.target != ObjectHandle{}
                        || cmd.param0 != -1 || cmd.param1 != -1 || cmd.param2 != -1 || cmd.flags || cmd.point != glm::vec3{}
                        || !area || binding.actor_index >= area->poses.size()
                        || !(area->poses[binding.actor_index].flags & pose_flag_dead)
                        || !vitals || vitals->hp_current > 0 || vitals->hp_max <= 0) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::rejected);
                        continue;
                    }
                    requested_respawn = true;
                    const auto position = respawn_position(runtime, rt, cmd.actor);
                    if (!position) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::rejected);
                        continue;
                    }
                    pending_jumps.push_back({.actor = cmd.actor, .target_area = runtime.entry_area, .position = *position, .yaw = runtime.entry_yaw, .respawn = true});
                    pending_jump_meta.push_back({.session_index = s, .cmd = cmd});
                } else if (cmd.kind == SimCommandKind::dm_jump_area) {
                    if (cmd.param0 == -1 && !pending_jumps.empty()) {
                        flush_pending_jumps();
                    }
                    const auto cur_binding = runtime.world.session_controls[s];
                    const ObjectHandle subject = (cmd.target != ObjectHandle{}) ? cmd.target : cur_binding.actor;
                    AreaInstanceId target_area{};
                    if (cmd.param0 == -1) {
                        AreaSimState* cur_area = nullptr;
                        uint32_t cur_idx = sim_invalid_slot;
                        if (!find_actor_in_sim_areas(runtime, subject,
                                subject == cur_binding.actor ? cur_binding.area : AreaInstanceId{},
                                cur_area, cur_idx)) {
                            ++out_stats.admission.rejected_invalid;
                            push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                            continue;
                        }
                        target_area = cur_area->instance_id;
                    } else if (cmd.param0 >= 0
                        && static_cast<size_t>(cmd.param0) < runtime.world.areas.size()
                        && runtime.world.areas[static_cast<size_t>(cmd.param0)].occupied) {
                        target_area = runtime.world.areas[static_cast<size_t>(cmd.param0)].instance_id;
                    } else {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                        continue;
                    }
                    glm::vec3 jump_position = cmd.point;
                    if ((cmd.flags & sim_command_flag_auto_position) != 0u) {
                        if (const auto* dest_area = find_sim_area(runtime.world, target_area)) {
                            if (const auto* area_obj = nw::kernel::objects().get<nw::Area>(dest_area->area_handle);
                                area_obj && area_obj->width > 0 && area_obj->height > 0) {
                                jump_position = glm::vec3{
                                    static_cast<float>(area_obj->width) * 5.0f,
                                    static_cast<float>(area_obj->height) * 5.0f,
                                    0.0f,
                                };
                            }
                        }
                    }
                    const float yaw = (cmd.param1 == -1 || cmd.param1 == 0)
                        ? 0.0f
                        : static_cast<float>(cmd.param1) * 0.001f;
                    pending_jumps.push_back(SimActorAreaTransfer{
                        .actor = subject,
                        .target_area = target_area,
                        .position = jump_position,
                        .yaw = yaw,
                        .search_area = (cmd.flags & sim_command_flag_auto_position) != 0u,
                    });
                    pending_jump_meta.push_back(QueuedJumpMeta{.session_index = s, .cmd = cmd});
                } else if (cmd.kind == SimCommandKind::dm_possess) {
                    flush_pending_jumps();
                    const auto cur_binding = runtime.world.session_controls[s];
                    if (!cur_binding.bound()) {
                        ++out_stats.admission.rejected_unauthorized;
                        push_peer_rejection(runtime, s, cmd, Status::forbidden);
                        continue;
                    }
                    if (cmd.target == ObjectHandle{}) {
                        if (session.own_avatar == ObjectHandle{}) {
                            ++out_stats.admission.rejected_invalid;
                            push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                            continue;
                        }
                        AreaSimState* avatar_area = nullptr;
                        uint32_t avatar_idx = sim_invalid_slot;
                        if (!find_actor_in_sim_areas(runtime, session.own_avatar,
                                session.own_avatar_area, avatar_area, avatar_idx)) {
                            ++out_stats.admission.rejected_invalid;
                            push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                            continue;
                        }
                        bool controlled_by_other = false;
                        for (uint32_t other = 0; other < runtime.world.session_controls.size(); ++other) {
                            if (other != s && runtime.world.session_controls[other].bound()
                                && runtime.world.session_controls[other].actor == session.own_avatar) {
                                controlled_by_other = true;
                                break;
                            }
                        }
                        if (controlled_by_other) {
                            ++out_stats.admission.rejected_invalid;
                            push_peer_rejection(runtime, s, cmd, Status::duplicate_conflict);
                            continue;
                        }
                        const ObjectHandle prev_actor = cur_binding.actor;
                        const AreaInstanceId prev_area = cur_binding.area;
                        if (prev_actor != session.own_avatar) {
                            prune_session_conversations(runtime, rt, prev_actor);
                            session.pending_conversation_snapshots.clear();
                        }
                        runtime.world.session_controls[s] = SessionControlBinding{
                            .actor = session.own_avatar,
                            .area = avatar_area->instance_id,
                            .actor_index = avatar_idx,
                        };
                        session.own_avatar_area = avatar_area->instance_id;
                        session.has_coalesced_move_axis = false;
                        session.move_axis_hold_ticks = 0;
                        session.needs_pose_baseline = true;
                        session.journal_snapshot_dirty = true;
                        session.journal_snapshot_baseline = true;
                        if (avatar_area->instance_id != prev_area) {
                            session.visible_actors.clear();
                            session.pose_keyframe_cursor = 0;
                            session.pose_overflow_cursor = 0;
                            push_peer_event(runtime, s, SimEventRow{
                                                            .source = session.own_avatar,
                                                            .target = avatar_area->area_handle,
                                                            .point = avatar_area->poses[avatar_idx].position,
                                                            .value0 = static_cast<int32_t>(avatar_area->instance_id.slot),
                                                            .value1 = static_cast<int32_t>(area_document_id_for_slot(runtime, avatar_area->instance_id.slot)),
                                                            .value2 = 0,
                                                            .kind = SimEventKind::area_changed,
                                                            .status = static_cast<uint8_t>(Status::ok),
                                                            .flags = 0,
                                                        });
                        }
                        push_peer_event(runtime, s, SimEventRow{
                                                        .source = prev_actor,
                                                        .target = session.own_avatar,
                                                        .point = avatar_area->poses[avatar_idx].position,
                                                        .value0 = 0,
                                                        .value1 = 0,
                                                        .value2 = 0,
                                                        .kind = SimEventKind::control_changed,
                                                        .status = static_cast<uint8_t>(Status::ok),
                                                        .flags = 0,
                                                    });
                        ++out_stats.admission.admitted;
                    } else {
                        auto& objects = nw::kernel::objects();
                        if (cmd.target.type != ObjectType::creature || !objects.valid(cmd.target)) {
                            ++out_stats.admission.rejected_invalid;
                            push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                            continue;
                        }
                        auto* cur_area = find_sim_area(runtime.world, cur_binding.area);
                        if (!cur_area) {
                            ++out_stats.admission.rejected_invalid;
                            push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                            continue;
                        }
                        const auto it = cur_area->actor_index_by_handle.find(cmd.target.to_ull());
                        if (it == cur_area->actor_index_by_handle.end()) {
                            ++out_stats.admission.rejected_invalid;
                            push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                            continue;
                        }
                        bool controlled_by_other = false;
                        for (uint32_t other = 0; other < runtime.world.session_controls.size(); ++other) {
                            if (other != s && runtime.world.session_controls[other].bound()
                                && runtime.world.session_controls[other].actor == cmd.target) {
                                controlled_by_other = true;
                                break;
                            }
                        }
                        if (controlled_by_other) {
                            ++out_stats.admission.rejected_invalid;
                            push_peer_rejection(runtime, s, cmd, Status::duplicate_conflict);
                            continue;
                        }
                        if (session.own_avatar == ObjectHandle{}) {
                            session.own_avatar = cur_binding.actor;
                            session.own_avatar_area = cur_binding.area;
                        }
                        const ObjectHandle prev_actor = cur_binding.actor;
                        const uint32_t target_idx = it->second;
                        if (prev_actor != cmd.target) {
                            prune_session_conversations(runtime, rt, prev_actor);
                            session.pending_conversation_snapshots.clear();
                        }
                        runtime.world.session_controls[s] = SessionControlBinding{
                            .actor = cmd.target,
                            .area = cur_binding.area,
                            .actor_index = target_idx,
                        };
                        session.has_coalesced_move_axis = false;
                        session.move_axis_hold_ticks = 0;
                        session.needs_pose_baseline = true;
                        session.journal_snapshot_dirty = true;
                        session.journal_snapshot_baseline = true;
                        const bool possessed = (cmd.target != session.own_avatar);
                        push_peer_event(runtime, s, SimEventRow{
                                                        .source = prev_actor,
                                                        .target = cmd.target,
                                                        .point = cur_area->poses[target_idx].position,
                                                        .value0 = possessed ? 1 : 0,
                                                        .value1 = 0,
                                                        .value2 = 0,
                                                        .kind = SimEventKind::control_changed,
                                                        .status = static_cast<uint8_t>(Status::ok),
                                                        .flags = 0,
                                                    });
                        ++out_stats.admission.admitted;
                    }
                } else if (cmd.kind == SimCommandKind::dm_set_vitals) {
                    flush_pending_jumps();
                    auto& objects = nw::kernel::objects();
                    if (cmd.param0 < -1) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::invalid_input);
                        continue;
                    }
                    if (cmd.target == ObjectHandle{} || !objects.valid(cmd.target)) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                        continue;
                    }
                    AreaSimState* target_area = nullptr;
                    uint32_t target_idx = sim_invalid_slot;
                    if (!find_actor_in_sim_areas(runtime, cmd.target, binding.area, target_area, target_idx)) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                        continue;
                    }
                    auto* vitals = objects.components().get_or_create_vitals(cmd.target);
                    if (!vitals) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                        continue;
                    }
                    const int32_t hp_max = std::max<int32_t>(vitals->hp_max, 0);
                    const int32_t hp = cmd.param0 == -1 ? hp_max : std::clamp<int32_t>(cmd.param0, 0, hp_max);
                    if (cmd.target.type == ObjectType::creature && hp_max > 0) {
                        if (!set_creature_vitals(cmd.target, hp, hp_max)) {
                            ++out_stats.admission.rejected_invalid;
                            push_peer_rejection(runtime, s, cmd, Status::unavailable);
                            continue;
                        }
                    } else {
                        vitals->hp_current = hp;
                    }
                    mark_sim_actor_pose_dirty(*target_area, target_idx);
                    push_area_event(runtime.area_events[target_area->instance_id.slot], SimEventRow{
                                                                                            .source = cmd.actor,
                                                                                            .target = cmd.target,
                                                                                            .point = target_area->poses[target_idx].position,
                                                                                            .value0 = vitals->hp_current,
                                                                                            .value1 = vitals->hp_max,
                                                                                            .value2 = 0,
                                                                                            .kind = SimEventKind::vitals_changed,
                                                                                            .status = static_cast<uint8_t>(Status::ok),
                                                                                            .flags = 0,
                                                                                        });
                    ++out_stats.admission.admitted;
                }
            }
            while (!session.pending_commands.empty()) {
                remaining.push_back(session.pending_commands.front());
                session.pending_commands.pop_front();
            }
            session.pending_commands = std::move(remaining);
        }
        flush_pending_jumps();
    }

    // S1b: Drain bounded per-session gameplay commands into per-area plural batches.
    for (uint32_t s = 0; s < runtime.sessions.size() && drained_total < sim_tick_command_batch_limit; ++s) {
        auto& session = runtime.sessions[s];
        const auto& binding = runtime.world.session_controls[s];

        if (!binding.bound()) {
            session.pending_commands.clear();
            session.approaching_speaker = {};
            session.has_coalesced_move_axis = false;
            session.move_axis_hold_ticks = 0;
            continue;
        }
        auto* area = find_sim_area(runtime.world, binding.area);
        if (!area || binding.actor_index >= area->actor_handles.size()
            || area->actor_handles[binding.actor_index] != binding.actor) {
            session.pending_commands.clear();
            session.approaching_speaker = {};
            session.has_coalesced_move_axis = false;
            session.move_axis_hold_ticks = 0;
            continue;
        }

        const uint16_t slot = binding.area.slot;
        const uint32_t actor_idx = binding.actor_index;

        // Check both sides of the end-of-tick pose sync. A DM kill takes
        // effect immediately, and input queued with a revival is discarded.
        const auto* vitals = nw::kernel::objects().components().find_vitals(binding.actor);
        const bool dead = (area->poses[actor_idx].flags & pose_flag_dead) != 0 || (vitals && vitals->hp_current <= 0);
        if (dead) {
            session.has_coalesced_move_axis = false;
            session.move_axis_hold_ticks = 0;
            if (!(area->poses[actor_idx].flags & pose_flag_dead)) {
                per_area_actions[slot].push_back({.actor_index = actor_idx, .kind = gameplay::ActionKind::cancel});
            }
        }

        // If a discrete action arrived while only a stale held move_axis remains,
        // release the hold so the discrete command runs immediately.
        if (session.has_coalesced_move_axis && !session.pending_commands.empty()
            && session.move_axis_hold_ticks < sim_move_axis_hold_ticks) {
            session.has_coalesced_move_axis = false;
            session.move_axis_hold_ticks = 0;
        }

        auto& talk = session.approaching_speaker;
        if (talk.kind == SimCommandKind::start_conversation) {
            const bool interrupted = session.has_coalesced_move_axis || !session.pending_commands.empty()
                || area->actions[actor_idx].kind != gameplay::ActionKind::move_to;
            if (interrupted || dead || talk.actor != binding.actor || talk.area_slot != slot) {
                talk = {};
            }
        }
        if (session.has_coalesced_move_axis && session.move_axis_hold_ticks > 0u) {
            const auto& move_cmd = session.coalesced_move_axis;
            const float dm_walk_rate = (session.role == SimSessionRole::dm
                                           && binding.actor == session.own_avatar)
                ? sim_default_dm_walk_rate
                : -1.0f;
            per_area_direct[slot].push_back(AreaDirectMoveInput{
                .actor_index = actor_idx,
                .move_axis = {move_cmd.point.x, move_cmd.point.y},
                .turn_axis = move_cmd.point.z,
                .walk_rate = dm_walk_rate,
                .world_relative = (move_cmd.flags & sim_command_flag_world_move) != 0,
            });
            if (std::abs(move_cmd.point.x) > 1e-4f || std::abs(move_cmd.point.y) > 1e-4f) {
                clear_pending_door_interact(runtime.area_pending_doors[slot], binding.actor);
                clear_pending_placeable_interact(runtime.area_pending_placeables[slot], binding.actor);
            }
            --session.move_axis_hold_ticks;
            if (session.move_axis_hold_ticks == 0u) {
                session.has_coalesced_move_axis = false;
            }
            ++drained_total;
            ++out_stats.admission.admitted;
        }

        // Recheck the current speaker position once per tick. Only newly
        // received commands consume the command budget.
        bool approaching = talk.kind == SimCommandKind::start_conversation;
        while ((approaching || !session.pending_commands.empty()) && drained_total < sim_tick_command_batch_limit) {
            const bool resuming = approaching;
            approaching = false;
            const SimCommand cmd = resuming ? std::exchange(talk, SimCommand{}) : session.pending_commands.front();
            if (!resuming) {
                session.pending_commands.pop_front();
                ++drained_total;
                talk = {};
            }

            if (cmd.actor != binding.actor) {
                ++out_stats.admission.rejected_unauthorized;
                push_peer_rejection(runtime, s, cmd, Status::forbidden);
                continue;
            }
            if (dead) {
                ++out_stats.admission.rejected_invalid;
                push_peer_rejection(runtime, s, cmd, Status::rejected);
                continue;
            }

            if (!resuming && cmd.kind != SimCommandKind::interact_door) {
                clear_pending_door_interact(runtime.area_pending_doors[slot], cmd.actor);
            }
            if (!resuming && cmd.kind != SimCommandKind::interact_placeable) {
                clear_pending_placeable_interact(runtime.area_pending_placeables[slot], cmd.actor);
            }
            switch (cmd.kind) {
            case SimCommandKind::move_to:
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::move_to,
                    .destination = cmd.point,
                });
                break;
            case SimCommandKind::cancel_action:
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::cancel,
                });
                break;
            case SimCommandKind::pickup_item:
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::pickup,
                    .target = cmd.target,
                });
                break;
            case SimCommandKind::use_item:
                if (cmd.flags || cmd.target.type != ObjectType::item) {
                    push_peer_rejection(runtime, s, cmd, Status::rejected);
                    break;
                }
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx, .kind = gameplay::ActionKind::use_item, .target = cmd.target});
                break;
            case SimCommandKind::drop_item: {
                // A live drop must be representable before ownership changes.
                // The shared action still checks ownership and walkability.
                if ((cmd.flags & ~sim_command_flag_has_point) != 0 || cmd.param0 < -1 || cmd.param0 >= 18 || !has_ground_model(cmd.target)) {
                    push_peer_rejection(runtime, s, cmd, Status::rejected);
                    break;
                }
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::drop,
                    .target = cmd.target,
                    .destination = cmd.point,
                    .slot = cmd.param0,
                    .drop_at_point = (cmd.flags & sim_command_flag_has_point) != 0,
                });
                break;
            }
            case SimCommandKind::equip_item:
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::equip,
                    .target = cmd.target,
                    .slot = cmd.param0,
                });
                break;
            case SimCommandKind::unequip_item: {
                int32_t page = -1, row = -1, col = -1;
                unpack_sim_inventory_cell(cmd.param1, page, row, col);
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::unequip,
                    .target = cmd.target,
                    .slot = cmd.param0,
                    .inventory_cell = InventorySlot{page, row, col},
                });
                break;
            }
            case SimCommandKind::move_inventory: {
                int32_t page = -1, row = -1, col = -1;
                unpack_sim_inventory_cell(cmd.param1, page, row, col);
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::move_inventory,
                    .target = cmd.target,
                    .inventory_cell = InventorySlot{page, row, col},
                });
                break;
            }
            case SimCommandKind::attack_target: {
                // Client range parameters (param0/param1/param2) are ignored; attack reach
                // is resolved strictly server-side from the actor's weapon / combat policy.
                per_area_actions[slot].push_back(make_attack_request(actor_idx, binding.actor, cmd.target));
                break;
            }
            case SimCommandKind::stop_attack:
                stop_attack_actors.push_back(binding.actor);
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::cancel,
                });
                break;
            case SimCommandKind::use_ability: {
                gameplay::ActorActionRequest request;
                const auto status = resolve_ability_requests(binding.actor, actor_idx, {&cmd, 1}, {&request, 1});
                if (status != Status::ok) {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, status);
                    continue;
                }
                per_area_actions[slot].push_back(request);
                break;
            }
            case SimCommandKind::interact_door: {
                const auto& nav = runtime.area_nav[slot];
                if (!nav.initialized || nav.doors.empty()) {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                    continue;
                }
                uint32_t door_idx = sim_invalid_slot;
                if (cmd.target.type == ObjectType::door && cmd.target.id != object_invalid) {
                    for (uint32_t d = 0; d < nav.doors.size(); ++d) {
                        if (nav.doors[d].door == cmd.target) {
                            door_idx = d;
                            break;
                        }
                    }
                }
                if (door_idx == sim_invalid_slot
                    && cmd.param0 >= 0
                    && static_cast<size_t>(cmd.param0) < nav.doors.size()) {
                    door_idx = static_cast<uint32_t>(cmd.param0);
                }
                if (door_idx == sim_invalid_slot) {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                    continue;
                }
                const auto& door = nav.doors[door_idx];
                uint8_t side = 0u;
                if (cmd.param2 < 0) {
                    const glm::vec3 to_actor = area->poses[actor_idx].position - door.position;
                    const float facing = to_actor.x * door.normal.x + to_actor.y * door.normal.y;
                    side = (facing >= 0.0f) ? 0u : 1u;
                } else {
                    side = (cmd.param2 == 1) ? 1u : 0u;
                }
                nav::NavDoorState target_state = nav::NavDoorState::open1;
                if (cmd.param1 < 0) {
                    target_state = (door.state == nav::NavDoorState::closed)
                        ? (side == 0u ? nav::NavDoorState::open1 : nav::NavDoorState::open2)
                        : nav::NavDoorState::closed;
                } else if (cmd.param1 <= 2) {
                    target_state = static_cast<nav::NavDoorState>(cmd.param1);
                } else {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::invalid_input);
                    continue;
                }
                clear_pending_door_interact(runtime.area_pending_doors[slot], cmd.actor);
                const glm::vec3 approach = nearest_door_approach(door, nav, *area, actor_idx);
                if (within_door_interact_reach(door, area->poses[actor_idx].position, approach)) {
                    per_area_doors[slot].push_back(AreaDoorToggleRequest{
                        .door_index = door_idx,
                        .target_state = target_state,
                        .side = side,
                    });
                } else {
                    runtime.area_pending_doors[slot].push_back(SimPendingDoorInteract{
                        .actor = cmd.actor,
                        .door_index = door_idx,
                        .target_state = target_state,
                        .side = side,
                    });
                    per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                        .actor_index = actor_idx,
                        .kind = gameplay::ActionKind::move_to,
                        .target = cmd.target,
                        .destination = approach,
                    });
                }
                break;
            }
            case SimCommandKind::stack_item:
            case SimCommandKind::loot: {
                if (cmd.kind == SimCommandKind::loot && cmd.flags == uint8_t(LootOperation::open_remains)) {
                    const auto target = area->actor_index_by_handle.find(cmd.target.to_ull());
                    if (cmd.target.type != ObjectType::creature || target == area->actor_index_by_handle.end()
                        || !lootable_remains(area->poses[target->second].flags)) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                        continue;
                    }
                } else {
                    if (!apply_loot_commands(session.loot, cmd.actor, area->area_handle, area->poses[actor_idx].position, {&cmd, 1}, runtime.game_events, area)) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::rejected);
                        continue;
                    }
                    const auto op = static_cast<LootOperation>(cmd.flags);
                    session.inventory_dirty |= op == LootOperation::pack || (session.loot.dirty && (op == LootOperation::take || op == LootOperation::store || op == LootOperation::take_all));
                    break;
                }
                [[fallthrough]];
            }
            case SimCommandKind::interact_placeable: {
                auto& objects = nw::kernel::objects();
                const bool remains = cmd.kind == SimCommandKind::loot;
                const auto* plc_sp = (remains || objects.get<nw::Placeable>(cmd.target)) ? objects.components().find_spatial(cmd.target) : nullptr;
                if (!plc_sp || plc_sp->area != area->area_handle.id || !finite_vec3(plc_sp->position)) {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                    continue;
                }
                clear_pending_placeable_interact(runtime.area_pending_placeables[slot], cmd.actor);
                auto& nav = runtime.area_nav[slot];
                const glm::vec3 actor_pos = area->poses[actor_idx].position;
                const glm::vec3 approach = resolve_placeable_approach_position(nav, area->routes[actor_idx].surface, plc_sp->position, actor_pos);
                if (!nav.initialized
                    || within_placeable_interact_reach(
                        plc_sp->position, approach, actor_pos, sim_default_placeable_interact_reach)) {
                    const glm::vec3 to_plc = plc_sp->position - actor_pos;
                    if (to_plc.x * to_plc.x + to_plc.y * to_plc.y > 1e-6f) {
                        area->poses[actor_idx].yaw = std::atan2(to_plc.y, to_plc.x);
                        mark_sim_actor_pose_dirty(*area, actor_idx);
                    }
                    if (!remains) {
                        const gameplay::GameEvent used_ev{
                            .target = cmd.target,
                            .actor = cmd.actor,
                            .kind = gameplay::GameEventKind::placeable_used,
                        };
                        gameplay::enqueue_game_events(runtime.game_events, std::span{&used_ev, 1});
                    }
                    if (apply_loot_commands(session.loot, cmd.actor, area->area_handle, actor_pos, {&cmd, 1}, runtime.game_events, area)) {
                        session.inventory_dirty = true;
                        per_area_actions[slot].push_back({.actor_index = actor_idx, .kind = gameplay::ActionKind::cancel});
                    }
                } else {
                    runtime.area_pending_placeables[slot].push_back(SimPendingPlaceableInteract{
                        .actor = cmd.actor,
                        .placeable = cmd.target,
                        .session_index = s,
                        .approach_position = approach,
                    });
                    per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                        .actor_index = actor_idx,
                        .kind = gameplay::ActionKind::move_to,
                        .target = cmd.target,
                        .destination = approach,
                    });
                }
                break;
            }
            case SimCommandKind::start_conversation: {
                const auto& object_store = nw::kernel::objects();
                const auto* target = object_store.components().find_spatial(cmd.target);
                const auto* health = object_store.components().find_vitals(cmd.target);
                const auto busy = std::ranges::find(runtime.conversations.active, cmd.target,
                    &gameplay::ActiveConversation::speaker);
                const bool observing = busy != runtime.conversations.active.end();
                if (cmd.target == cmd.actor || !object_store.valid(cmd.target) || !target
                    || target->area != area->area_handle.id || !finite_vec3(target->position)
                    || (health && health->hp_current <= 0) || (observing && busy->private_conversation)) {
                    if (resuming) {
                        per_area_actions[slot].push_back({.actor_index = actor_idx, .kind = gameplay::ActionKind::cancel});
                    }
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                    continue;
                }
                auto& pose = area->poses[actor_idx];
                const auto delta = target->position - pose.position;
                const float reach = observing ? gameplay::conversation_observer_range : sim_default_conversation_reach;
                if (glm::dot(delta, delta) > reach * reach) {
                    const auto& action = area->actions[actor_idx];
                    if (!runtime.area_nav[slot].initialized
                        || (resuming && action.phase != gameplay::ActionPhase::moving)) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::rejected);
                        continue;
                    }
                    talk = cmd;
                    if (!resuming || horizontal_dist_sq(action.destination, target->position) > 0.25f) {
                        per_area_actions[slot].push_back({.actor_index = actor_idx, .kind = gameplay::ActionKind::move_to, .target = cmd.target, .destination = target->position});
                    }
                    continue;
                }
                per_area_actions[slot].push_back({.actor_index = actor_idx, .kind = gameplay::ActionKind::cancel});
                if (delta.x * delta.x + delta.y * delta.y > 1e-6f) {
                    pose.yaw = std::atan2(delta.y, delta.x);
                    nw::kernel::objects().components().set_orientation(cmd.actor,
                        {std::cos(pose.yaw), std::sin(pose.yaw), 0.0f});
                    mark_sim_actor_pose_dirty(*area, actor_idx);
                }
                // Talking to an occupied speaker subscribes to the current turn.
                // Never replay the speaker hook, greeting or quest side effects.
                if (observing) {
                    const gameplay::ConversationStartRequest join{.listener = cmd.actor, .speaker = cmd.target};
                    gameplay::ConversationView observed;
                    gameplay::observe_conversations(runtime.conversations, {&join, 1}, {&observed, 1});
                    if (observed.status != gameplay::ConversationStatus::active) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::rejected);
                        continue;
                    }
                    stage_session_conversation_snapshot(runtime.sessions[s],
                        make_conversation_snapshot(runtime.world.incarnation, tick, observed));
                    break;
                }
                bool has_conv_script = false;
                if (cmd.target.type == ObjectType::creature) {
                    Resref on_conv{};
                    rt.profile_object_scripts(nw::smalls::ObjectScriptSlot::creature_on_conversation,
                        std::span{&cmd.target, 1}, std::span{&on_conv, 1});
                    if (!on_conv.empty()) {
                        has_conv_script = true;
                        const gameplay::GameEvent conv_ev{
                            .target = cmd.target,
                            .actor = cmd.actor,
                            .kind = gameplay::GameEventKind::creature_conversation,
                        };
                        gameplay::enqueue_game_events(runtime.game_events, std::span{&conv_ev, 1});
                    }
                }
                const gameplay::ConversationStartRequest req{
                    .listener = cmd.actor,
                    .speaker = cmd.target,
                };
                gameplay::ConversationView view{};
                std::vector<gameplay::ConversationJournalEvent> journal_evs;
                gameplay::start_conversations(runtime.conversations, rt, &runtime.journal, tick,
                    std::span{&req, 1}, std::span{&view, 1}, &journal_evs);

                if (view.status == gameplay::ConversationStatus::active || view.status == gameplay::ConversationStatus::ended) {
                    face_conversation_speakers(runtime, *area, {&req, 1});
                }
                if (view.status == gameplay::ConversationStatus::active) {
                    push_peer_event(runtime, s, SimEventRow{
                                                    .source = cmd.actor,
                                                    .target = cmd.target,
                                                    .value0 = static_cast<int32_t>(view.entry_node_index),
                                                    .value1 = static_cast<int32_t>(view.replies.size()),
                                                    .value2 = 0,
                                                    .kind = SimEventKind::conversation_started,
                                                    .status = static_cast<uint8_t>(Status::ok),
                                                });
                    stage_session_conversation_snapshot(runtime.sessions[s],
                        make_conversation_snapshot(runtime.world.incarnation, tick, view));
                } else if (view.status == gameplay::ConversationStatus::ended) {
                    push_peer_event(runtime, s, SimEventRow{
                                                    .source = cmd.actor,
                                                    .target = cmd.target,
                                                    .value0 = 0,
                                                    .value1 = static_cast<int32_t>(view.entry_node_index),
                                                    .value2 = 0,
                                                    .kind = SimEventKind::conversation_ended,
                                                    .status = static_cast<uint8_t>(Status::ok),
                                                });
                    stage_session_conversation_snapshot(runtime.sessions[s],
                        make_conversation_snapshot(runtime.world.incarnation, tick, view));
                } else if (!(view.status == gameplay::ConversationStatus::missing_dialog && has_conv_script)) {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::rejected);
                    continue;
                }
                for (const auto& je : journal_evs) {
                    push_peer_event(runtime, s, SimEventRow{
                                                    .source = je.actor,
                                                    .target = cmd.target,
                                                    .value0 = static_cast<int32_t>(je.entry_id),
                                                    .value1 = je.completed ? 1 : 0,
                                                    .value2 = static_cast<int32_t>(je.xp_awarded),
                                                    .kind = SimEventKind::journal_updated,
                                                    .status = static_cast<uint8_t>(Status::ok),
                                                });
                }
                break;
            }
            case SimCommandKind::select_conversation_reply: {
                if (cmd.param0 < 0 || static_cast<size_t>(cmd.param0) >= sim_conversation_reply_limit) {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::invalid_input);
                    continue;
                }
                const gameplay::ConversationReplyRequest req{
                    .listener = cmd.actor,
                    .reply_index = static_cast<uint32_t>(cmd.param0),
                };
                gameplay::ConversationView view{};
                std::vector<gameplay::ConversationJournalEvent> journal_evs;
                // Selecting a terminal reply removes the turn. Only retain recipient values.
                std::vector<ObjectHandle> observers;
                const auto turn = std::ranges::find(runtime.conversations.active, cmd.actor, &gameplay::ActiveConversation::listener);
                if (turn != runtime.conversations.active.end()) { observers = turn->observers; }
                // Reply scripts may hand out and equip items outside the action queue.
                const auto* listener = kernel::objects().get<Creature>(cmd.actor);
                const auto before = listener ? listener->equipment.equip_version : 0;
                const auto carried = listener ? listener->inventory().items.size() : 0;
                gameplay::select_conversation_replies(runtime.conversations, rt, &runtime.journal, tick,
                    std::span{&req, 1}, std::span{&view, 1}, &journal_evs);
                listener = kernel::objects().get<Creature>(cmd.actor);
                session.equipment_visual_dirty |= listener && listener->equipment.equip_version != before;
                session.inventory_dirty |= session.equipment_visual_dirty || (listener && listener->inventory().items.size() != carried);

                if (view.status == gameplay::ConversationStatus::active) {
                    push_peer_event(runtime, s, SimEventRow{
                                                    .source = cmd.actor,
                                                    .target = view.speaker,
                                                    .value0 = static_cast<int32_t>(view.entry_node_index),
                                                    .value1 = static_cast<int32_t>(view.replies.size()),
                                                    .value2 = 0,
                                                    .kind = SimEventKind::conversation_advanced,
                                                    .status = static_cast<uint8_t>(Status::ok),
                                                });
                    publish_conversation_turn(runtime, s, view, observers, req.reply_index);
                } else if (view.status == gameplay::ConversationStatus::ended
                    || view.status == gameplay::ConversationStatus::aborted) {
                    push_peer_event(runtime, s, SimEventRow{
                                                    .source = cmd.actor,
                                                    .target = view.speaker,
                                                    .value0 = (view.status == gameplay::ConversationStatus::aborted) ? 1 : 0,
                                                    .value1 = static_cast<int32_t>(view.entry_node_index),
                                                    .value2 = 0,
                                                    .kind = SimEventKind::conversation_ended,
                                                    .status = static_cast<uint8_t>(Status::ok),
                                                });
                    publish_conversation_turn(runtime, s, view, observers, req.reply_index);
                } else {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::rejected);
                    continue;
                }
                for (const auto& je : journal_evs) {
                    push_peer_event(runtime, s, SimEventRow{
                                                    .source = je.actor,
                                                    .target = view.speaker,
                                                    .value0 = static_cast<int32_t>(je.entry_id),
                                                    .value1 = je.completed ? 1 : 0,
                                                    .value2 = static_cast<int32_t>(je.xp_awarded),
                                                    .kind = SimEventKind::journal_updated,
                                                    .status = static_cast<uint8_t>(Status::ok),
                                                });
                }
                break;
            }
            case SimCommandKind::abort_conversation: {
                // A stale leave-observation request cannot abort a controller.
                if (cmd.param0 == 1) {
                    const auto turn = std::ranges::find_if(runtime.conversations.active, [&](const auto& active) {
                        return std::ranges::find(active.observers, cmd.actor) != active.observers.end();
                    });
                    if (turn == runtime.conversations.active.end()) {
                        ++out_stats.admission.rejected_invalid;
                        push_peer_rejection(runtime, s, cmd, Status::rejected);
                        continue;
                    }
                    std::erase(turn->observers, cmd.actor);
                    const gameplay::ConversationExit exit{turn->conversation_id, cmd.actor, turn->speaker, true};
                    publish_conversation_exits(runtime, {&exit, 1});
                    break;
                }
                std::vector<gameplay::ConversationExit> exits;
                gameplay::ConversationStatus status{};
                gameplay::abort_conversations(runtime.conversations, rt, &runtime.journal, tick,
                    {&cmd.actor, 1}, {&status, 1}, &exits);
                if (status != gameplay::ConversationStatus::aborted) {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::rejected);
                    continue;
                }
                publish_conversation_exits(runtime, exits);
                break;
            }
            case SimCommandKind::move_axis:
            case SimCommandKind::dm_jump_area:
            case SimCommandKind::dm_set_paused:
            case SimCommandKind::dm_possess:
            case SimCommandKind::dm_set_vitals:
            case SimCommandKind::respawn:
            case SimCommandKind::equipment_visibility:
            case SimCommandKind::inventory_page:
            case SimCommandKind::inspect_item:
            case SimCommandKind::bind_quickslot:
            case SimCommandKind::none:
                break;
            }
            ++out_stats.admission.admitted;
        }
    }

    if (!stop_attack_actors.empty()) {
        auto stop_results = std::make_unique<bool[]>(stop_attack_actors.size());
        combat::stop_auto_attacks(runtime.world.combat_scheduler, stop_attack_actors,
            std::span<bool>{stop_results.get(), stop_attack_actors.size()});
    }
    if (out_timings) {
        out_timings->s1_admission_ns = elapsed_ns(s1_start, SteadyClock::now());
    }

    // S2..S5: Step every occupied area shard.
    auto& objects = nw::kernel::objects();
    auto& components = objects.components();
    std::vector<ObjectID> dirty_spatial_areas;
    struct MovedActorSpan {
        ObjectHandle area{};
        ObjectHandle actor{};
        glm::vec3 from{0.0f};
        glm::vec3 to{0.0f};
    };
    std::vector<MovedActorSpan> moved_actors;

    std::vector<gameplay::ActionMovement> action_movements;
    std::vector<gameplay::ActorActionResult> prepare_results;
    std::vector<gameplay::ActionMovementStatus> move_status;
    std::vector<glm::vec3> prev_positions;
    std::vector<gameplay::ActorActionResult> complete_results;

    for (size_t slot = 0; slot < area_slots; ++slot) {
        auto& area = runtime.world.areas[slot];
        if (!area.occupied) {
            continue;
        }
        ++out_stats.areas_stepped;
        auto& nav = runtime.area_nav[slot];
        auto& events = runtime.area_events[slot];
        const size_t actor_count = area.actor_handles.size();

        if (actor_count > 0 || !per_area_doors[slot].empty()) {
            // S2: Submit & prepare actor actions.
            const auto s2_start = now_if();
            if (!per_area_actions[slot].empty()) {
                prepare_results.assign(per_area_actions[slot].size(), gameplay::ActorActionResult{});
                for (const auto& request : per_area_actions[slot]) {
                    if (request.actor_index >= area.actions.size()) { continue; }
                    auto& state = area.actions[request.actor_index];
                    if (gameplay::item_action_pose(state) || state.phase == gameplay::ActionPhase::casting) { mark_sim_actor_pose_dirty(area, request.actor_index); }
                    if ((request.kind == gameplay::ActionKind::pickup || request.kind == gameplay::ActionKind::drop
                            || request.kind == gameplay::ActionKind::equip || request.kind == gameplay::ActionKind::use_item
                            || request.kind == gameplay::ActionKind::unequip)
                        && !state.pickup_ticks && !state.drink_ticks && !state.hand_timings[0].duration_ticks && !state.hand_timings[1].duration_ticks) {
                        gameplay::resolve_actor_animation_timings({&state, 1});
                    }
                }
                gameplay::submit_actor_actions(area.actions, per_area_actions[slot], prepare_results);
                out_stats.actions_submitted += per_area_actions[slot].size();
            }

            // Steering cancels the route. Cancel the pending placement too,
            // so a cleared route cannot be mistaken for arrival.
            for (const auto& direct : per_area_direct[slot]) {
                auto& action = area.actions[direct.actor_index];
                if (action.previous.kind != gameplay::ActionKind::cancel) {
                    if (action.previous.kind == gameplay::ActionKind::attack) { runtime.world.combat_scheduler.remove(action.actor); }
                    action.previous = {};
                }
                if ((action.kind == gameplay::ActionKind::use_ability && action.phase != gameplay::ActionPhase::finished)
                    || (action.kind == gameplay::ActionKind::drop && (action.phase == gameplay::ActionPhase::requested || action.phase == gameplay::ActionPhase::moving || action.phase == gameplay::ActionPhase::grabbing))
                    || (action.kind == gameplay::ActionKind::use_item && (action.phase == gameplay::ActionPhase::requested || action.phase == gameplay::ActionPhase::drinking))) {
                    if (gameplay::item_action_pose(action) || action.phase == gameplay::ActionPhase::casting) { mark_sim_actor_pose_dirty(area, direct.actor_index); }
                    action.phase = gameplay::ActionPhase::finished;
                    action.status = gameplay::ActionStatus::cancelled;
                }
            }
            action_movements.assign(actor_count, gameplay::ActionMovement{});
            prepare_results.assign(actor_count, gameplay::ActorActionResult{});
            if (actor_count > 0) {
                gameplay::prepare_actor_actions(area.area_handle, area.actions, action_movements, prepare_results);
            }
            if (out_timings) {
                out_timings->s2_action_prepare_ns += elapsed_ns(s2_start, SteadyClock::now());
            }

            // S3: Step batch area navigation (when nav is initialized for this area).
            const auto s3_start = now_if();
            move_status.assign(actor_count, gameplay::ActionMovementStatus::arrived);
            if (nav.initialized) {
                prev_positions.resize(actor_count);
                for (size_t i = 0; i < actor_count; ++i) {
                    prev_positions[i] = area.poses[i].position;
                }

                AreaNavigationStepStats nav_stats{};
                step_area_navigation(area, nav, action_movements, per_area_direct[slot],
                    per_area_doors[slot], dt, move_status, nav_stats);
                out_stats.nav.path_requests_run += nav_stats.path_requests_run;
                out_stats.nav.path_failures += nav_stats.path_failures;
                out_stats.nav.deferred_path_count += nav_stats.deferred_path_count;
                out_stats.nav.moved_actors += nav_stats.moved_actors;
                out_stats.nav.blocked_actors += nav_stats.blocked_actors;
                out_stats.nav.doors_opened += nav_stats.doors_opened;
                out_stats.nav.doors_closed += nav_stats.doors_closed;
                out_stats.nav.door_close_blocked += nav_stats.door_close_blocked;
                out_stats.nav.door_crossings += nav_stats.door_crossings;
                out_stats.nav.rebuilt_tile_count += nav_stats.rebuilt_tile_count;
                out_stats.nav.invalidated_routes += nav_stats.invalidated_routes;

                if (nav_stats.moved_actors > 0) {
                    for (size_t i = 0; i < actor_count; ++i) {
                        const glm::vec3 delta = area.poses[i].position - prev_positions[i];
                        if (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z > 1e-8f) {
                            moved_actors.push_back(MovedActorSpan{
                                .area = area.area_handle,
                                .actor = area.actor_handles[i],
                                .from = prev_positions[i],
                                .to = area.poses[i].position,
                            });
                        }
                    }
                }

                // Resolve pending approach-then-open door interactions once actors enter reach.
                auto& pending_doors = runtime.area_pending_doors[slot];
                if (!pending_doors.empty()) {
                    std::vector<AreaDoorToggleRequest> arrived_doors;
                    std::vector<SimPendingDoorInteract> still_pending;
                    still_pending.reserve(pending_doors.size());
                    for (const auto& entry : pending_doors) {
                        const auto it = area.actor_index_by_handle.find(entry.actor.to_ull());
                        if (it == area.actor_index_by_handle.end() || it->second >= actor_count
                            || entry.door_index >= nav.doors.size()) {
                            continue;
                        }
                        const uint32_t idx = it->second;
                        const auto& door = nav.doors[entry.door_index];
                        const auto approach = nearest_door_approach(door, nav, area, idx);
                        if (within_door_interact_reach(door, area.poses[idx].position, approach)) {
                            const glm::vec3 to_actor = area.poses[idx].position - door.position;
                            const float facing = to_actor.x * door.normal.x + to_actor.y * door.normal.y;
                            const uint8_t side = (facing >= 0.0f) ? 0u : 1u;
                            nav::NavDoorState desired = entry.target_state;
                            if (desired != nav::NavDoorState::closed) {
                                desired = (side == 0u) ? nav::NavDoorState::open1 : nav::NavDoorState::open2;
                            }
                            arrived_doors.push_back(AreaDoorToggleRequest{
                                .door_index = entry.door_index,
                                .target_state = desired,
                                .side = side,
                            });
                            if (idx < area.actions.size()) {
                                area.actions[idx].kind = gameplay::ActionKind::cancel;
                                area.actions[idx].phase = gameplay::ActionPhase::idle;
                            }
                            if (idx < area.routes.size()) {
                                area.routes[idx].flags = route_flag_none;
                                area.routes[idx].corner_count = 0;
                                area.routes[idx].active_corner = 0;
                            }
                            const glm::vec3 to_door = door.position - area.poses[idx].position;
                            if (to_door.x * to_door.x + to_door.y * to_door.y > 1e-6f) {
                                area.poses[idx].yaw = std::atan2(to_door.y, to_door.x);
                                area.poses[idx].speed = 0.0f;
                                area.poses[idx].locomotion = 0u;
                                area.poses[idx].flags = static_cast<uint16_t>(area.poses[idx].flags & ~pose_flag_moving);
                                mark_sim_actor_pose_dirty(area, idx);
                            }
                            continue;
                        }
                        const bool still_moving = (idx < area.actions.size()
                                                      && area.actions[idx].kind == gameplay::ActionKind::move_to)
                            && (idx >= move_status.size() || move_status[idx] != gameplay::ActionMovementStatus::failed);
                        if (still_moving) {
                            still_pending.push_back(entry);
                        }
                    }
                    pending_doors = std::move(still_pending);
                    if (!arrived_doors.empty()) {
                        std::vector<Status> toggle_results(arrived_doors.size(), Status::rejected);
                        AreaNavigationStepStats arrival_stats{};
                        apply_area_door_toggles(area, nav, arrived_doors, toggle_results, arrival_stats);
                        out_stats.nav.doors_opened += arrival_stats.doors_opened;
                        out_stats.nav.doors_closed += arrival_stats.doors_closed;
                        out_stats.nav.door_close_blocked += arrival_stats.door_close_blocked;
                        out_stats.nav.rebuilt_tile_count += arrival_stats.rebuilt_tile_count;
                        out_stats.nav.invalidated_routes += arrival_stats.invalidated_routes;
                    }
                }

                // Resolve pending approach-then-use placeable interactions once actors enter reach.
                auto& pending_placeables = runtime.area_pending_placeables[slot];
                if (!pending_placeables.empty()) {
                    std::vector<SimPendingPlaceableInteract> still_pending;
                    still_pending.reserve(pending_placeables.size());
                    for (const auto& entry : pending_placeables) {
                        const auto it = area.actor_index_by_handle.find(entry.actor.to_ull());
                        if (it == area.actor_index_by_handle.end() || it->second >= actor_count) {
                            continue;
                        }
                        const bool remains = entry.placeable.type == ObjectType::creature;
                        if (remains) {
                            const auto target = area.actor_index_by_handle.find(entry.placeable.to_ull());
                            if (target == area.actor_index_by_handle.end() || !lootable_remains(area.poses[target->second].flags)) { continue; }
                        }
                        const auto* plc_sp = objects.components().find_spatial(entry.placeable);
                        if (!plc_sp || plc_sp->area != area.area_handle.id || !finite_vec3(plc_sp->position)) {
                            continue;
                        }
                        const uint32_t idx = it->second;
                        if (within_placeable_interact_reach(
                                plc_sp->position, entry.approach_position, area.poses[idx].position,
                                sim_default_placeable_interact_reach)) {
                            if (idx < area.actions.size()) {
                                area.actions[idx].kind = gameplay::ActionKind::cancel;
                                area.actions[idx].phase = gameplay::ActionPhase::idle;
                            }
                            if (idx < area.routes.size()) {
                                area.routes[idx].flags = route_flag_none;
                                area.routes[idx].corner_count = 0;
                                area.routes[idx].active_corner = 0;
                            }
                            const glm::vec3 to_plc = plc_sp->position - area.poses[idx].position;
                            if (to_plc.x * to_plc.x + to_plc.y * to_plc.y > 1e-6f) {
                                area.poses[idx].yaw = std::atan2(to_plc.y, to_plc.x);
                                area.poses[idx].speed = 0.0f;
                                area.poses[idx].locomotion = 0u;
                                area.poses[idx].flags = static_cast<uint16_t>(area.poses[idx].flags & ~pose_flag_moving);
                                mark_sim_actor_pose_dirty(area, idx);
                            }
                            if (!remains) {
                                const gameplay::GameEvent used_ev{
                                    .target = entry.placeable,
                                    .actor = entry.actor,
                                    .kind = gameplay::GameEventKind::placeable_used,
                                };
                                gameplay::enqueue_game_events(runtime.game_events, std::span{&used_ev, 1});
                            }
                            const auto s = entry.session_index;
                            if (s < runtime.world.session_controls.size() && s < runtime.sessions.size()) {
                                const auto& control = runtime.world.session_controls[s];
                                if (!control.bound() || control.actor != entry.actor || control.area.slot != slot) { continue; }
                                auto& session = runtime.sessions[s];
                                SimCommand open{.actor = entry.actor, .target = entry.placeable, .kind = SimCommandKind::interact_placeable};
                                if (remains) {
                                    open.kind = SimCommandKind::loot;
                                    open.flags = uint8_t(LootOperation::open_remains);
                                }
                                session.inventory_dirty |= apply_loot_commands(session.loot, entry.actor, area.area_handle, area.poses[idx].position, {&open, 1}, runtime.game_events, &area);
                            }
                            continue;
                        }
                        const bool still_moving = (idx < area.actions.size()
                                                      && area.actions[idx].kind == gameplay::ActionKind::move_to)
                            && (idx >= move_status.size() || move_status[idx] != gameplay::ActionMovementStatus::failed);
                        if (still_moving) {
                            still_pending.push_back(entry);
                        }
                    }
                    pending_placeables = std::move(still_pending);
                }

                for (uint32_t d = 0; d < nav.doors.size(); ++d) {
                    if (nav.doors[d].transitioned_this_tick) {
                        push_area_event(events, SimEventRow{
                                                    .source = area.area_handle,
                                                    .target = nav.doors[d].door,
                                                    .point = nav.doors[d].position,
                                                    .value0 = static_cast<int32_t>(d),
                                                    .value1 = static_cast<int32_t>(nav.doors[d].state),
                                                    .value2 = static_cast<int32_t>(nav.doors[d].side),
                                                    .kind = SimEventKind::door_state_changed,
                                                    .status = static_cast<uint8_t>(Status::ok),
                                                    .flags = 0,
                                                });
                        if (nav.doors[d].door != ObjectHandle{}) {
                            const gameplay::GameEvent door_ev{
                                .target = nav.doors[d].door,
                                .actor = ObjectHandle{},
                                .kind = (nav.doors[d].state == nav::NavDoorState::closed)
                                    ? gameplay::GameEventKind::door_closed
                                    : gameplay::GameEventKind::door_open,
                            };
                            gameplay::enqueue_game_events(runtime.game_events, std::span{&door_ev, 1});
                        }
                    }
                }
            }
            if (out_timings) {
                out_timings->s3_navigation_ns += elapsed_ns(s3_start, SteadyClock::now());
            }
        }

        // S4: Reindex spatial bucket before trigger & action/ability completion so
        // trigger broadphase and AoE queries observe this tick's updated positions.
        if (area.area_handle.id != object_invalid) {
            const auto* bucket = components.spatial_index().find_area(area.area_handle.id);
            const bool bucket_stale = !bucket || bucket->dirty || bucket->needs_sync;
            if (area.spatial_dirty || bucket_stale) {
                dirty_spatial_areas.push_back(area.area_handle.id);
                area.spatial_dirty = false;
            }
        }
    }

    const auto s4_start = now_if();
    if (!dirty_spatial_areas.empty()) {
        out_stats.spatial_areas_reindexed = nw::reindex_area_spatials(components, dirty_spatial_areas);
    }
    if (out_timings) {
        out_timings->s4_spatial_reindex_ns = elapsed_ns(s4_start, SteadyClock::now());
    }

    // S4a: Movement reaction notifications via selected combat policy.
    if (!moved_actors.empty() && nw::combat::has_movement_reaction_policy()) {
        for (const auto& moved : moved_actors) {
            nw::combat::on_actor_moved(moved.area, moved.actor, moved.from, moved.to);
        }
    }

    // S4b: Evaluate area trigger polygons against updated sorted-X spatial buckets.
    const auto s4b_start = now_if();
    std::vector<OwnedScriptCall> pending_scripts;
    for (size_t slot = 0; slot < area_slots; ++slot) {
        auto& area = runtime.world.areas[slot];
        auto& trig_state = runtime.area_triggers[slot];
        if (!area.occupied || !trig_state.initialized || trig_state.instance_id != area.instance_id) {
            continue;
        }
        const size_t before_count = runtime.last_tick_trigger_crossings.size();
        AreaTriggerStepStats trig_stats{};
        step_area_triggers(area, trig_state, components.spatial_index(),
            runtime.last_tick_trigger_crossings, trig_stats);
        out_stats.triggers.triggers_tested += trig_stats.triggers_tested;
        out_stats.triggers.broadphase_candidates += trig_stats.broadphase_candidates;
        out_stats.triggers.point_tests += trig_stats.point_tests;
        out_stats.triggers.enters += trig_stats.enters;
        out_stats.triggers.exits += trig_stats.exits;

        for (size_t ci = before_count; ci < runtime.last_tick_trigger_crossings.size(); ++ci) {
            const auto& crossing = runtime.last_tick_trigger_crossings[ci];
            const auto& poly = trig_state.triggers[crossing.trigger_index];
            const bool is_enter = crossing.kind == SimTriggerCrossingKind::enter;
            StringView spec{};
            if (const auto ov = runtime.script_overrides.find(crossing.trigger.to_ull());
                ov != runtime.script_overrides.end()) {
                spec = is_enter ? StringView{ov->second.on_enter} : StringView{ov->second.on_exit};
            }
            if (spec.empty()) {
                spec = is_enter ? poly.on_enter.view() : poly.on_exit.view();
            }
            append_owned_script_call(pending_scripts, spec, runtime.default_script_entrypoint,
                crossing.trigger, crossing.actor, crossing.area,
                is_enter ? SimScriptKind::trigger_enter : SimScriptKind::trigger_exit);
        }
    }

    if (out_timings) {
        out_timings->s4b_triggers_ns = elapsed_ns(s4b_start, SteadyClock::now());
    }

    // S5: Complete actor actions per area (now that spatial index reflects current positions).
    const auto s5_start = now_if();
    for (size_t slot = 0; slot < area_slots; ++slot) {
        auto& area = runtime.world.areas[slot];
        if (!area.occupied || area.actor_handles.empty()) {
            continue;
        }
        auto& nav = runtime.area_nav[slot];
        auto& events = runtime.area_events[slot];
        const size_t actor_count = area.actor_handles.size();

        // Derive current ActionMovementStatus from route state after navigation step.
        move_status.assign(actor_count, gameplay::ActionMovementStatus::arrived);
        for (uint32_t i = 0; i < actor_count; ++i) {
            // Include the last sample that returns to idle after completion.
            if (gameplay::item_action_pose(area.actions[i])) { mark_sim_actor_pose_dirty(area, i); }
            const auto& route = area.routes[i];
            if ((route.flags & route_flag_active) != 0 && route.active_corner < route.corner_count) {
                move_status[i] = gameplay::ActionMovementStatus::moving;
            }
        }

        complete_results.assign(actor_count, gameplay::ActorActionResult{});
        if (!complete_area_actions(area, nav, move_status, complete_results, runtime.pickup_reach)) { return false; }

        for (size_t i = 0; i < actor_count; ++i) {
            const auto& res = complete_results[i];
            const auto& act = area.actions[i];
            if (res.status == gameplay::ActionStatus::none) {
                continue;
            }
            if (res.status != gameplay::ActionStatus::accepted) {
                ++out_stats.actions_completed;
            }

            if (act.kind == gameplay::ActionKind::use_item) {
                if (res.healed > 0) {
                    mark_sim_actor_pose_dirty(area, static_cast<uint32_t>(i));
                    push_area_event(events, {.source = act.actor, .point = area.poses[i].position, .value0 = res.healed, .kind = SimEventKind::item_used});
                } else if (res.status != gameplay::ActionStatus::accepted) {
                    for (uint32_t s = 0; s < runtime.world.session_controls.size(); ++s) {
                        if (runtime.world.session_controls[s].actor != act.actor) { continue; }
                        if (res.status == gameplay::ActionStatus::full_health) {
                            push_peer_event(runtime, s, {.source = act.actor, .kind = SimEventKind::item_used});
                        } else {
                            push_peer_rejection(runtime, s, {.actor = act.actor, .target = res.item, .kind = SimCommandKind::use_item}, Status::rejected);
                        }
                    }
                }
                continue;
            }
            // Only the requesting player needs feedback on a rejected item action.
            if (!res.changed && (res.status == gameplay::ActionStatus::rejected || res.status == gameplay::ActionStatus::invalid_input || res.status == gameplay::ActionStatus::profile_failed || res.status == gameplay::ActionStatus::movement_failed)
                && (act.kind == gameplay::ActionKind::equip || act.kind == gameplay::ActionKind::unequip
                    || act.kind == gameplay::ActionKind::move_inventory || act.kind == gameplay::ActionKind::drop)) {
                const auto kind = act.kind == gameplay::ActionKind::equip ? SimCommandKind::equip_item
                    : act.kind == gameplay::ActionKind::unequip           ? SimCommandKind::unequip_item
                    : act.kind == gameplay::ActionKind::drop              ? SimCommandKind::drop_item
                                                                          : SimCommandKind::move_inventory;
                for (uint32_t s = 0; s < runtime.world.session_controls.size(); ++s) {
                    if (runtime.world.session_controls[s].actor == act.actor) {
                        push_peer_rejection(runtime, s, {.actor = act.actor, .target = act.target, .kind = kind}, Status::rejected);
                        break;
                    }
                }
            }
            if (res.changed && (res.equipment_changed || act.kind == gameplay::ActionKind::move_inventory)) {
                const auto equipment_kind = act.kind == gameplay::ActionKind::drop ? gameplay::ActionKind::unequip : act.kind;
                push_area_event(events, SimEventRow{
                                            .source = area.actor_handles[i],
                                            .target = res.item,
                                            .point = area.poses[i].position,
                                            .value0 = static_cast<int32_t>(equipment_kind),
                                            .value1 = act.slot,
                                            .value2 = res.equipment_changed ? 1 : 0,
                                            .kind = SimEventKind::equipment_changed,
                                            .status = static_cast<uint8_t>(res.status),
                                            .flags = 0,
                                        });
                if (runtime.module_handle != ObjectHandle{}
                    && (equipment_kind == gameplay::ActionKind::equip || equipment_kind == gameplay::ActionKind::unequip)) {
                    const gameplay::GameEvent eq_ev{
                        .target = runtime.module_handle,
                        .actor = res.item,
                        .kind = (equipment_kind == gameplay::ActionKind::equip)
                            ? gameplay::GameEventKind::module_player_equip
                            : gameplay::GameEventKind::module_player_unequip,
                    };
                    gameplay::enqueue_game_events(runtime.game_events, std::span{&eq_ev, 1});
                }
            }
            if (act.kind == gameplay::ActionKind::pickup || act.kind == gameplay::ActionKind::drop) {
                if (res.changed) {
                    push_area_event(events, SimEventRow{
                                                .source = area.actor_handles[i],
                                                .target = res.item,
                                                .point = act.kind == gameplay::ActionKind::drop ? kernel::objects().components().find_spatial(res.item)->position : area.poses[i].position,
                                                .value0 = static_cast<int32_t>(act.kind),
                                                .value1 = static_cast<int32_t>(res.transfer_status),
                                                .value2 = 0,
                                                .kind = SimEventKind::item_transferred,
                                                .status = static_cast<uint8_t>(res.status),
                                                .flags = 0,
                                            });
                    if (runtime.module_handle != ObjectHandle{}) {
                        const gameplay::GameEvent item_ev{
                            .target = runtime.module_handle,
                            .actor = res.item,
                            .kind = (act.kind == gameplay::ActionKind::pickup)
                                ? gameplay::GameEventKind::module_item_acquire
                                : gameplay::GameEventKind::module_item_unacquire,
                        };
                        gameplay::enqueue_game_events(runtime.game_events, std::span{&item_ev, 1});
                    }
                }
            } else if (act.kind == gameplay::ActionKind::use_ability
                && res.status != gameplay::ActionStatus::accepted) {
                mark_sim_actor_pose_dirty(area, static_cast<uint32_t>(i));
                if (res.healed > 0) {
                    const auto target = area.actor_index_by_handle.find(act.target.to_ull());
                    const auto* hp = kernel::objects().components().find_vitals(act.target);
                    if (target != area.actor_index_by_handle.end() && hp) {
                        mark_sim_actor_pose_dirty(area, target->second);
                        push_area_event(events, SimEventRow{
                                                    .source = act.actor,
                                                    .target = act.target,
                                                    .point = act.destination,
                                                    .value0 = hp->hp_current,
                                                    .value1 = hp->hp_max,
                                                    .value2 = res.healed,
                                                    .kind = SimEventKind::vitals_changed,
                                                    .status = static_cast<uint8_t>(Status::ok),
                                                });
                    }
                }
                push_area_event(events, SimEventRow{
                                            .source = area.actor_handles[i],
                                            .target = act.target,
                                            .point = act.destination,
                                            .value0 = act.ability_domain,
                                            .value1 = act.ability_id,
                                            .value2 = static_cast<int32_t>(res.applied_effects),
                                            .kind = SimEventKind::ability_resolved,
                                            .status = static_cast<uint8_t>(res.status),
                                            .flags = static_cast<uint16_t>(std::min<uint32_t>(res.affected_count, UINT16_MAX)),
                                        });
            }
        }
    }

    if (out_timings) {
        out_timings->s5_action_complete_ns = elapsed_ns(s5_start, SteadyClock::now());
    }

    // S6: Advance & process EventSystem (fires scheduled combat swings and recurring effect ticks).
    const auto s6_start = now_if();
    const auto event_tick = nw::kernel::events().advance(1);
    nw::kernel::events().process();

    // Resolve arrivals before this tick's damage and death hooks. A released
    // projectile belongs to its original target even after its caster leaves.
    dispatch_delayed_commands(runtime, out_stats.scripts);
    for (const auto& hit : runtime.world.combat_scheduler.recent_ability_damage) {
        AreaSimState* area = nullptr;
        uint32_t index = sim_invalid_slot;
        if (!find_actor_in_sim_areas(runtime, hit.target, {}, area, index)) { continue; }
        mark_sim_actor_pose_dirty(*area, index);
        push_area_event(runtime.area_events[area->instance_id.slot], SimEventRow{
                                                                         .source = hit.caster,
                                                                         .target = hit.target,
                                                                         .point = area->poses[index].position,
                                                                         .value0 = hit.damage,
                                                                         .value1 = int(hit.lethal),
                                                                         .kind = SimEventKind::ability_damage,
                                                                     });
        const std::array hits{
            gameplay::GameEvent{.target = hit.target, .actor = hit.caster, .kind = gameplay::GameEventKind::creature_attacked},
            gameplay::GameEvent{.target = hit.target, .actor = hit.caster, .kind = gameplay::GameEventKind::creature_damaged}};
        gameplay::enqueue_game_events(runtime.game_events, hits);
    }
    runtime.world.combat_scheduler.recent_ability_damage.clear();

    // Publish combat attack events and queue attack/damage lifecycle hooks.
    for (const auto& atk : runtime.world.combat_scheduler.recent_attacks) {
        ++out_stats.attacks_resolved;
        if (atk.target.type == ObjectType::creature) {
            const gameplay::GameEvent attacked_ev{
                .target = atk.target,
                .actor = atk.attacker,
                .kind = gameplay::GameEventKind::creature_attacked,
            };
            gameplay::enqueue_game_events(runtime.game_events, std::span{&attacked_ev, 1});
            if (atk.damage_applied > 0) {
                const gameplay::GameEvent damaged_ev{
                    .target = atk.target,
                    .actor = atk.attacker,
                    .kind = gameplay::GameEventKind::creature_damaged,
                };
                gameplay::enqueue_game_events(runtime.game_events, std::span{&damaged_ev, 1});
            }
        } else if (atk.damage_applied > 0 && atk.target.type == ObjectType::door) {
            const gameplay::GameEvent damaged_ev{
                .target = atk.target,
                .actor = atk.attacker,
                .kind = gameplay::GameEventKind::door_damaged,
            };
            gameplay::enqueue_game_events(runtime.game_events, std::span{&damaged_ev, 1});
        } else if (atk.damage_applied > 0 && atk.target.type == ObjectType::placeable) {
            const gameplay::GameEvent damaged_ev{
                .target = atk.target,
                .actor = atk.attacker,
                .kind = gameplay::GameEventKind::placeable_damaged,
            };
            gameplay::enqueue_game_events(runtime.game_events, std::span{&damaged_ev, 1});
        }

        const auto* sp = components.find_spatial(atk.attacker);
        if (!sp || sp->area == object_invalid) {
            continue;
        }
        // Locate area slot owning sp->area.
        for (size_t slot = 0; slot < area_slots; ++slot) {
            auto& area = runtime.world.areas[slot];
            if (!area.occupied || area.area_handle.id != sp->area) {
                continue;
            }
            push_area_event(runtime.area_events[slot], SimEventRow{
                                                           .source = atk.attacker,
                                                           .target = atk.target,
                                                           .point = sp->position,
                                                           .value0 = atk.damage_applied,
                                                           .value1 = atk.attack_result,
                                                           .value2 = atk.killing_blow ? 1 : 0,
                                                           .kind = SimEventKind::attack_resolved,
                                                           .status = static_cast<uint8_t>(Status::ok),
                                                           .flags = static_cast<uint16_t>((atk.windup_ticks << 8) | atk.killing_blow),
                                                       });
            // Mark target pose dirty so next 20 Hz Lane A frame carries updated HP/dead flag.
            const auto it = area.actor_index_by_handle.find(atk.target.to_ull());
            if (it != area.actor_index_by_handle.end() && it->second < area.poses.size()) {
                mark_sim_actor_pose_dirty(area, it->second);
                const auto src = area.actor_index_by_handle.find(atk.attacker.to_ull());
                if (atk.windup_ticks && src != area.actor_index_by_handle.end()) {
                    area.announced_impacts[src->second] = 0;
                }
                if (src != area.actor_index_by_handle.end()
                    && area.actions[src->second].phase == gameplay::ActionPhase::attacking
                    && area.actions[src->second].target == atk.target) {
                    face_actor(area, src->second, it->second);
                }
            }
            break;
        }
    }

    // Sync dead flags from ObjectVitalsState and queue death lifecycle hooks before S6b.
    auto stop_controlled_actor = [&](ObjectHandle h) noexcept {
        bool controlled = false;
        for (size_t s = 0; s < runtime.world.session_controls.size() && s < runtime.sessions.size(); ++s) {
            const auto& binding = runtime.world.session_controls[s];
            if (!binding.bound() || binding.actor != h) { continue; }
            auto& session = runtime.sessions[s];
            session.approaching_speaker = {};
            session.has_coalesced_move_axis = false;
            session.move_axis_hold_ticks = 0;
            controlled = true;
        }
        return controlled;
    };
    for (size_t slot = 0; slot < area_slots; ++slot) {
        auto& area = runtime.world.areas[slot];
        if (!area.occupied) {
            continue;
        }
        bool any_deaths = false;
        std::vector<ObjectHandle> npc_deaths;
        for (uint32_t i = 0; i < area.actor_handles.size(); ++i) {
            const ObjectHandle actor_h = area.actor_handles[i];
            const auto* vitals = components.find_vitals(actor_h);
            // Publish only changes to a scheduled swing. After event processing
            // an expired, uncommitted windup is a cancellation, including an
            // aborted roll. Immediate reactions never consume the pending swing.
            const auto& action = area.actions[i];
            auto& announced = area.announced_impacts[i];
            if (announced || action.phase == gameplay::ActionPhase::attacking) {
                uint64_t impact = 0;
                if (action.phase == gameplay::ActionPhase::attacking && (!vitals || vitals->hp_current > 0)) {
                    const auto* row = runtime.world.combat_scheduler.find(actor_h);
                    if (row && !row->paused && row->windup_ticks && row->target == action.target && row->next_attack_tick > event_tick
                        && row->next_attack_tick - event_tick <= row->windup_ticks) {
                        impact = row->next_attack_tick;
                    }
                }
                if (impact != announced) {
                    announced = impact;
                    if (impact) {
                        const auto target = area.actor_index_by_handle.find(action.target.to_ull());
                        if (target != area.actor_index_by_handle.end()) { face_actor(area, i, target->second); }
                    }
                    mark_sim_actor_pose_dirty(area, i);
                    push_area_event(runtime.area_events[slot], SimEventRow{
                                                                   .source = actor_h,
                                                                   .target = impact ? action.target : ObjectHandle{},
                                                                   .value0 = impact ? static_cast<int32_t>(impact - event_tick) : 0,
                                                                   .kind = SimEventKind::attack_windup,
                                                               });
                }
            }
            if (!vitals) {
                continue;
            }
            const bool dead = vitals->hp_current <= 0;
            const bool was_dead = (area.poses[i].flags & pose_flag_dead) != 0;
            if (dead != was_dead) {
                if (dead) {
                    any_deaths = true;
                    // A movement reaction can kill an actor after navigation.
                    // Publish the stopped pose on that same tick.
                    auto& pose = area.poses[i];
                    pose.flags = static_cast<uint16_t>((pose.flags | pose_flag_dead) & ~pose_flag_moving);
                    pose.locomotion = locomotion_idle;
                    pose.speed = 0.0f;
                    components.set_velocity(actor_h, glm::vec3{0.0f});
                    cancel_area_routes(area, runtime.area_nav[slot], {&i, 1});
                    runtime.world.combat_scheduler.remove(actor_h);
                    clear_pending_door_interact(runtime.area_pending_doors[slot], actor_h);
                    clear_pending_placeable_interact(runtime.area_pending_placeables[slot], actor_h);
                    area.actions[i].previous = {};
                    area.actions[i].kind = gameplay::ActionKind::cancel;
                    area.actions[i].phase = gameplay::ActionPhase::idle;
                    area.actions[i].status = gameplay::ActionStatus::cancelled;
                    if (actor_h.type == ObjectType::creature) {
                        const gameplay::GameEvent death_ev{
                            .target = actor_h,
                            .actor = ObjectHandle{},
                            .kind = gameplay::GameEventKind::creature_death,
                        };
                        gameplay::enqueue_game_events(runtime.game_events, std::span{&death_ev, 1});
                    }
                    const bool controlled = stop_controlled_actor(actor_h);
                    if (!controlled && std::ranges::none_of(runtime.sessions, [&](const auto& peer) { return peer.own_avatar == actor_h; })) {
                        npc_deaths.push_back(actor_h);
                    }
                    if (controlled && runtime.module_handle != ObjectHandle{}) {
                        const gameplay::GameEvent pdeath_ev{
                            .target = runtime.module_handle,
                            .actor = actor_h,
                            .kind = gameplay::GameEventKind::module_player_death,
                        };
                        gameplay::enqueue_game_events(runtime.game_events, std::span{&pdeath_ev, 1});
                    }
                } else {
                    area.poses[i].flags = static_cast<uint16_t>(area.poses[i].flags & ~(pose_flag_dead | pose_remains_mask));
                }
                mark_sim_actor_pose_dirty(area, i);
            }
        }
        update_area_remains(area, npc_deaths, tick, static_cast<uint32_t>(runtime.world.clock.ticks_per_second));
        if (any_deaths) {
            auto& requests = per_area_actions[slot];
            collect_followup_attacks(runtime, area, requests);
            if (!requests.empty()) {
                prepare_results.resize(requests.size());
                gameplay::submit_actor_actions(area.actions, requests, prepare_results);
                out_stats.actions_submitted += requests.size();
            }
        }
    }

    for (size_t s = 0; s < runtime.sessions.size() && s < runtime.world.session_controls.size(); ++s) {
        auto& loot = runtime.sessions[s].loot;
        if (loot.chest == ObjectHandle{}) { continue; }
        const auto& control = runtime.world.session_controls[s];
        const auto* area = control.bound() ? find_sim_area(runtime.world, control.area) : nullptr;
        if (!area || control.actor != loot.actor || control.actor_index >= area->poses.size()
            || (area->poses[control.actor_index].flags & pose_flag_dead)
            || !can_loot(loot.chest, area->area_handle, area->poses[control.actor_index].position, area)) {
            close_loot(loot, runtime.game_events);
        }
    }
    prune_session_conversations(runtime, rt);
    if (out_timings) {
        out_timings->s6_events_combat_ns = elapsed_ns(s6_start, SteadyClock::now());
    }

    // S6b: Staggered module/area/creature/trigger heartbeats + queued lifecycle events.
    const auto s6b_start = now_if();
    const uint32_t hb_interval = runtime.script_budget.heartbeat_interval_ticks > 0
        ? runtime.script_budget.heartbeat_interval_ticks
        : sim_default_heartbeat_interval_ticks;
    const uint32_t hb_phase = static_cast<uint32_t>((hb_interval - (tick % hb_interval)) % hb_interval);

    if (runtime.module_handle != ObjectHandle{} && (tick % hb_interval) == 0) {
        StringView mod_hb{};
        if (const auto ov = runtime.script_overrides.find(runtime.module_handle.to_ull());
            ov != runtime.script_overrides.end()) {
            mod_hb = ov->second.on_heartbeat;
        }
        if (mod_hb.empty()) {
            if (const auto* mod_obj = objects.get<nw::Module>(runtime.module_handle)) {
                mod_hb = mod_obj->scripts.on_heartbeat.view();
            }
        }
        if (append_owned_script_call(pending_scripts, mod_hb, runtime.default_script_entrypoint,
                runtime.module_handle, ObjectHandle{}, AreaInstanceId{}, SimScriptKind::module_event)) {
            ++out_stats.heartbeats_scheduled;
        }
    }

    std::vector<ObjectHandle> propset_hb_actors;
    std::vector<AreaInstanceId> propset_hb_areas;
    std::vector<Resref> propset_hb_scripts;

    for (size_t slot = 0; slot < area_slots; ++slot) {
        auto& area = runtime.world.areas[slot];
        if (!area.occupied) {
            continue;
        }

        if (((tick + slot) % hb_interval) == 0) {
            StringView area_hb{};
            if (const auto ov = runtime.script_overrides.find(area.area_handle.to_ull());
                ov != runtime.script_overrides.end()) {
                area_hb = ov->second.on_heartbeat;
            }
            if (area_hb.empty()) {
                if (const auto* area_obj = objects.get<nw::Area>(area.area_handle)) {
                    area_hb = area_obj->scripts.on_heartbeat.view();
                }
            }
            if (append_owned_script_call(pending_scripts, area_hb, runtime.default_script_entrypoint,
                    area.area_handle, ObjectHandle{}, area.instance_id, SimScriptKind::area_heartbeat)) {
                ++out_stats.heartbeats_scheduled;
            }
        }

        // Stride by hb_interval so only actors due on this tick are visited: O(N / hb_interval).
        propset_hb_actors.clear();
        propset_hb_areas.clear();
        for (size_t a = hb_phase; a < area.actor_handles.size(); a += hb_interval) {
            const ObjectHandle actor = area.actor_handles[a];
            StringView cre_hb{};
            if (const auto ov = runtime.script_overrides.find(actor.to_ull());
                ov != runtime.script_overrides.end()) {
                cre_hb = ov->second.on_heartbeat;
            }
            if (!cre_hb.empty()) {
                if (append_owned_script_call(pending_scripts, cre_hb, runtime.default_script_entrypoint,
                        actor, ObjectHandle{}, area.instance_id, SimScriptKind::creature_heartbeat)) {
                    ++out_stats.heartbeats_scheduled;
                }
            } else {
                propset_hb_actors.push_back(actor);
                propset_hb_areas.push_back(area.instance_id);
            }
        }
        if (!propset_hb_actors.empty()) {
            propset_hb_scripts.resize(propset_hb_actors.size());
            rt.profile_creature_heartbeats(propset_hb_actors, propset_hb_scripts);
            for (size_t k = 0; k < propset_hb_actors.size(); ++k) {
                if (append_owned_script_call(pending_scripts, propset_hb_scripts[k].view(),
                        runtime.default_script_entrypoint, propset_hb_actors[k], ObjectHandle{},
                        propset_hb_areas[k], SimScriptKind::creature_heartbeat)) {
                    ++out_stats.heartbeats_scheduled;
                }
            }
        }

        const auto& trig_state = runtime.area_triggers[slot];
        if (trig_state.initialized && trig_state.instance_id == area.instance_id) {
            for (size_t ti = hb_phase; ti < trig_state.triggers.size(); ti += hb_interval) {
                const auto& poly = trig_state.triggers[ti];
                StringView trig_hb{};
                if (const auto ov = runtime.script_overrides.find(poly.trigger.to_ull());
                    ov != runtime.script_overrides.end()) {
                    trig_hb = ov->second.on_heartbeat;
                }
                if (trig_hb.empty()) {
                    trig_hb = poly.on_heartbeat.view();
                }
                if (append_owned_script_call(pending_scripts, trig_hb, runtime.default_script_entrypoint,
                        poly.trigger, ObjectHandle{}, area.instance_id, SimScriptKind::trigger_heartbeat)) {
                    ++out_stats.heartbeats_scheduled;
                }
            }
        }
    }

    std::vector<gameplay::GameEvent> drained_events;
    if (gameplay::drain_game_events(runtime.game_events, drained_events) > 0) {
        append_game_events_to_script_batch(runtime, rt, drained_events, pending_scripts);
    }

    if (!pending_scripts.empty()) {
        std::vector<SimScriptAttack> attacks;
        execute_owned_script_batch(rt, runtime.script_budget, pending_scripts, out_stats.scripts, &attacks);
        // A decision belongs to the script owner only. First accepted request wins.
        // Commit to the regular action table here so checkpoints include the approach.
        for (const auto& attack : attacks) {
            AreaSimState* area = nullptr;
            uint32_t index = sim_invalid_slot;
            if (attack.actor == attack.target || attack.actor.type != ObjectType::creature
                || !find_actor_in_sim_areas(runtime, attack.actor, attack.area, area, index)) {
                continue;
            }
            const auto phase = area->actions[index].phase;
            if ((phase != gameplay::ActionPhase::idle && phase != gameplay::ActionPhase::finished)
                || area->actions[index].previous.kind != gameplay::ActionKind::cancel) { continue; }
            const auto target = area->actor_index_by_handle.find(attack.target.to_ull());
            if (target == area->actor_index_by_handle.end()
                || ((area->poses[index].flags | area->poses[target->second].flags) & pose_flag_dead)
                || is_controlled(runtime.world, attack.actor)) {
                continue;
            }
            const auto request = make_attack_request(index, attack.actor, attack.target);
            gameplay::ActorActionResult result;
            gameplay::submit_actor_actions(area->actions, {&request, 1}, {&result, 1});
            out_stats.actions_submitted += result.status == gameplay::ActionStatus::accepted;
        }
    }
    // Scripted visuals can originate in actions, delayed commands or hooks.
    for (const auto& cue : runtime.world.visual_cues) {
        AreaSimState* area = nullptr;
        uint32_t index = sim_invalid_slot;
        const bool ground_target = cue.target.type == ObjectType::area;
        if (ground_target) {
            const auto it = runtime.world.area_slot_by_handle.find(cue.target.to_ull());
            if (it == runtime.world.area_slot_by_handle.end()) { continue; }
            area = &runtime.world.areas[it->second];
        } else if (!find_actor_in_sim_areas(runtime, cue.target, {}, area, index)) {
            continue;
        }
        auto& events = runtime.area_events[area->instance_id.slot];
        push_area_event(events, SimEventRow{
                                    .source = cue.source,
                                    .target = cue.target,
                                    .point = ground_target ? cue.destination : cue.origin,
                                    .value0 = cue.visual,
                                    .value1 = cue.flight_ticks,
                                    .kind = SimEventKind::visual_effect,
                                });
    }
    runtime.world.visual_cues.clear();
    sync_dirty_journals_to_sessions(runtime);
    if (out_timings) {
        out_timings->s6b_scripts_heartbeats_ns = elapsed_ns(s6b_start, SteadyClock::now());
    }

    // Publish size changes made by scripts this tick, including stationary actors.
    refresh_dimensions();

    // S7: Drain dirty propsets into Lane B events.
    const auto s7_start = now_if();

    if (auto* propsets = rt.propsets_.get()) {
        std::vector<smalls::PropsetDirtyEntry> dirty_propsets;
        out_stats.dirty_propsets_drained = propsets->drain_dirty_propsets(dirty_propsets);
        for (const auto& entry : dirty_propsets) {
            const auto* sp = components.find_spatial(entry.owner);
            if (!sp || sp->area == object_invalid) {
                continue;
            }
            for (size_t slot = 0; slot < area_slots; ++slot) {
                auto& area = runtime.world.areas[slot];
                if (!area.occupied || area.area_handle.id != sp->area) {
                    continue;
                }
                if (const auto it = area.actor_index_by_handle.find(entry.owner.to_ull());
                    it != area.actor_index_by_handle.end()) {
                    mark_sim_actor_pose_dirty(area, it->second);
                }
                push_area_event(runtime.area_events[slot], SimEventRow{
                                                               .source = entry.owner,
                                                               .target = area.area_handle,
                                                               .point = sp->position,
                                                               .value0 = entry.propset_type.value,
                                                               .value1 = static_cast<int32_t>(entry.dirty_bits & 0xFFFFFFFFULL),
                                                               .value2 = static_cast<int32_t>((entry.dirty_bits >> 32) & 0xFFFFFFFFULL),
                                                               .kind = SimEventKind::propset_dirty,
                                                               .status = static_cast<uint8_t>(Status::ok),
                                                               .flags = 0,
                                                           });
                break;
            }
        }
    }

    for (const auto& evs : runtime.area_events) {
        out_stats.events_emitted += evs.size();
    }
    if (out_timings) {
        out_timings->s7_vitals_propsets_ns = elapsed_ns(s7_start, SteadyClock::now());
    }

    // S8: Bounded incremental Smalls GC step at end of tick.
    const auto s8_start = now_if();
    out_stats.gc_pause_ns = step_sim_gc(rt, runtime.script_budget, runtime.gc_histogram);
    if (out_timings) {
        const auto tick_end = SteadyClock::now();
        out_timings->s8_gc_ns = elapsed_ns(s8_start, tick_end);
        out_timings->total_step_ns = elapsed_ns(tick_start, tick_end);
    }
    return true;
}

bool collect_sim_pose_frames(SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::span<SimPoseFrame> out_frames,
    std::span<uint8_t> out_has_frame,
    bool force_all)
{
    if (!runtime.initialized
        || session_indices.size() != out_frames.size()
        || session_indices.size() != out_has_frame.size()) {
        return false;
    }

    const uint64_t tick = runtime.world.clock.current_tick;
    const uint32_t stride = runtime.pose_publish_stride > 0
        ? runtime.pose_publish_stride
        : sim_pose_replication_stride;
    const bool on_cadence = force_all || (!runtime.world.clock.paused && (tick % stride == 0));
    const auto& components = nw::kernel::objects().components();
    const float aoi_r = runtime.aoi_radius > 0.0f ? runtime.aoi_radius : sim_default_aoi_radius;
    const float aoi_r2 = aoi_r * aoi_r;

    for (size_t i = 0; i < session_indices.size(); ++i) {
        out_has_frame[i] = 0;
        out_frames[i] = SimPoseFrame{};

        const uint32_t s = session_indices[i];
        if (s >= runtime.sessions.size() || s >= runtime.world.session_controls.size()) {
            continue;
        }
        auto& session = runtime.sessions[s];
        const auto& binding = runtime.world.session_controls[s];
        if (!binding.bound()) {
            continue;
        }
        if (!on_cadence && !session.needs_pose_baseline) {
            continue;
        }

        const auto* area = find_sim_area(runtime.world, binding.area);
        if (!area || binding.actor_index >= area->poses.size()) {
            continue;
        }

        const glm::vec3 viewer_pos = area->poses[binding.actor_index].position;
        const auto& viewer_action = area->actions[binding.actor_index];
        const auto attack_target = viewer_action.previous.kind == gameplay::ActionKind::attack
            ? viewer_action.previous.target
            : active_attack_target(viewer_action);
        const bool baseline = force_all || session.needs_pose_baseline;

        auto& frame = out_frames[i];
        frame.world = runtime.world.incarnation;
        frame.tick = tick;
        frame.area = area->area_handle;
        frame.flags = static_cast<uint8_t>((baseline ? sim_pose_frame_flag_baseline : 0u)
            | (runtime.world.clock.paused ? sim_pose_frame_flag_paused : 0u));

        const size_t area_actor_count = area->actor_handles.size();
        absl::flat_hash_set<uint64_t> next_visible;
        next_visible.reserve(area_actor_count);

        std::vector<size_t> priority_visible;
        priority_visible.reserve(std::min<size_t>(area_actor_count, sim_pose_frame_actor_limit));
        std::vector<size_t> stationary_visible;
        if (!baseline && runtime.pose_keyframe_slice > 0) {
            stationary_visible.reserve(area_actor_count);
        }

        const auto read_actor_vitals = [&](ObjectHandle h, int32_t& out_hp_cur, int32_t& out_hp_max) noexcept {
            out_hp_cur = 0;
            out_hp_max = 0;
            if (const auto* vitals = components.find_vitals(h)) {
                out_hp_cur = vitals->hp_current;
                out_hp_max = vitals->hp_max;
            }
        };

        const auto append_pose_row = [&](size_t actor_idx) {
            const auto& pose = area->poses[actor_idx];
            const ObjectHandle h = area->actor_handles[actor_idx];
            int32_t hp_cur = 0;
            int32_t hp_max = 0;
            read_actor_vitals(h, hp_cur, hp_max);
            const auto& action = area->actions[actor_idx];
            const bool attacking_viewer = active_attack_target(action) == binding.actor;
            const bool returning_to_guard = action.phase == gameplay::ActionPhase::finished && action.previous.in_guard;
            frame.actors.push_back(SimPoseWireRow{
                .actor = h,
                .position = pose.position,
                .yaw = pose.yaw,
                .speed = pose.speed,
                .locomotion = pose.locomotion,
                .pose_flags = static_cast<uint16_t>(pose.flags | (attacking_viewer ? sim_pose_flag_hostile : 0)
                    | (h == attack_target ? sim_pose_flag_attack_target : 0)),
                .action_kind = static_cast<uint8_t>(returning_to_guard ? gameplay::ActionKind::attack : action.kind),
                .action_phase = static_cast<uint8_t>(returning_to_guard ? gameplay::ActionPhase::attacking : action.phase),
                .item_pose = gameplay::item_action_pose(action),
                .hp_current = hp_cur,
                .hp_max = hp_max,
                .scale = area->dimensions[actor_idx].scale,
                .cast = action.phase == gameplay::ActionPhase::casting
                    ? SimCastPose{action.ability_id, action.elapsed_ticks, action.cast_ticks, static_cast<uint8_t>(action.ability_domain)}
                    : SimCastPose{},
            });
        };

        const auto stage_actor_entered = [&](size_t actor_idx) {
            if (baseline || session.resync_required) {
                return;
            }
            const auto& pose = area->poses[actor_idx];
            const ObjectHandle h = area->actor_handles[actor_idx];
            int32_t hp_cur = 0;
            int32_t hp_max = 0;
            read_actor_vitals(h, hp_cur, hp_max);
            stage_session_reliable_event(session, SimEventRow{
                                                      .source = h,
                                                      .target = area->area_handle,
                                                      .point = pose.position,
                                                      .value0 = hp_cur,
                                                      .value1 = hp_max,
                                                      .value2 = static_cast<int32_t>(pose.flags),
                                                      .kind = SimEventKind::actor_entered,
                                                      .status = static_cast<uint8_t>(Status::ok),
                                                      .flags = pose.locomotion,
                                                  });
        };

        // 1. Always guarantee inclusion of the session's own controlled actor FIRST,
        // regardless of storage index or area crowding (>256 actors).
        const size_t self_idx = binding.actor_index;
        {
            const ObjectHandle self_h = area->actor_handles[self_idx];
            const uint64_t self_key = self_h.to_ull();
            next_visible.insert(self_key);
            append_effect_visuals(frame.effect_visuals, self_h, self_h);
            frame.active_spells = project_active_spells(self_h);
            const bool self_newly_visible = !session.visible_actors.contains(self_key);
            const bool self_dirty = (area->poses[self_idx].flags & pose_flag_dirty) != 0;
            if (self_newly_visible) {
                stage_actor_entered(self_idx);
            }
            if (baseline || self_newly_visible || self_dirty) {
                append_pose_row(self_idx);
            } else if (runtime.pose_keyframe_slice > 0) {
                stationary_visible.push_back(self_idx);
            }
        }

        // 2. Build full AOI visibility membership across ALL area actors (decoupled
        // from single-packet sim_pose_frame_actor_limit = 256).
        for (size_t a = 0; a < area_actor_count; ++a) {
            if (a == self_idx) {
                continue;
            }
            const auto& pose = area->poses[a];
            const float dx = pose.position.x - viewer_pos.x;
            const float dy = pose.position.y - viewer_pos.y;
            if (dx * dx + dy * dy > aoi_r2) {
                continue;
            }
            const ObjectHandle h = area->actor_handles[a];
            const uint64_t key = h.to_ull();
            next_visible.insert(key);
            append_effect_visuals(frame.effect_visuals, h, h);

            const bool newly_visible = !session.visible_actors.contains(key);
            const bool dirty = (pose.flags & pose_flag_dirty) != 0;
            if (newly_visible) {
                stage_actor_entered(a);
            }
            const bool selection_changed = attack_target != session.published_attack_target
                && (h == attack_target || h == session.published_attack_target);
            if (baseline || newly_visible || dirty || selection_changed) {
                priority_visible.push_back(a);
            } else if (runtime.pose_keyframe_slice > 0) {
                stationary_visible.push_back(a);
            }
        }

        // 3. Fill up to sim_pose_frame_actor_limit (256) with priority actors,
        // using fair round-robin rotation when crowded areas exceed packet capacity.
        const size_t priority_slots = frame.actors.size() < sim_pose_frame_actor_limit
            ? (sim_pose_frame_actor_limit - frame.actors.size())
            : 0u;
        if (priority_visible.size() <= priority_slots) {
            for (const size_t actor_idx : priority_visible) {
                append_pose_row(actor_idx);
            }
        } else if (priority_slots > 0) {
            const size_t start = baseline
                ? 0u
                : (static_cast<size_t>(session.pose_overflow_cursor) % priority_visible.size());
            for (size_t k = 0; k < priority_slots; ++k) {
                append_pose_row(priority_visible[(start + k) % priority_visible.size()]);
            }
            session.pose_overflow_cursor = static_cast<uint32_t>((start + priority_slots) % priority_visible.size());
            if (baseline) {
                // Start subsequent keyframe rotation directly on actors that overflowed the
                // initial 256-row baseline packet so crowded stationary actors converge promptly.
                session.pose_keyframe_cursor = static_cast<uint32_t>(priority_slots);
            }
        }

        // 4. Bounded periodic round-robin keyframe refresh for stationary visible actors:
        // guarantees eventual convergence even if a final movement RNSP frame is lost
        // or a crowded baseline exceeded 256 actors.
        if (!baseline && !stationary_visible.empty() && runtime.pose_keyframe_slice > 0
            && frame.actors.size() < sim_pose_frame_actor_limit) {
            const size_t start = static_cast<size_t>(session.pose_keyframe_cursor) % stationary_visible.size();
            const size_t remaining_slots = sim_pose_frame_actor_limit - frame.actors.size();
            const size_t budget = std::min({static_cast<size_t>(runtime.pose_keyframe_slice),
                stationary_visible.size(), remaining_slots});
            for (size_t k = 0; k < budget; ++k) {
                const size_t actor_idx = stationary_visible[(start + k) % stationary_visible.size()];
                append_pose_row(actor_idx);
            }
            session.pose_keyframe_cursor = static_cast<uint32_t>((start + budget) % stationary_visible.size());
        }

        // 5. Emit explicit removals for ALL actors that left this session's AOI or despawned:
        // reliable Lane B receives every removal (never capped at 256), while Lane A RNSP
        // carries up to sim_pose_frame_removed_limit (256) rows per wire packet.
        std::vector<ObjectHandle> all_removed;
        for (const uint64_t prev_key : session.visible_actors) {
            if (!next_visible.contains(prev_key)) {
                all_removed.push_back(ObjectHandle::from_ull(prev_key));
            }
        }
        std::sort(all_removed.begin(), all_removed.end(),
            [](ObjectHandle a, ObjectHandle b) noexcept { return a.to_ull() < b.to_ull(); });
        const size_t lane_a_removed = std::min<size_t>(all_removed.size(), sim_pose_frame_removed_limit);
        frame.removed.assign(all_removed.begin(), all_removed.begin() + static_cast<std::ptrdiff_t>(lane_a_removed));
        if (!session.resync_required) {
            for (const ObjectHandle removed_actor : all_removed) {
                if (!stage_session_reliable_event(session, SimEventRow{
                                                               .source = removed_actor,
                                                               .target = area->area_handle,
                                                               .point = glm::vec3{0.0f},
                                                               .value0 = 0,
                                                               .value1 = 0,
                                                               .value2 = 0,
                                                               .kind = SimEventKind::actor_left,
                                                               .status = static_cast<uint8_t>(Status::ok),
                                                               .flags = 0,
                                                           })) {
                    break;
                }
            }
        }

        // Classify only published rows. Factions never leave the server. The
        // extra entry covers deltas in which the viewer itself did not move.
        if (!frame.actors.empty()) {
            std::array<ObjectHandle, sim_pose_frame_actor_limit + 1> actors;
            std::array<int32_t, sim_pose_frame_actor_limit + 1> factions;
            actors[0] = binding.actor;
            for (size_t k = 0; k < frame.actors.size(); ++k) {
                actors[k + 1] = frame.actors[k].actor;
            }
            const auto count = frame.actors.size() + 1;
            kernel::runtime().profile_enemy_factions({actors.data(), count}, {factions.data(), count});
            if (factions[0] >= 0) {
                for (size_t k = 0; k < frame.actors.size(); ++k) {
                    if (enemy_factions(factions[0], factions[k + 1])) {
                        frame.actors[k].pose_flags |= sim_pose_flag_hostile;
                    }
                }
            }
        }
        // Area baselines can predate another player's arrival or last equipment
        // change. Seed their current public model on entry and after resync.
        if (baseline || next_visible.size() + all_removed.size() > session.visible_actors.size()) {
            for (const auto& other : runtime.world.session_controls) {
                if (other.area != binding.area || other.actor == binding.actor) { continue; }
                const auto key = other.actor.to_ull();
                if ((baseline || !session.visible_actors.contains(key)) && next_visible.contains(key)) {
                    session.pending_equipment_visuals.insert(key);
                }
            }
        }
        session.published_attack_target = attack_target;
        session.visible_actors = std::move(next_visible);
        session.needs_pose_baseline = false;

        // A stationary actor can gain or lose an effect without a pose delta.
        const bool has_effects = !frame.effect_visuals.empty() || !frame.active_spells.empty();
        if (baseline || !frame.actors.empty() || !frame.removed.empty() || has_effects || session.published_effect_visuals) {
            out_has_frame[i] = 1;
        }
        session.published_effect_visuals = has_effects;
    }

    // Clear dirty pose flags after collecting on a publication cadence.
    if (on_cadence) {
        for (auto& area : runtime.world.areas) {
            if (area.occupied) {
                clear_sim_area_dirty_poses(area);
            }
        }
    }

    return true;
}

// Project only the items exposed by successful transfers, in first-drop
// order. Recovery uses the same rows with the authoritative ground positions.
static bool capture_ground_items(SimEventBatch& batch)
{
    std::vector<ObjectHandle> items;
    for (const auto& event : batch.events) {
        if (event.kind != SimEventKind::item_transferred
            || event.value0 != static_cast<int32_t>(gameplay::ActionKind::drop)) { continue; }
        const auto status = (event.flags & 1u) ? static_cast<uint8_t>(Status::ok)
                                               : static_cast<uint8_t>(gameplay::ActionStatus::applied);
        // Preserve the event stream for stale rows and baseline objects with
        // no prepared model. Only valid drops get new display data.
        if (event.status != status || !has_ground_model(event.target)
            || std::ranges::find(items, event.target) != items.end()) { continue; }
        items.push_back(event.target);
    }
    if (items.empty()) { return true; }

    std::string error;
    if (!capture_workspace_object_visuals(kernel::objects(), batch.world, items, false, batch.dropped_items, error)) {
        LOG_F(WARNING, "Cannot publish dropped items: {}", error);
        return false;
    }
    batch.drop_names.resize(items.size());
    if (!capture_game_item_names(items, batch.drop_names)) {
        batch.drop_names.assign(items.size(), "Item");
    }
    return true;
}

bool collect_sim_event_batches(SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::span<SimEventBatch> out_batches,
    std::span<uint8_t> out_has_batch)
{
    if (!runtime.initialized
        || session_indices.size() != out_batches.size()
        || session_indices.size() != out_has_batch.size()) {
        return false;
    }

    flush_sim_tick_events_to_sessions(runtime);

    const uint64_t tick = runtime.world.clock.current_tick;
    for (size_t i = 0; i < session_indices.size(); ++i) {
        out_has_batch[i] = 0;
        out_batches[i] = SimEventBatch{};

        const uint32_t s = session_indices[i];
        if (s >= runtime.sessions.size() || s >= runtime.world.session_controls.size()) {
            continue;
        }
        auto& session = runtime.sessions[s];
        if (session.resync_required || session.pending_reliable_events.empty()) {
            continue;
        }

        auto& batch = out_batches[i];
        batch.world = runtime.world.incarnation;
        batch.tick = tick;

        const auto& binding = runtime.world.session_controls[s];
        if (binding.bound()) {
            if (const auto* area = find_sim_area(runtime.world, binding.area)) {
                batch.area = area->area_handle;
            }
        }

        const size_t take = std::min<size_t>(sim_event_batch_limit, session.pending_reliable_events.size());
        batch.events.reserve(take);
        for (size_t k = 0; k < take; ++k) {
            batch.events.push_back(session.pending_reliable_events.front());
            session.pending_reliable_events.pop_front();
        }
        if (!capture_ground_items(batch)) {
            session.resync_required = session.needs_pose_baseline = true;
            session.pending_reliable_events.clear();
            continue;
        }
        out_has_batch[i] = 1;
    }

    return true;
}

bool collect_sim_event_batch_chunks(SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::vector<uint32_t>& out_session_indices,
    std::vector<SimEventBatch>& out_batches)
{
    out_session_indices.clear();
    out_batches.clear();
    if (!runtime.initialized) {
        return false;
    }

    flush_sim_tick_events_to_sessions(runtime);

    const uint64_t tick = runtime.world.clock.current_tick;
    for (const uint32_t s : session_indices) {
        if (s >= runtime.sessions.size() || s >= runtime.world.session_controls.size()) {
            continue;
        }
        auto& session = runtime.sessions[s];
        if (session.resync_required || session.pending_reliable_events.empty()) {
            continue;
        }

        ObjectHandle area_handle{};
        const auto& binding = runtime.world.session_controls[s];
        if (binding.bound()) {
            if (const auto* area = find_sim_area(runtime.world, binding.area)) {
                area_handle = area->area_handle;
            }
        }

        while (!session.pending_reliable_events.empty()) {
            const size_t take = std::min<size_t>(sim_event_batch_limit, session.pending_reliable_events.size());
            SimEventBatch batch;
            batch.world = runtime.world.incarnation;
            batch.tick = tick;
            batch.area = area_handle;
            batch.events.reserve(take);
            for (size_t k = 0; k < take; ++k) {
                batch.events.push_back(session.pending_reliable_events.front());
                session.pending_reliable_events.pop_front();
            }
            if (!capture_ground_items(batch)) {
                session.resync_required = session.needs_pose_baseline = true;
                session.pending_reliable_events.clear();
                break;
            }
            out_session_indices.push_back(s);
            out_batches.push_back(std::move(batch));
        }
    }

    return true;
}

bool collect_sim_conversation_snapshots(SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::vector<uint32_t>& out_session_indices,
    std::vector<SimConversationSnapshot>& out_snapshots)
{
    out_session_indices.clear();
    out_snapshots.clear();
    if (!runtime.initialized) {
        return false;
    }

    for (const uint32_t s : session_indices) {
        if (s >= runtime.sessions.size()) {
            continue;
        }
        auto& session = runtime.sessions[s];
        if (session.resync_required || session.pending_conversation_snapshots.empty()) {
            continue;
        }
        while (!session.pending_conversation_snapshots.empty()) {
            out_session_indices.push_back(s);
            out_snapshots.push_back(std::move(session.pending_conversation_snapshots.front()));
            session.pending_conversation_snapshots.pop_front();
        }
    }
    return true;
}

bool collect_sim_journal_snapshots(SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::vector<uint32_t>& out_session_indices,
    std::vector<SimJournalSnapshot>& out_snapshots)
{
    out_session_indices.clear();
    out_snapshots.clear();
    if (!runtime.initialized) {
        return false;
    }

    sync_dirty_journals_to_sessions(runtime);

    for (const uint32_t s : session_indices) {
        if (s >= runtime.sessions.size() || s >= runtime.world.session_controls.size()) {
            continue;
        }
        auto& session = runtime.sessions[s];
        const auto& binding = runtime.world.session_controls[s];
        if (session.resync_required || !binding.bound() || !session.journal_snapshot_dirty) {
            continue;
        }
        out_session_indices.push_back(s);
        out_snapshots.push_back(build_actor_journal_snapshot(runtime, binding.actor, session.journal_snapshot_baseline));
        session.journal_snapshot_dirty = false;
        session.journal_snapshot_baseline = false;
    }
    return true;
}

bool stage_sim_resync_snapshots(SimRuntime& runtime, uint32_t session_index)
{
    if (!runtime.initialized
        || session_index >= runtime.sessions.size()
        || session_index >= runtime.world.session_controls.size()) {
        return false;
    }
    auto& session = runtime.sessions[session_index];
    const auto& binding = runtime.world.session_controls[session_index];
    session.pending_conversation_snapshots.clear();
    session.visible_open_containers.clear();
    if (session.loot.chest != ObjectHandle{}) { session.loot.dirty = true; }
    if (!binding.bound()) {
        return false;
    }
    session.inventory_dirty = session.equipment_visual_dirty = true;
    session.journal_snapshot_dirty = true;
    session.journal_snapshot_baseline = true;

    gameplay::ConversationView active_view{};
    if (gameplay::query_conversation_views(runtime.conversations,
            std::span{&binding.actor, 1}, LanguageID::english, std::span{&active_view, 1})
        && active_view.status == gameplay::ConversationStatus::active) {
        session.pending_conversation_snapshots.push_back(
            make_conversation_snapshot(runtime.world.incarnation, runtime.world.clock.current_tick, active_view));
    }
    return true;
}

bool build_sim_resync_event_batches(const SimRuntime& runtime,
    uint32_t session_index,
    std::vector<SimEventBatch>& out_batches,
    absl::flat_hash_set<uint64_t>& out_visible_actors)
{
    out_batches.clear();
    out_visible_actors.clear();
    if (!runtime.initialized
        || session_index >= runtime.sessions.size()
        || session_index >= runtime.world.session_controls.size()) {
        return false;
    }

    const auto& binding = runtime.world.session_controls[session_index];
    if (!binding.bound()) {
        return false;
    }
    const auto* area = find_sim_area(runtime.world, binding.area);
    if (!area || binding.actor_index >= area->poses.size()) {
        return false;
    }

    const uint64_t tick = runtime.world.clock.current_tick;
    auto& objects = nw::kernel::objects();
    const auto& components = objects.components();
    const glm::vec3 viewer_pos = area->poses[binding.actor_index].position;
    const float aoi_r = runtime.aoi_radius > 0.0f ? runtime.aoi_radius : sim_default_aoi_radius;
    const float aoi_r2 = aoi_r * aoi_r;

    // Collect ALL actors in AOI with the session's controlled actor guaranteed FIRST
    // (decoupled from single-packet 256-row Lane A limit via 64-row Lane B chunking).
    std::vector<size_t> visible_indices;
    visible_indices.reserve(area->actor_handles.size());
    visible_indices.push_back(binding.actor_index);
    for (size_t a = 0; a < area->actor_handles.size(); ++a) {
        if (a == binding.actor_index) {
            continue;
        }
        const auto& pose = area->poses[a];
        const float dx = pose.position.x - viewer_pos.x;
        const float dy = pose.position.y - viewer_pos.y;
        if (dx * dx + dy * dy <= aoi_r2) {
            visible_indices.push_back(a);
        }
    }

    std::vector<SimEventRow> all_rows;
    all_rows.reserve(visible_indices.size() + 16u);
    all_rows.push_back(SimEventRow{
        .source = binding.actor,
        .target = area->area_handle,
        .point = viewer_pos,
        .value0 = 0, // Backfilled with visible actor count below.
        .value1 = 0, // Backfilled with door count below.
        .value2 = 0, // Backfilled with item + equipment row count below.
        .kind = SimEventKind::resync_required,
        .status = static_cast<uint8_t>(Status::ok),
        .flags = 1u,
    });

    out_visible_actors.reserve(visible_indices.size());
    for (const size_t a : visible_indices) {
        const auto& pose = area->poses[a];
        const ObjectHandle h = area->actor_handles[a];
        out_visible_actors.insert(h.to_ull());

        int32_t hp_cur = 0;
        int32_t hp_max = 0;
        if (const auto* vitals = components.find_vitals(h)) {
            hp_cur = vitals->hp_current;
            hp_max = vitals->hp_max;
        }
        all_rows.push_back(SimEventRow{
            .source = h,
            .target = area->area_handle,
            .point = pose.position,
            .value0 = hp_cur,
            .value1 = hp_max,
            .value2 = static_cast<int32_t>(pose.flags),
            .kind = SimEventKind::actor_entered,
            .status = static_cast<uint8_t>(Status::ok),
            .flags = pose.locomotion,
        });
    }

    size_t door_count = 0;
    if (binding.area.slot < runtime.area_nav.size() && runtime.area_nav[binding.area.slot].initialized) {
        const auto& doors = runtime.area_nav[binding.area.slot].doors;
        door_count = doors.size();
        for (uint32_t d = 0; d < doors.size(); ++d) {
            all_rows.push_back(SimEventRow{
                .source = area->area_handle,
                .target = doors[d].door,
                .point = doors[d].position,
                .value0 = static_cast<int32_t>(d),
                .value1 = static_cast<int32_t>(doors[d].state),
                .value2 = static_cast<int32_t>(doors[d].side),
                .kind = SimEventKind::door_state_changed,
                .status = static_cast<uint8_t>(Status::ok),
                .flags = 1u,
            });
        }
    }

    // Replicate authoritative inventory & ground items plus equipped items across visible actors
    // so resync recovery restores item transfers and equipment changes alongside actors and doors.
    size_t item_and_equip_count = 0;
    if (const auto* controlled = objects.get<nw::Creature>(binding.actor)) {
        for (const auto& entry : controlled->inventory().items) {
            if (!entry.item.is<ObjectHandle>()) {
                continue;
            }
            const ObjectHandle item_h = entry.item.as<ObjectHandle>();
            if (item_h == ObjectHandle{}) {
                continue;
            }
            const auto slot = controlled->inventory().xy_to_slot(entry.pos_x, entry.pos_y);
            all_rows.push_back(SimEventRow{
                .source = binding.actor,
                .target = item_h,
                .point = viewer_pos,
                .value0 = static_cast<int32_t>(gameplay::ActionKind::pickup),
                .value1 = pack_sim_inventory_cell(slot.page, slot.row, slot.col),
                .value2 = 0,
                .kind = SimEventKind::item_transferred,
                .status = static_cast<uint8_t>(Status::ok),
                .flags = 1u,
            });
            ++item_and_equip_count;
        }
    }
    if (const auto* area_obj = objects.get<nw::Area>(area->area_handle)) {
        for (const auto* item : area_obj->items) {
            if (!item) {
                continue;
            }
            const ObjectHandle item_h = item->handle();
            glm::vec3 item_pos{0.0f};
            if (const auto* sp = components.find_spatial(item_h)) {
                item_pos = sp->position;
            }
            const float dx = item_pos.x - viewer_pos.x;
            const float dy = item_pos.y - viewer_pos.y;
            if (dx * dx + dy * dy > aoi_r2) {
                continue;
            }
            all_rows.push_back(SimEventRow{
                .source = area->area_handle,
                .target = item_h,
                .point = item_pos,
                .value0 = static_cast<int32_t>(gameplay::ActionKind::drop),
                .value1 = -1,
                .value2 = 0,
                .kind = SimEventKind::item_transferred,
                .status = static_cast<uint8_t>(Status::ok),
                .flags = 1u,
            });
            ++item_and_equip_count;
        }
    }
    for (const size_t a : visible_indices) {
        const ObjectHandle actor_h = area->actor_handles[a];
        const auto* cre = objects.get<nw::Creature>(actor_h);
        if (!cre) {
            continue;
        }
        const glm::vec3 actor_pos = area->poses[a].position;
        for (size_t slot = 0; slot < cre->equipment.equips.size(); ++slot) {
            const auto& eq = cre->equipment.equips[slot];
            if (!eq.is<ObjectHandle>()) {
                continue;
            }
            const ObjectHandle item_h = eq.as<ObjectHandle>();
            if (item_h == ObjectHandle{}) {
                continue;
            }
            all_rows.push_back(SimEventRow{
                .source = actor_h,
                .target = item_h,
                .point = actor_pos,
                .value0 = static_cast<int32_t>(gameplay::ActionKind::equip),
                .value1 = static_cast<int32_t>(slot),
                .value2 = 1,
                .kind = SimEventKind::equipment_changed,
                .status = static_cast<uint8_t>(Status::ok),
                .flags = 1u,
            });
            ++item_and_equip_count;
        }
    }

    all_rows[0].value0 = static_cast<int32_t>(visible_indices.size());
    all_rows[0].value1 = static_cast<int32_t>(door_count);
    all_rows[0].value2 = static_cast<int32_t>(item_and_equip_count);

    for (size_t offset = 0; offset < all_rows.size(); offset += sim_event_batch_limit) {
        const size_t chunk_len = std::min<size_t>(sim_event_batch_limit, all_rows.size() - offset);
        SimEventBatch batch;
        batch.world = runtime.world.incarnation;
        batch.tick = tick;
        batch.area = area->area_handle;
        batch.flags = 1u; // Recovery snapshot batch marker
        batch.events.assign(all_rows.begin() + static_cast<std::ptrdiff_t>(offset),
            all_rows.begin() + static_cast<std::ptrdiff_t>(offset + chunk_len));
        if (!capture_ground_items(batch)) {
            out_batches.clear();
            return false;
        }
        out_batches.push_back(std::move(batch));
    }
    return !out_batches.empty();
}

void clear_sim_tick_events(SimRuntime& runtime) noexcept
{
    for (auto& evs : runtime.area_events) {
        evs.clear();
    }
    for (auto& evs : runtime.peer_events) {
        evs.clear();
    }
}

size_t sync_sim_area_triggers(SimRuntime& runtime, std::span<const AreaInstanceId> areas)
{
    if (!runtime.initialized) {
        return 0;
    }
    ensure_runtime_area_tables(runtime);
    size_t synced = 0;
    for (const auto id : areas) {
        const auto* area = find_sim_area(runtime.world, id);
        if (!area || id.slot >= runtime.area_triggers.size()) {
            continue;
        }
        if (sync_area_triggers(*area, runtime.area_triggers[id.slot])) {
            ++synced;
        }
    }
    return synced;
}

bool dispatch_sim_area_transitions(SimRuntime& runtime,
    std::span<const SimAreaTransition> transitions,
    SimScriptTickStats& out_stats)
{
    out_stats = {};
    if (!runtime.initialized) {
        return false;
    }
    if (transitions.empty()) {
        return true;
    }

    SimExecutionScope scope{runtime.world};
    auto& objects = nw::kernel::objects();
    std::vector<OwnedScriptCall> pending;
    pending.reserve(transitions.size());

    for (const auto& tr : transitions) {
        const auto* area = find_sim_area(runtime.world, tr.area);
        if (!area || tr.actor == ObjectHandle{}) {
            continue;
        }
        StringView spec{};
        if (const auto ov = runtime.script_overrides.find(area->area_handle.to_ull());
            ov != runtime.script_overrides.end()) {
            spec = tr.entering ? StringView{ov->second.on_enter} : StringView{ov->second.on_exit};
        }
        if (spec.empty()) {
            if (const auto* area_obj = objects.get<nw::Area>(area->area_handle)) {
                spec = tr.entering ? area_obj->scripts.on_enter.view() : area_obj->scripts.on_exit.view();
            }
        }
        append_owned_script_call(pending, spec, runtime.default_script_entrypoint,
            area->area_handle, tr.actor, tr.area,
            tr.entering ? SimScriptKind::area_enter : SimScriptKind::area_exit);
    }

    execute_owned_script_batch(nw::kernel::runtime(), runtime.script_budget, pending, out_stats);
    return true;
}

size_t enqueue_sim_events(SimRuntime& runtime, std::span<const gameplay::GameEvent> events)
{
    if (!runtime.initialized) {
        return 0;
    }
    return gameplay::enqueue_game_events(runtime.game_events, events);
}

void dispatch_delayed_commands(SimRuntime& runtime, SimScriptTickStats& stats)
{
    auto& world = runtime.world;
    const auto tick = world.clock.current_tick;
    if (!world.delayed_commands || !world.delayed_commands->due(tick) || world.clock.paused) { return; }

    const auto& budget = runtime.script_budget;
    const auto call_limit = budget.per_call_gas_limit ? budget.per_call_gas_limit : sim_default_per_call_gas_limit;
    const auto tick_limit = budget.per_tick_gas_budget ? budget.per_tick_gas_budget : sim_default_per_tick_gas_budget;
    SimExecutionScope scope{world};
    gameplay::ScopedJournalRuntimeBinding journal_scope{kernel::runtime(), &runtime.journal, tick};
    while (stats.total_gas_used < tick_limit) {
        const auto limit = std::min(call_limit, tick_limit - stats.total_gas_used);
        smalls::ExecutionResult result{};
        const auto start = std::chrono::steady_clock::now();
        if (!world.delayed_commands->execute_due(tick, limit, result)) { break; }
        stats.vm_exec_ns += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start)
                .count());
        ++stats.requested;
        ++stats.dispatched;
        stats.total_gas_used += std::min(result.gas_used, limit);
        if (result.ok()) {
            ++stats.succeeded;
        } else {
            if (result.gas_exhausted) {
                ++stats.gas_exhausted;
            } else {
                ++stats.errors;
            }
            LOG_F(WARNING, "[sim/scripts] delayed command failed at tick {} in '{}': {}", tick, result.error_module, result.error_message);
        }
    }
}

bool flush_sim_events(SimRuntime& runtime, SimScriptTickStats& out_stats)
{
    if (!runtime.initialized) {
        return false;
    }
    std::vector<gameplay::GameEvent> drained;
    if (gameplay::drain_game_events(runtime.game_events, drained) == 0) {
        return true;
    }
    SimExecutionScope scope{runtime.world};
    auto& rt = nw::kernel::runtime();
    gameplay::ScopedJournalRuntimeBinding journal_scope{rt, &runtime.journal, runtime.world.clock.current_tick};
    std::vector<OwnedScriptCall> calls;
    calls.reserve(drained.size());
    append_game_events_to_script_batch(runtime, rt, drained, calls);
    execute_owned_script_batch(rt, runtime.script_budget, calls, out_stats);
    return true;
}

} // namespace nw::server
