#include "sim_runtime.hpp"

#include "../kernel/EventSystem.hpp"
#include "../kernel/Kernel.hpp"
#include "../objects/Area.hpp"
#include "../objects/AreaSpatialIndex.hpp"
#include "../objects/Creature.hpp"
#include "../objects/ObjectComponentSystem.hpp"
#include "../objects/ObjectManager.hpp"
#include "../profiles/nwn1/scriptbridge.hpp"
#include "../smalls/PropsetPool.hpp"
#include "../smalls/runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace nw::server {
namespace {

bool finite_vec3(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

void push_peer_rejection(SimRuntime& runtime, uint32_t session_index,
    const SimCommand& cmd, Status reason)
{
    if (session_index >= runtime.peer_events.size()) {
        return;
    }
    auto& events = runtime.peer_events[session_index];
    if (events.size() >= sim_event_batch_limit) {
        return;
    }
    events.push_back(SimEventRow{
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
    if (events.size() < sim_event_batch_limit) {
        events.push_back(row);
    }
}

void ensure_runtime_area_tables(SimRuntime& runtime)
{
    if (runtime.area_nav.size() != runtime.world.areas.size()) {
        runtime.area_nav.resize(runtime.world.areas.size());
    }
    if (runtime.area_triggers.size() != runtime.world.areas.size()) {
        runtime.area_triggers.resize(runtime.world.areas.size());
    }
    if (runtime.area_events.size() != runtime.world.areas.size()) {
        runtime.area_events.resize(runtime.world.areas.size());
    }
}

struct OwnedScriptCall {
    std::string module;
    std::string function;
    ObjectHandle self{};
    ObjectHandle other{};
    AreaInstanceId area{};
    SimScriptKind kind = SimScriptKind::custom;
};

bool append_owned_script_call(std::vector<OwnedScriptCall>& out, StringView spec,
    StringView default_fn, ObjectHandle self, ObjectHandle other,
    AreaInstanceId area, SimScriptKind kind)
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
    });
    return true;
}

struct CreatureHeartbeatFieldCache {
    nw::smalls::TypeID propset_type = nw::smalls::invalid_type_id;
    uint32_t offset = UINT32_MAX;
    bool valid = false;
};

CreatureHeartbeatFieldCache resolve_creature_heartbeat_field(nw::smalls::Runtime& rt)
{
    CreatureHeartbeatFieldCache cache;
    cache.propset_type = rt.type_id("nwn1.propsets.CreatureDescriptor", false);
    const auto resref_type = rt.type_id("core.types.ResRef", false);
    if (cache.propset_type == nw::smalls::invalid_type_id || resref_type == nw::smalls::invalid_type_id) {
        return cache;
    }
    const auto* def = rt.get_struct_def(cache.propset_type);
    if (!def) {
        return cache;
    }
    for (uint32_t i = 0; i < def->field_count; ++i) {
        const auto& f = def->fields[i];
        if (f.name.view() == "on_heartbeat"
            && f.type_id == resref_type
            && static_cast<size_t>(f.offset) + sizeof(Resref) <= def->size) {
            cache.offset = f.offset;
            cache.valid = true;
            break;
        }
    }
    return cache;
}

Resref read_creature_heartbeat(nw::smalls::Runtime& rt, const CreatureHeartbeatFieldCache& cache, ObjectHandle actor)
{
    Resref out{};
    if (!cache.valid) {
        return out;
    }
    const auto ref = rt.find_propset_ref(cache.propset_type, actor);
    if (ref.storage != nw::smalls::ValueStorage::propset || !ref.data.propset_ptr) {
        return out;
    }
    const auto* hdr = reinterpret_cast<const nw::smalls::PropsetHeader*>(ref.data.propset_ptr);
    if (!hdr->alive()) {
        return out;
    }
    const auto* base = static_cast<const uint8_t*>(ref.data.propset_ptr) + sizeof(nw::smalls::PropsetHeader);
    std::memcpy(&out, base + cache.offset, sizeof(Resref));
    return out;
}

void execute_owned_script_batch(nw::smalls::Runtime& rt, const SimScriptBudget& budget,
    const std::vector<OwnedScriptCall>& owned_calls, SimScriptTickStats& out_stats)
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
        });
    }
    std::vector<SimScriptStatus> statuses(views.size(), SimScriptStatus::missing);
    dispatch_sim_scripts(rt, budget, views, statuses, out_stats);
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
    staged.area_triggers.resize(staged.world.areas.size());
    staged.area_events.resize(staged.world.areas.size());
    staged.sessions.resize(staged.world.session_controls.size());
    staged.peer_events.resize(staged.world.session_controls.size());
    staged.initialized = true;
    runtime = std::move(staged);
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

        if (runtime.world.clock.paused) {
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

        const uint8_t raw_kind = static_cast<uint8_t>(cmd.kind);
        if (raw_kind < static_cast<uint8_t>(SimCommandKind::move_axis)
            || raw_kind > static_cast<uint8_t>(SimCommandKind::interact_placeable)
            || !finite_vec3(cmd.point)) {
            results[i] = Status::invalid_input;
            if (out_stats) { ++out_stats->rejected_invalid; }
            push_peer_rejection(runtime, session_index, cmd, Status::invalid_input);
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
            session.coalesced_move_axis = admitted;
            session.has_coalesced_move_axis = true;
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
    session.has_coalesced_move_axis = false;
    session.needs_pose_baseline = true;
    session.resync_required = false;
    session.visible_actors.clear();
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

    const uint64_t tick = runtime.world.clock.current_tick;
    out_stats.tick = tick;
    const float dt = 1.0f / static_cast<float>(runtime.world.clock.ticks_per_second);

    const size_t area_slots = runtime.world.areas.size();
    std::vector<std::vector<gameplay::ActorActionRequest>> per_area_actions(area_slots);
    std::vector<std::vector<AreaDirectMoveInput>> per_area_direct(area_slots);
    std::vector<std::vector<AreaDoorToggleRequest>> per_area_doors(area_slots);
    std::vector<ObjectHandle> stop_attack_actors;

    for (auto& ev_list : runtime.area_events) {
        ev_list.clear();
    }
    runtime.last_tick_trigger_crossings.clear();
    runtime.world.combat_scheduler.recent_attacks.clear();

    // S1: Drain bounded per-session commands into per-area plural batches.
    const auto s1_start = now_if();
    size_t drained_total = 0;
    for (uint32_t s = 0; s < runtime.sessions.size() && drained_total < sim_tick_command_batch_limit; ++s) {
        auto& session = runtime.sessions[s];
        const auto& binding = runtime.world.session_controls[s];

        if (!binding.bound()) {
            session.pending_commands.clear();
            session.has_coalesced_move_axis = false;
            continue;
        }
        auto* area = find_sim_area(runtime.world, binding.area);
        if (!area || binding.actor_index >= area->actor_handles.size()
            || area->actor_handles[binding.actor_index] != binding.actor) {
            session.pending_commands.clear();
            session.has_coalesced_move_axis = false;
            continue;
        }

        const uint16_t slot = binding.area.slot;
        const uint32_t actor_idx = binding.actor_index;

        if (session.has_coalesced_move_axis) {
            const auto& move_cmd = session.coalesced_move_axis;
            per_area_direct[slot].push_back(AreaDirectMoveInput{
                .actor_index = actor_idx,
                .move_axis = {move_cmd.point.x, move_cmd.point.y},
                .turn_axis = move_cmd.point.z,
                .walk_rate = -1.0f,
            });
            session.has_coalesced_move_axis = false;
            ++drained_total;
            ++out_stats.admission.admitted;
        }

        while (!session.pending_commands.empty() && drained_total < sim_tick_command_batch_limit) {
            const SimCommand cmd = session.pending_commands.front();
            session.pending_commands.pop_front();
            ++drained_total;

            if (cmd.actor != binding.actor) {
                ++out_stats.admission.rejected_unauthorized;
                push_peer_rejection(runtime, s, cmd, Status::forbidden);
                continue;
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
            case SimCommandKind::drop_item:
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::drop,
                    .target = cmd.target,
                });
                break;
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
            case SimCommandKind::attack_target:
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::attack,
                    .target = cmd.target,
                    .ability_range = cmd.param0 > 0 ? static_cast<float>(cmd.param0) * 0.01f : 0.0f,
                });
                break;
            case SimCommandKind::stop_attack:
                stop_attack_actors.push_back(binding.actor);
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::cancel,
                });
                break;
            case SimCommandKind::use_ability: {
                // param0 = domain, param1 = ability_id, param2 = source_class;
                // flags bit 0 = has_point, bit 1 = hostile.
                // AoE radius encoded in centimeters inside upper 16 bits of param2 if needed,
                // or default 0 (single-target) when param2 >= -1 and < 65536.
                const int32_t source_class = (cmd.param2 >= 0) ? (cmd.param2 & 0xFFFF) : cmd.param2;
                const int32_t aoe_cm = (cmd.param2 >= 0) ? ((cmd.param2 >> 16) & 0x7FFF) : 0;
                const float aoe_radius = static_cast<float>(aoe_cm) * 0.01f;
                per_area_actions[slot].push_back(gameplay::ActorActionRequest{
                    .actor_index = actor_idx,
                    .kind = gameplay::ActionKind::use_ability,
                    .target = cmd.target,
                    .destination = cmd.point,
                    .ability_domain = cmd.param0,
                    .ability_id = cmd.param1,
                    .ability_source = source_class,
                    .ability_modifier = 0,
                    .ability_range = 0.0f,
                    .ability_aoe_radius = aoe_radius,
                    .cast_ticks = 0,
                    .ability_flags = cmd.flags,
                });
                break;
            }
            case SimCommandKind::interact_door: {
                const auto& nav = runtime.area_nav[slot];
                if (!nav.initialized || cmd.param0 < 0
                    || static_cast<size_t>(cmd.param0) >= nav.doors.size()) {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::unknown_target);
                    continue;
                }
                const uint32_t door_idx = static_cast<uint32_t>(cmd.param0);
                const auto& door = nav.doors[door_idx];
                nav::NavDoorState target_state = nav::NavDoorState::open1;
                if (cmd.param1 < 0) {
                    target_state = (door.state == nav::NavDoorState::closed)
                        ? nav::NavDoorState::open1
                        : nav::NavDoorState::closed;
                } else if (cmd.param1 <= 2) {
                    target_state = static_cast<nav::NavDoorState>(cmd.param1);
                } else {
                    ++out_stats.admission.rejected_invalid;
                    push_peer_rejection(runtime, s, cmd, Status::invalid_input);
                    continue;
                }
                const uint8_t side = (cmd.param2 == 1) ? 1u : 0u;
                per_area_doors[slot].push_back(AreaDoorToggleRequest{
                    .door_index = door_idx,
                    .target_state = target_state,
                    .side = side,
                });
                break;
            }
            case SimCommandKind::interact_placeable:
            case SimCommandKind::move_axis:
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

    for (size_t slot = 0; slot < area_slots; ++slot) {
        auto& area = runtime.world.areas[slot];
        if (!area.occupied) {
            continue;
        }
        ++out_stats.areas_stepped;
        auto& nav = runtime.area_nav[slot];
        auto& events = runtime.area_events[slot];
        const size_t actor_count = area.actor_handles.size();

        // S2: Submit & prepare actor actions.
        const auto s2_start = now_if();
        if (!per_area_actions[slot].empty()) {
            std::vector<gameplay::ActorActionResult> submit_results(per_area_actions[slot].size());
            gameplay::submit_actor_actions(area.actions, per_area_actions[slot], submit_results);
            out_stats.actions_submitted += per_area_actions[slot].size();
        }

        std::vector<gameplay::ActionMovement> action_movements(actor_count);
        std::vector<gameplay::ActorActionResult> prepare_results(actor_count);
        gameplay::prepare_actor_actions(area.area_handle, area.actions, action_movements, prepare_results);
        if (out_timings) {
            out_timings->s2_action_prepare_ns += elapsed_ns(s2_start, SteadyClock::now());
        }

        // S3: Step batch area navigation (when nav is initialized for this area).
        const auto s3_start = now_if();
        std::vector<gameplay::ActionMovementStatus> move_status(actor_count, gameplay::ActionMovementStatus::arrived);
        if (nav.initialized) {
            std::vector<glm::vec3> prev_positions;
            prev_positions.reserve(actor_count);
            for (size_t i = 0; i < actor_count; ++i) {
                prev_positions.push_back(area.poses[i].position);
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
                }
            }
        }
        if (out_timings) {
            out_timings->s3_navigation_ns += elapsed_ns(s3_start, SteadyClock::now());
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

    // S4a: Movement AoO provocation for actors that moved this tick.
    // Fast-path skipped completely when no actors moved.
    if (!moved_actors.empty()) {
        for (const auto& moved : moved_actors) {
            Vector<smalls::Value> aoo_args;
            aoo_args.reserve(8);
            aoo_args.push_back(nwn1::bridge::make_object_arg(moved.area));
            aoo_args.push_back(nwn1::bridge::make_object_arg(moved.actor));
            aoo_args.push_back(smalls::Value::make_float(moved.from.x));
            aoo_args.push_back(smalls::Value::make_float(moved.from.y));
            aoo_args.push_back(smalls::Value::make_float(moved.from.z));
            aoo_args.push_back(smalls::Value::make_float(moved.to.x));
            aoo_args.push_back(smalls::Value::make_float(moved.to.y));
            aoo_args.push_back(smalls::Value::make_float(moved.to.z));
            nwn1::bridge::call_nwn1_module_int("nwn1.combat", "provoke_aoo_movement", aoo_args);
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
        if (!area.occupied) {
            continue;
        }
        auto& nav = runtime.area_nav[slot];
        auto& events = runtime.area_events[slot];
        const size_t actor_count = area.actor_handles.size();

        // Derive current ActionMovementStatus from route state after navigation step.
        std::vector<gameplay::ActionMovementStatus> move_status(actor_count, gameplay::ActionMovementStatus::arrived);
        for (size_t i = 0; i < actor_count; ++i) {
            const auto& route = area.routes[i];
            if ((route.flags & route_flag_active) != 0 && route.active_corner < route.corner_count) {
                move_status[i] = gameplay::ActionMovementStatus::moving;
            }
        }

        std::vector<gameplay::ActorActionResult> complete_results(actor_count);
        gameplay::complete_actor_actions(area.area_handle, nav.nav_world, runtime.pickup_reach,
            area.actions, move_status, complete_results);

        for (size_t i = 0; i < actor_count; ++i) {
            const auto& res = complete_results[i];
            const auto& act = area.actions[i];
            if (res.status == gameplay::ActionStatus::none) {
                continue;
            }
            if (res.status != gameplay::ActionStatus::accepted) {
                ++out_stats.actions_completed;
            }

            if (act.kind == gameplay::ActionKind::pickup || act.kind == gameplay::ActionKind::drop) {
                if (res.changed) {
                    push_area_event(events, SimEventRow{
                                                .source = area.actor_handles[i],
                                                .target = res.item,
                                                .point = area.poses[i].position,
                                                .value0 = static_cast<int32_t>(act.kind),
                                                .value1 = static_cast<int32_t>(res.transfer_status),
                                                .value2 = 0,
                                                .kind = SimEventKind::item_transferred,
                                                .status = static_cast<uint8_t>(res.status),
                                                .flags = 0,
                                            });
                }
            } else if (act.kind == gameplay::ActionKind::equip
                || act.kind == gameplay::ActionKind::unequip
                || act.kind == gameplay::ActionKind::move_inventory) {
                if (res.changed) {
                    push_area_event(events, SimEventRow{
                                                .source = area.actor_handles[i],
                                                .target = res.item,
                                                .point = area.poses[i].position,
                                                .value0 = static_cast<int32_t>(act.kind),
                                                .value1 = act.slot,
                                                .value2 = res.equipment_changed ? 1 : 0,
                                                .kind = SimEventKind::equipment_changed,
                                                .status = static_cast<uint8_t>(res.status),
                                                .flags = 0,
                                            });
                }
            } else if (act.kind == gameplay::ActionKind::use_ability
                && res.status != gameplay::ActionStatus::accepted) {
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
    nw::kernel::events().advance(1);
    nw::kernel::events().process();
    if (out_timings) {
        out_timings->s6_events_combat_ns = elapsed_ns(s6_start, SteadyClock::now());
    }

    // S6b: Staggered area, creature, and trigger heartbeats + bounded tick script dispatch.
    const auto s6b_start = now_if();
    auto& rt = nw::kernel::runtime();
    const uint32_t hb_interval = runtime.script_budget.heartbeat_interval_ticks > 0
        ? runtime.script_budget.heartbeat_interval_ticks
        : sim_default_heartbeat_interval_ticks;
    const uint32_t hb_phase = static_cast<uint32_t>((hb_interval - (tick % hb_interval)) % hb_interval);
    const auto creature_hb_field = resolve_creature_heartbeat_field(rt);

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
        for (size_t a = hb_phase; a < area.actor_handles.size(); a += hb_interval) {
            const ObjectHandle actor = area.actor_handles[a];
            StringView cre_hb{};
            Resref propset_hb{};
            if (const auto ov = runtime.script_overrides.find(actor.to_ull());
                ov != runtime.script_overrides.end()) {
                cre_hb = ov->second.on_heartbeat;
            }
            if (cre_hb.empty()) {
                propset_hb = read_creature_heartbeat(rt, creature_hb_field, actor);
                cre_hb = propset_hb.view();
            }
            if (append_owned_script_call(pending_scripts, cre_hb, runtime.default_script_entrypoint,
                    actor, ObjectHandle{}, area.instance_id, SimScriptKind::creature_heartbeat)) {
                ++out_stats.heartbeats_scheduled;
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

    if (!pending_scripts.empty()) {
        execute_owned_script_batch(rt, runtime.script_budget, pending_scripts, out_stats.scripts);
    }
    if (out_timings) {
        out_timings->s6b_scripts_heartbeats_ns = elapsed_ns(s6b_start, SteadyClock::now());
    }

    // Publish combat attack events into the attacker's area event queue.
    const auto s7_start = now_if();
    for (const auto& atk : runtime.world.combat_scheduler.recent_attacks) {
        ++out_stats.attacks_resolved;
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
                                                           .flags = atk.killing_blow ? uint16_t{1} : uint16_t{0},
                                                       });
            // Mark target pose dirty so next 20 Hz Lane A frame carries updated HP/dead flag.
            const auto it = area.actor_index_by_handle.find(atk.target.to_ull());
            if (it != area.actor_index_by_handle.end() && it->second < area.poses.size()) {
                mark_sim_actor_pose_dirty(area, it->second);
            }
            break;
        }
    }

    // S7: Sync dead flags from ObjectVitalsState and drain dirty propsets into Lane B events.
    for (size_t slot = 0; slot < area_slots; ++slot) {
        auto& area = runtime.world.areas[slot];
        if (!area.occupied) {
            continue;
        }
        for (uint32_t i = 0; i < area.actor_handles.size(); ++i) {
            const auto* vitals = components.find_vitals(area.actor_handles[i]);
            if (!vitals) {
                continue;
            }
            const bool dead = vitals->hp_current <= 0;
            const bool was_dead = (area.poses[i].flags & pose_flag_dead) != 0;
            if (dead != was_dead) {
                if (dead) {
                    area.poses[i].flags |= pose_flag_dead;
                } else {
                    area.poses[i].flags = static_cast<uint16_t>(area.poses[i].flags & ~pose_flag_dead);
                }
                mark_sim_actor_pose_dirty(area, i);
            }
        }
    }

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
    const bool on_cadence = force_all || (tick % stride == 0);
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
        const bool baseline = session.needs_pose_baseline;

        auto& frame = out_frames[i];
        frame.world = runtime.world.incarnation;
        frame.tick = tick;
        frame.area = area->area_handle;
        frame.flags = static_cast<uint8_t>((baseline ? sim_pose_frame_flag_baseline : 0u)
            | (runtime.world.clock.paused ? sim_pose_frame_flag_paused : 0u));

        absl::flat_hash_set<uint64_t> next_visible;
        next_visible.reserve(std::min<size_t>(area->actor_handles.size(), sim_pose_frame_actor_limit));

        for (size_t a = 0; a < area->actor_handles.size() && frame.actors.size() < sim_pose_frame_actor_limit; ++a) {
            const auto& pose = area->poses[a];
            const float dx = pose.position.x - viewer_pos.x;
            const float dy = pose.position.y - viewer_pos.y;
            if (dx * dx + dy * dy > aoi_r2) {
                continue;
            }
            const ObjectHandle h = area->actor_handles[a];
            const uint64_t key = h.to_ull();
            next_visible.insert(key);

            const bool newly_visible = !session.visible_actors.contains(key);
            const bool dirty = (pose.flags & pose_flag_dirty) != 0;
            if (!baseline && !newly_visible && !dirty) {
                continue;
            }

            int32_t hp_cur = 0;
            int32_t hp_max = 0;
            if (const auto* vitals = components.find_vitals(h)) {
                hp_cur = vitals->hp_current;
                hp_max = vitals->hp_max;
            }

            frame.actors.push_back(SimPoseWireRow{
                .actor = h,
                .position = pose.position,
                .yaw = pose.yaw,
                .speed = pose.speed,
                .locomotion = pose.locomotion,
                .pose_flags = pose.flags,
                .action_kind = static_cast<uint8_t>(area->actions[a].kind),
                .action_phase = static_cast<uint8_t>(area->actions[a].phase),
                .hp_current = hp_cur,
                .hp_max = hp_max,
            });
        }

        // Emit explicit removals for actors that left this session's AOI or despawned.
        for (const uint64_t prev_key : session.visible_actors) {
            if (!next_visible.contains(prev_key) && frame.removed.size() < sim_pose_frame_removed_limit) {
                frame.removed.push_back(ObjectHandle::from_ull(prev_key));
            }
        }
        std::sort(frame.removed.begin(), frame.removed.end(),
            [](ObjectHandle a, ObjectHandle b) noexcept { return a.to_ull() < b.to_ull(); });

        session.visible_actors = std::move(next_visible);
        session.needs_pose_baseline = false;

        if (baseline || !frame.actors.empty() || !frame.removed.empty()) {
            out_has_frame[i] = 1;
        }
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

bool collect_sim_event_batches(const SimRuntime& runtime,
    std::span<const uint32_t> session_indices,
    std::span<SimEventBatch> out_batches,
    std::span<uint8_t> out_has_batch)
{
    if (!runtime.initialized
        || session_indices.size() != out_batches.size()
        || session_indices.size() != out_has_batch.size()) {
        return false;
    }

    const uint64_t tick = runtime.world.clock.current_tick;
    for (size_t i = 0; i < session_indices.size(); ++i) {
        out_has_batch[i] = 0;
        out_batches[i] = SimEventBatch{};

        const uint32_t s = session_indices[i];
        if (s >= runtime.sessions.size() || s >= runtime.world.session_controls.size()) {
            continue;
        }

        auto& batch = out_batches[i];
        batch.world = runtime.world.incarnation;
        batch.tick = tick;

        if (s < runtime.peer_events.size()) {
            for (const auto& ev : runtime.peer_events[s]) {
                if (batch.events.size() >= sim_event_batch_limit) { break; }
                batch.events.push_back(ev);
            }
        }

        const auto& binding = runtime.world.session_controls[s];
        if (binding.bound()) {
            if (const auto* area = find_sim_area(runtime.world, binding.area)) {
                batch.area = area->area_handle;
                if (binding.area.slot < runtime.area_events.size()) {
                    for (const auto& ev : runtime.area_events[binding.area.slot]) {
                        if (batch.events.size() >= sim_event_batch_limit) { break; }
                        batch.events.push_back(ev);
                    }
                }
            }
        }

        if (!batch.events.empty()) {
            out_has_batch[i] = 1;
        }
    }

    return true;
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

} // namespace nw::server
