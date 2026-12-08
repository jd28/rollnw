#include "live_session.hpp"

#include <nw/server/protocol.hpp>
#include <nw/server/protocol_json.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace nw::toolset {
namespace {

constexpr float k_pi = 3.14159265358979323846f;
constexpr float k_two_pi = 6.28318530717958647692f;
constexpr float k_axis_epsilon = 1e-4f;

[[nodiscard]] bool finite_vec2(glm::vec2 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y);
}

[[nodiscard]] bool finite_vec3(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] float wrap_radians(float angle) noexcept
{
    if (!std::isfinite(angle)) {
        return 0.0f;
    }
    float wrapped = std::fmod(angle + k_pi, k_two_pi);
    if (wrapped < 0.0f) {
        wrapped += k_two_pi;
    }
    return wrapped - k_pi;
}

[[nodiscard]] float lerp_angle_shortest(float from, float to, float t) noexcept
{
    const float delta = wrap_radians(to - from);
    return wrap_radians(from + delta * t);
}

[[nodiscard]] glm::vec2 clamp_unit_axis(glm::vec2 axis) noexcept
{
    const float len_sq = axis.x * axis.x + axis.y * axis.y;
    if (len_sq > 1.0f) {
        return axis / std::sqrt(len_sq);
    }
    return axis;
}

void remove_actor_by_handle(LivePlaySession& session, ObjectHandle handle) noexcept
{
    if (handle == ObjectHandle{}) {
        return;
    }
    const auto it = session.actor_index_by_handle.find(handle.to_ull());
    if (it == session.actor_index_by_handle.end()) {
        return;
    }
    const uint32_t idx = it->second;
    session.actor_index_by_handle.erase(it);
    const size_t last = session.actors.size() - 1;
    if (idx != last) {
        session.actors[idx] = session.actors[last];
        session.actor_index_by_handle[session.actors[idx].actor.to_ull()] = idx;
    }
    session.actors.pop_back();
}

void push_recent_event(LivePlaySession& session, uint64_t tick, ObjectHandle area, const server::SimEventRow& ev)
{
    while (session.recent_events.size() >= live_recent_event_limit) {
        session.recent_events.pop_front();
    }
    session.recent_events.push_back(LiveRecordedEvent{
        .tick = tick,
        .area = area,
        .event = ev,
    });
}

bool enqueue_discrete_command(LivePlaySession& session, const server::SimCommand& cmd, LiveCommandBuildStats& stats)
{
    if (session.pending_commands.size() >= live_pending_command_limit) {
        ++stats.rejected_overflow;
        return false;
    }
    session.pending_commands.push_back(cmd);
    ++stats.enqueued;
    return true;
}

bool valid_discrete_action_kind(server::SimCommandKind kind) noexcept
{
    using server::SimCommandKind;
    switch (kind) {
    case SimCommandKind::move_to:
    case SimCommandKind::cancel_action:
    case SimCommandKind::pickup_item:
    case SimCommandKind::drop_item:
    case SimCommandKind::equip_item:
    case SimCommandKind::unequip_item:
    case SimCommandKind::move_inventory:
    case SimCommandKind::attack_target:
    case SimCommandKind::stop_attack:
    case SimCommandKind::use_ability:
    case SimCommandKind::interact_door:
    case SimCommandKind::interact_placeable:
    case SimCommandKind::start_conversation:
    case SimCommandKind::select_conversation_reply:
    case SimCommandKind::abort_conversation:
        return true;
    default:
        return false;
    }
}

bool parse_run_mode(std::string_view text, server::RunMode& out) noexcept
{
    if (text == "live") {
        out = server::RunMode::live_game;
        return true;
    }
    if (text == "preview") {
        out = server::RunMode::preview_game;
        return true;
    }
    if (text == "edit") {
        out = server::RunMode::edit_workspace;
        return true;
    }
    return false;
}

} // namespace

void reset_live_session(LivePlaySession& session) noexcept
{
    session.phase = LiveSessionPhase::disconnected;
    session.diagnostic.clear();
    session.dependencies = {};
    session.world = 0;
    session.controlled_actor = ObjectHandle{};
    session.area_handle = ObjectHandle{};
    session.run_mode = server::RunMode::live_game;
    session.area_resref.clear();
    session.area_document_id = 0;
    session.catalog_generation = 0;
    session.paused = false;

    session.actors.clear();
    session.actor_index_by_handle.clear();
    session.last_pose_tick = 0;
    session.has_pose_tick = false;

    session.doors.clear();
    session.door_slot_by_index.clear();

    session.recent_events.clear();
    session.last_event_tick = 0;
    session.has_event_tick = false;
    session.resync_in_progress = false;

    session.active_conversation.reset();
    session.last_conversation_tick = 0;
    session.has_conversation_tick = false;

    session.active_journal.reset();
    session.last_journal_tick = 0;
    session.has_journal_tick = false;

    session.area_view.reset();

    session.next_command_sequence = 1;
    session.pending_commands.clear();
    session.pending_move_axis.reset();
    session.last_move_axis_nonzero = false;
}

void fail_live_session(LivePlaySession& session, std::string diagnostic)
{
    session.phase = LiveSessionPhase::failed;
    session.diagnostic = std::move(diagnostic);
}

bool apply_live_session_ready_json(LivePlaySession& session, std::string_view json_bytes, std::string& error)
{
    error.clear();
    nlohmann::json doc;
    if (!server::detail::read_json(json_bytes, doc) || !doc.is_object()) {
        error = "Invalid session_ready JSON";
        return false;
    }
    if (!doc.contains("version") || !doc["version"].is_number_unsigned()
        || doc["version"].get<uint64_t>() != server::protocol_version) {
        error = "Unsupported protocol version in session_ready";
        return false;
    }
    if (!doc.contains("kind") || !doc["kind"].is_string()
        || doc["kind"].get_ref<const std::string&>() != "session_ready") {
        error = "Expected session_ready message";
        return false;
    }
    uint64_t parsed_world = 0;
    if (!doc.contains("world") || !server::detail::identity(doc["world"], parsed_world) || parsed_world == 0) {
        error = "Invalid world in session_ready";
        return false;
    }
    if (session.dependencies.world != 0 && parsed_world != session.dependencies.world) {
        error = "session_ready world mismatches module_dependencies world";
        return false;
    }

    server::RunMode parsed_mode = server::RunMode::live_game;
    if (!doc.contains("run_mode") || !doc["run_mode"].is_string()
        || !parse_run_mode(doc["run_mode"].get_ref<const std::string&>(), parsed_mode)) {
        error = "Invalid or missing run_mode in session_ready";
        return false;
    }
    if (parsed_mode == server::RunMode::edit_workspace) {
        error = "Server is in edit mode; live or preview mode is required";
        return false;
    }

    ObjectHandle parsed_actor{};
    if (doc.contains("actor")) {
        uint64_t raw_actor = 0;
        if (!server::detail::identity(doc["actor"], raw_actor)) {
            error = "Invalid actor handle in session_ready";
            return false;
        }
        parsed_actor = ObjectHandle::from_ull(raw_actor);
    }

    ObjectHandle parsed_area{};
    if (doc.contains("area")) {
        uint64_t raw_area = 0;
        if (!server::detail::identity(doc["area"], raw_area)) {
            error = "Invalid area handle in session_ready";
            return false;
        }
        parsed_area = ObjectHandle::from_ull(raw_area);
    }

    std::string parsed_area_resref;
    if (doc.contains("area_resref")) {
        if (!doc["area_resref"].is_string()) {
            error = "Invalid area_resref in session_ready";
            return false;
        }
        parsed_area_resref = doc["area_resref"].get<std::string>();
    }

    uint32_t parsed_area_doc_id = 0;
    if (doc.contains("area_document_id")) {
        if (!server::detail::number(doc["area_document_id"], parsed_area_doc_id)) {
            error = "Invalid area_document_id in session_ready";
            return false;
        }
    }

    uint64_t parsed_catalog_gen = 0;
    if (doc.contains("catalog_generation")) {
        if (!doc["catalog_generation"].is_number_unsigned()) {
            error = "Invalid catalog_generation in session_ready";
            return false;
        }
        parsed_catalog_gen = doc["catalog_generation"].get<uint64_t>();
    }

    session.world = parsed_world;
    session.run_mode = parsed_mode;
    session.controlled_actor = parsed_actor;
    session.area_handle = parsed_area;
    session.area_resref = std::move(parsed_area_resref);
    session.area_document_id = parsed_area_doc_id;
    session.catalog_generation = parsed_catalog_gen;
    session.phase = LiveSessionPhase::ready;
    session.diagnostic.clear();
    return true;
}

const LiveActorState* find_live_actor(const LivePlaySession& session, ObjectHandle actor) noexcept
{
    if (actor == ObjectHandle{}) {
        return nullptr;
    }
    const auto it = session.actor_index_by_handle.find(actor.to_ull());
    if (it == session.actor_index_by_handle.end() || it->second >= session.actors.size()) {
        return nullptr;
    }
    return &session.actors[it->second];
}

const LiveDoorState* find_live_door(const LivePlaySession& session, uint32_t door_index) noexcept
{
    const auto it = session.door_slot_by_index.find(door_index);
    if (it == session.door_slot_by_index.end() || it->second >= session.doors.size()) {
        return nullptr;
    }
    return &session.doors[it->second];
}

LiveIngestStats apply_live_pose_frames(LivePlaySession& session,
    std::span<const server::SimPoseFrame> frames,
    double receive_time_s)
{
    LiveIngestStats stats{};
    if (!std::isfinite(receive_time_s)) {
        stats.dropped_invalid = frames.size();
        return stats;
    }

    for (const auto& frame : frames) {
        if (frame.world == 0 || (session.world != 0 && frame.world != session.world)) {
            ++stats.dropped_invalid;
            continue;
        }
        const bool is_baseline = (frame.flags & server::sim_pose_frame_flag_baseline) != 0;
        if (session.has_pose_tick) {
            if (frame.tick < session.last_pose_tick
                || (frame.tick == session.last_pose_tick && !is_baseline)) {
                ++stats.dropped_stale;
                continue;
            }
        }

        if (is_baseline) {
            session.actors.clear();
            session.actor_index_by_handle.clear();
            if (frame.area != ObjectHandle{}) {
                session.area_handle = frame.area;
            }
            session.resync_in_progress = false;
        }

        for (const auto& row : frame.actors) {
            if (row.actor == ObjectHandle{} || !finite_vec3(row.position)
                || !std::isfinite(row.yaw) || !std::isfinite(row.speed)) {
                continue;
            }
            const uint64_t key = row.actor.to_ull();
            const auto it = session.actor_index_by_handle.find(key);
            if (it != session.actor_index_by_handle.end()) {
                auto& state = session.actors[it->second];
                if (state.has_pose_sample) {
                    state.previous = state.current;
                    state.previous_tick = state.current_tick;
                    state.previous_time_s = state.current_time_s;
                    state.has_previous = true;
                } else {
                    state.previous = row;
                    state.previous_tick = frame.tick;
                    state.previous_time_s = receive_time_s;
                    state.has_previous = false;
                }
                state.current = row;
                state.current_tick = frame.tick;
                state.current_time_s = receive_time_s;
                state.has_pose_sample = true;
            } else if (session.actors.size() < live_max_replicated_actors) {
                const auto idx = static_cast<uint32_t>(session.actors.size());
                session.actors.push_back(LiveActorState{
                    .actor = row.actor,
                    .previous = row,
                    .current = row,
                    .previous_tick = frame.tick,
                    .current_tick = frame.tick,
                    .previous_time_s = receive_time_s,
                    .current_time_s = receive_time_s,
                    .has_previous = false,
                    .has_pose_sample = true,
                });
                session.actor_index_by_handle.emplace(key, idx);
            }
        }

        for (const ObjectHandle removed : frame.removed) {
            remove_actor_by_handle(session, removed);
        }

        session.paused = (frame.flags & server::sim_pose_frame_flag_paused) != 0;
        session.last_pose_tick = frame.tick;
        session.has_pose_tick = true;
        ++stats.applied;
    }

    return stats;
}

LiveIngestStats apply_live_event_batches(LivePlaySession& session,
    std::span<const server::SimEventBatch> batches)
{
    LiveIngestStats stats{};
    for (const auto& batch : batches) {
        if (batch.world == 0 || (session.world != 0 && batch.world != session.world)) {
            ++stats.dropped_invalid;
            continue;
        }
        if (session.has_event_tick && batch.tick < session.last_event_tick) {
            ++stats.dropped_stale;
            continue;
        }

        for (const auto& ev : batch.events) {
            switch (ev.kind) {
            case server::SimEventKind::resync_required:
                session.resync_in_progress = true;
                session.actors.clear();
                session.actor_index_by_handle.clear();
                session.doors.clear();
                session.door_slot_by_index.clear();
                if (ev.target != ObjectHandle{}) {
                    session.area_handle = ev.target;
                }
                break;

            case server::SimEventKind::door_state_changed: {
                if (ev.value0 >= 0 && ev.value1 >= 0 && ev.value1 <= 2 && finite_vec3(ev.point)) {
                    const auto door_idx = static_cast<uint32_t>(ev.value0);
                    const auto door_state = static_cast<nav::NavDoorState>(ev.value1);
                    const uint8_t side = (ev.value2 == 1) ? 1u : 0u;
                    const auto it = session.door_slot_by_index.find(door_idx);
                    if (it != session.door_slot_by_index.end()) {
                        auto& slot = session.doors[it->second];
                        if (ev.target != ObjectHandle{}) {
                            slot.door = ev.target;
                        }
                        slot.state = door_state;
                        slot.side = side;
                        slot.position = ev.point;
                    } else if (session.doors.size() < live_max_replicated_doors) {
                        const auto slot_idx = static_cast<uint32_t>(session.doors.size());
                        session.doors.push_back(LiveDoorState{
                            .door = ev.target,
                            .door_index = door_idx,
                            .state = door_state,
                            .side = side,
                            .position = ev.point,
                        });
                        session.door_slot_by_index.emplace(door_idx, slot_idx);
                    }
                }
                break;
            }

            case server::SimEventKind::actor_entered: {
                if (ev.source != ObjectHandle{} && finite_vec3(ev.point)) {
                    const uint64_t key = ev.source.to_ull();
                    const auto it = session.actor_index_by_handle.find(key);
                    if (it != session.actor_index_by_handle.end()) {
                        auto& state = session.actors[it->second];
                        state.current.hp_current = ev.value0;
                        state.current.hp_max = ev.value1;
                        state.current.pose_flags = static_cast<uint16_t>(ev.value2 & 0xFFFF);
                        state.current.locomotion = ev.flags;
                    } else if (session.actors.size() < live_max_replicated_actors) {
                        server::SimPoseWireRow row{};
                        row.actor = ev.source;
                        row.position = ev.point;
                        row.locomotion = ev.flags;
                        row.pose_flags = static_cast<uint16_t>(ev.value2 & 0xFFFF);
                        row.hp_current = ev.value0;
                        row.hp_max = ev.value1;
                        const auto idx = static_cast<uint32_t>(session.actors.size());
                        session.actors.push_back(LiveActorState{
                            .actor = ev.source,
                            .previous = row,
                            .current = row,
                            .previous_tick = batch.tick,
                            .current_tick = batch.tick,
                            .previous_time_s = 0.0,
                            .current_time_s = 0.0,
                            .has_previous = false,
                        });
                        session.actor_index_by_handle.emplace(key, idx);
                    }
                }
                break;
            }

            case server::SimEventKind::actor_left:
                remove_actor_by_handle(session, ev.source);
                break;

            default:
                break;
            }

            push_recent_event(session, batch.tick, batch.area, ev);
        }

        session.last_event_tick = batch.tick;
        session.has_event_tick = true;
        ++stats.applied;
    }

    return stats;
}

LiveIngestStats apply_live_conversation_snapshots(LivePlaySession& session,
    std::span<const server::SimConversationSnapshot> snapshots)
{
    LiveIngestStats stats{};
    for (const auto& snap : snapshots) {
        if (snap.world == 0 || (session.world != 0 && snap.world != session.world)) {
            ++stats.dropped_invalid;
            continue;
        }
        if (session.has_conversation_tick && snap.tick < session.last_conversation_tick) {
            ++stats.dropped_stale;
            continue;
        }
        session.active_conversation = snap;
        session.last_conversation_tick = snap.tick;
        session.has_conversation_tick = true;
        ++stats.applied;
    }
    return stats;
}

LiveIngestStats apply_live_journal_snapshots(LivePlaySession& session,
    std::span<const server::SimJournalSnapshot> snapshots)
{
    LiveIngestStats stats{};
    for (const auto& snap : snapshots) {
        if (snap.world == 0 || (session.world != 0 && snap.world != session.world)) {
            ++stats.dropped_invalid;
            continue;
        }
        if (session.has_journal_tick && snap.tick < session.last_journal_tick) {
            ++stats.dropped_stale;
            continue;
        }
        session.active_journal = snap;
        session.last_journal_tick = snap.tick;
        session.has_journal_tick = true;
        ++stats.applied;
    }
    return stats;
}

size_t sample_interpolated_live_poses(const LivePlaySession& session,
    double render_time_s,
    std::span<LiveActorRenderPose> output) noexcept
{
    if (!std::isfinite(render_time_s)) {
        return 0;
    }
    const size_t count = std::min(session.actors.size(), output.size());
    for (size_t i = 0; i < count; ++i) {
        const auto& actor = session.actors[i];
        float t = 1.0f;
        if (actor.has_previous && actor.current_time_s > actor.previous_time_s) {
            const double alpha = (render_time_s - actor.previous_time_s)
                / (actor.current_time_s - actor.previous_time_s);
            t = static_cast<float>(std::clamp(alpha, 0.0, 1.0));
        }

        const glm::vec3 pos = actor.has_previous
            ? (actor.previous.position + (actor.current.position - actor.previous.position) * t)
            : actor.current.position;
        const float yaw = actor.has_previous
            ? lerp_angle_shortest(actor.previous.yaw, actor.current.yaw, t)
            : wrap_radians(actor.current.yaw);
        const float speed = actor.has_previous
            ? (actor.previous.speed + (actor.current.speed - actor.previous.speed) * t)
            : actor.current.speed;

        output[i] = LiveActorRenderPose{
            .actor = actor.actor,
            .position = pos,
            .yaw = yaw,
            .speed = speed,
            .locomotion = actor.current.locomotion,
            .pose_flags = actor.current.pose_flags,
            .action_kind = actor.current.action_kind,
            .action_phase = actor.current.action_phase,
            .hp_current = actor.current.hp_current,
            .hp_max = actor.current.hp_max,
        };
    }
    return count;
}

LiveCommandBuildStats enqueue_live_preview_inputs(LivePlaySession& session,
    std::span<const PreviewInputSample> samples)
{
    LiveCommandBuildStats stats{};
    if (session.controlled_actor == ObjectHandle{}) {
        stats.rejected_invalid = samples.size();
        return stats;
    }

    for (const auto& sample : samples) {
        if (!finite_vec2(sample.move_axis) || !std::isfinite(sample.turn_axis)
            || ((sample.flags & preview_input_click_target) != 0 && !finite_vec3(sample.click_target))) {
            ++stats.rejected_invalid;
            continue;
        }

        if ((sample.flags & preview_input_cancel) != 0) {
            enqueue_discrete_command(session, server::SimCommand{
                                                  .actor = session.controlled_actor,
                                                  .kind = server::SimCommandKind::cancel_action,
                                              },
                stats);
        }

        if ((sample.flags & preview_input_click_target) != 0) {
            enqueue_discrete_command(session, server::SimCommand{
                                                  .actor = session.controlled_actor,
                                                  .point = sample.click_target,
                                                  .kind = server::SimCommandKind::move_to,
                                                  .flags = server::sim_command_flag_has_point,
                                              },
                stats);
        }

        if ((sample.flags & preview_input_click_door) != 0) {
            if (sample.door_index == UINT32_MAX
                || sample.door_index > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
                ++stats.rejected_invalid;
            } else {
                enqueue_discrete_command(session, server::SimCommand{
                                                      .actor = session.controlled_actor,
                                                      .param0 = static_cast<int32_t>(sample.door_index),
                                                      .param1 = -1,
                                                      .param2 = 0,
                                                      .kind = server::SimCommandKind::interact_door,
                                                  },
                    stats);
            }
        }

        if ((sample.flags & preview_input_item_action) != 0) {
            server::SimCommand item_cmd{};
            item_cmd.actor = session.controlled_actor;
            item_cmd.target = sample.item_action.item;
            bool valid_item = true;
            switch (sample.item_action.action) {
            case gameplay::ActionKind::pickup:
                item_cmd.kind = server::SimCommandKind::pickup_item;
                valid_item = item_cmd.target != ObjectHandle{};
                break;
            case gameplay::ActionKind::drop:
                item_cmd.kind = server::SimCommandKind::drop_item;
                valid_item = item_cmd.target != ObjectHandle{};
                break;
            case gameplay::ActionKind::equip:
                item_cmd.kind = server::SimCommandKind::equip_item;
                item_cmd.param0 = sample.item_action.slot;
                valid_item = item_cmd.target != ObjectHandle{};
                break;
            case gameplay::ActionKind::unequip:
                item_cmd.kind = server::SimCommandKind::unequip_item;
                item_cmd.param0 = sample.item_action.slot;
                item_cmd.param1 = server::pack_sim_inventory_cell(
                    sample.item_action.inventory_cell.page,
                    sample.item_action.inventory_cell.row,
                    sample.item_action.inventory_cell.col);
                valid_item = item_cmd.target != ObjectHandle{} || item_cmd.param0 >= 0;
                break;
            case gameplay::ActionKind::move_inventory:
                item_cmd.kind = server::SimCommandKind::move_inventory;
                item_cmd.param1 = server::pack_sim_inventory_cell(
                    sample.item_action.inventory_cell.page,
                    sample.item_action.inventory_cell.row,
                    sample.item_action.inventory_cell.col);
                valid_item = item_cmd.target != ObjectHandle{};
                break;
            case gameplay::ActionKind::cancel:
                item_cmd.kind = server::SimCommandKind::cancel_action;
                item_cmd.target = ObjectHandle{};
                break;
            default:
                valid_item = false;
                break;
            }
            if (valid_item) {
                enqueue_discrete_command(session, item_cmd, stats);
            } else {
                ++stats.rejected_invalid;
            }
        }

        const glm::vec2 clamped_move = clamp_unit_axis(sample.move_axis);
        const float clamped_turn = std::clamp(sample.turn_axis, -1.0f, 1.0f);
        const bool nonzero = std::abs(clamped_move.x) > k_axis_epsilon
            || std::abs(clamped_move.y) > k_axis_epsilon
            || std::abs(clamped_turn) > k_axis_epsilon;

        if (nonzero || session.pending_move_axis.has_value() || session.last_move_axis_nonzero) {
            if (session.pending_move_axis.has_value()) {
                ++stats.coalesced_moves;
            } else {
                ++stats.enqueued;
            }
            session.pending_move_axis = server::SimCommand{
                .actor = session.controlled_actor,
                .point = {clamped_move.x, clamped_move.y, clamped_turn},
                .kind = server::SimCommandKind::move_axis,
            };
            session.last_move_axis_nonzero = nonzero;
        }
    }

    return stats;
}

LiveCommandBuildStats enqueue_live_actions(LivePlaySession& session,
    std::span<const LiveActionRequest> actions)
{
    LiveCommandBuildStats stats{};
    if (session.controlled_actor == ObjectHandle{}) {
        stats.rejected_invalid = actions.size();
        return stats;
    }

    for (const auto& action : actions) {
        if (!valid_discrete_action_kind(action.kind) || !finite_vec3(action.point)) {
            ++stats.rejected_invalid;
            continue;
        }
        server::SimCommand cmd{
            .actor = session.controlled_actor,
            .target = action.target,
            .point = action.point,
            .param0 = action.param0,
            .param1 = action.param1,
            .param2 = action.param2,
            .kind = action.kind,
            .flags = action.flags,
        };
        if (cmd.kind == server::SimCommandKind::move_to) {
            cmd.flags |= server::sim_command_flag_has_point;
        }
        enqueue_discrete_command(session, cmd, stats);
    }

    return stats;
}

size_t drain_live_command_packets(LivePlaySession& session,
    std::span<server::SimCommandPacket> output)
{
    if (session.world == 0 || output.empty()) {
        return 0;
    }

    size_t written = 0;
    while (written < output.size()
        && (session.pending_move_axis.has_value() || !session.pending_commands.empty())) {
        server::SimCommandPacket packet{};
        packet.world = session.world;
        packet.commands.reserve(server::sim_command_batch_limit);

        if (session.pending_move_axis.has_value()) {
            server::SimCommand move_cmd = *session.pending_move_axis;
            session.pending_move_axis.reset();
            move_cmd.sequence = session.next_command_sequence++;
            packet.commands.push_back(move_cmd);
        }

        while (!session.pending_commands.empty()
            && packet.commands.size() < server::sim_command_batch_limit) {
            server::SimCommand cmd = session.pending_commands.front();
            session.pending_commands.pop_front();
            cmd.sequence = session.next_command_sequence++;
            packet.commands.push_back(cmd);
        }

        if (!packet.commands.empty()) {
            output[written++] = std::move(packet);
        }
    }

    return written;
}

} // namespace nw::toolset
