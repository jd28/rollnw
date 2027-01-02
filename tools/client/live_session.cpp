#include "live_session.hpp"

#include <nw/objects/scale.hpp>

#include <nw/gameplay/actions.hpp>
#include <nw/gameplay/conversation.hpp>
#include <nw/log.hpp>
#include <nw/rules/combat.hpp>
#include <nw/server/protocol.hpp>
#include <nw/server/protocol_json.hpp>
#include <nw/server/sim_world.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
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
    session.pending_equipment_visuals.erase(handle.to_ull());
    if (handle == session.controlled_actor) { session.active_spells.clear(); }
    std::erase_if(session.effect_visuals, [handle](const auto& row) { return row.target == handle; });
    const auto it = session.actor_index_by_handle.find(handle.to_ull());
    if (it == session.actor_index_by_handle.end()) {
        return;
    }
    const uint32_t idx = it->second;
    if (handle == session.attack_target) { session.attack_target = ObjectHandle{}; }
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

bool dead_pose(const server::SimPoseWireRow& pose) noexcept
{
    return (pose.pose_flags & server::pose_flag_dead) || (pose.hp_max > 0 && pose.hp_current <= 0);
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
    case SimCommandKind::loot:
    case SimCommandKind::use_item:
    case SimCommandKind::inspect_item:
    case SimCommandKind::bind_quickslot:
    case SimCommandKind::stack_item:
    case SimCommandKind::equipment_visibility:
    case SimCommandKind::inventory_page:
    case SimCommandKind::respawn:
    case SimCommandKind::attack_target:
    case SimCommandKind::stop_attack:
    case SimCommandKind::use_ability:
    case SimCommandKind::interact_door:
    case SimCommandKind::interact_placeable:
    case SimCommandKind::start_conversation:
    case SimCommandKind::select_conversation_reply:
    case SimCommandKind::abort_conversation:
    case SimCommandKind::dm_jump_area:
    case SimCommandKind::dm_set_paused:
    case SimCommandKind::dm_possess:
    case SimCommandKind::dm_set_vitals:
        return true;
    default:
        return false;
    }
}

bool parse_session_role(std::string_view text, server::SimSessionRole& out) noexcept
{
    if (text == "player") {
        out = server::SimSessionRole::player;
        return true;
    }
    if (text == "dm") {
        out = server::SimSessionRole::dm;
        return true;
    }
    return false;
}

bool parse_json_u64_handle(const nlohmann::json& value, uint64_t& out) noexcept
{
    if (value.is_number_unsigned()) {
        out = value.get<uint64_t>();
        return true;
    }
    return server::detail::identity(value, out);
}

bool parse_dm_area_entry_json(const nlohmann::json& entry, LiveDmAreaEntry& out, std::string& error)
{
    if (!entry.is_object()) {
        error = "Invalid area entry in DM area catalog";
        return false;
    }
    uint32_t slot = UINT32_MAX;
    uint64_t raw_handle = 0;
    uint32_t doc_id = 0;
    if (!entry.contains("area_slot") || !server::detail::number(entry["area_slot"], slot)
        || !entry.contains("area_handle") || !parse_json_u64_handle(entry["area_handle"], raw_handle)
        || !entry.contains("area_resref") || !entry["area_resref"].is_string()
        || !entry.contains("area_document_id") || !server::detail::number(entry["area_document_id"], doc_id)) {
        error = "Malformed area entry in DM area catalog";
        return false;
    }
    std::string area_name;
    if (entry.contains("area_name")) {
        if (!entry["area_name"].is_string()) {
            error = "Malformed area_name in DM area catalog";
            return false;
        }
        area_name = entry["area_name"].get<std::string>();
    }
    out = LiveDmAreaEntry{
        .area_slot = slot,
        .area_handle = ObjectHandle::from_ull(raw_handle),
        .area_resref = entry["area_resref"].get<std::string>(),
        .area_name = std::move(area_name),
        .area_document_id = doc_id,
    };
    return true;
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

void clear_live_dialogue(LivePlaySession& session)
{
    session.active_conversation.reset();
    session.observed_reply.clear();
    session.dialogue_history.clear();
    session.last_conversation_tick = 0;
    session.has_conversation_tick = false;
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
    session.role = server::SimSessionRole::player;
    session.module_time = {};
    session.dm_areas.clear();
    session.possessing = false;
    session.area_resref.clear();
    session.area_document_id = 0;
    session.current_area_slot = UINT32_MAX;
    session.catalog_generation = 0;
    session.area_switch_generation = 0;
    session.pending_area_view_reload = false;
    session.paused = false;

    session.actors.clear();
    session.actor_index_by_handle.clear();
    session.last_pose_tick = 0;
    session.has_pose_tick = false;

    session.doors.clear();
    session.open_containers.clear();
    session.door_slot_by_index.clear();

    session.recent_events.clear();
    session.outcomes = {};
    session.pending_visuals.clear();
    session.effect_visuals.clear();
    session.active_spells.clear();
    session.pending_heal = 0;
    session.respawn = LiveRespawnState::ready;
    session.attack_target = ObjectHandle{};
    session.item_transfers.clear();
    session.inventory.reset();
    session.loot.reset();
    session.loot_sequence = 0;
    session.item_inspection = {};
    session.pending_equipment_visuals.clear();
    session.last_event_tick = 0;
    session.has_event_tick = false;
    session.resync_in_progress = false;

    clear_live_dialogue(session);

    session.active_journal.reset();
    session.last_journal_tick = 0;
    session.has_journal_tick = false;

    session.area_view.reset();
    session.area_view_ready = false;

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

    server::SimSessionRole parsed_role = server::SimSessionRole::player;
    if (doc.contains("role")) {
        if (!doc["role"].is_string()
            || !parse_session_role(doc["role"].get_ref<const std::string&>(), parsed_role)) {
            error = "Invalid role in session_ready";
            return false;
        }
    }

    ModuleTimeConfig parsed_module_time{};
    if (doc.contains("module_time")) {
        if (!doc["module_time"].is_object()) {
            error = "Invalid module_time in session_ready";
            return false;
        }
        const auto& time_doc = doc["module_time"];
        auto parse_u8_field = [&](const char* field, uint8_t& out) -> bool {
            if (!time_doc.contains(field)) {
                return true;
            }
            uint32_t value = 0;
            if (!server::detail::number(time_doc[field], value) || value > 255u) {
                error = std::string{"Invalid module_time."} + field + " in session_ready";
                return false;
            }
            out = static_cast<uint8_t>(value);
            return true;
        };
        if (!parse_u8_field("start_hour", parsed_module_time.start_hour)
            || !parse_u8_field("dawn_hour", parsed_module_time.dawn_hour)
            || !parse_u8_field("dusk_hour", parsed_module_time.dusk_hour)
            || !parse_u8_field("minutes_per_hour", parsed_module_time.minutes_per_hour)) {
            return false;
        }
        if (time_doc.contains("ticks_per_second")) {
            if (!time_doc["ticks_per_second"].is_number_unsigned()) {
                error = "Invalid module_time.ticks_per_second in session_ready";
                return false;
            }
            const uint64_t tps = time_doc["ticks_per_second"].get<uint64_t>();
            if (tps < 1u || tps > 1000u) {
                error = "Out-of-range module_time.ticks_per_second in session_ready";
                return false;
            }
            parsed_module_time.ticks_per_second = tps;
        }
    }
    parsed_module_time = parsed_module_time.normalized();

    std::vector<LiveDmAreaEntry> parsed_areas;
    if (doc.contains("areas")) {
        if (!doc["areas"].is_array() || doc["areas"].size() > live_max_dm_areas) {
            error = "Invalid areas list in session_ready";
            return false;
        }
        parsed_areas.reserve(doc["areas"].size());
        for (const auto& entry : doc["areas"]) {
            LiveDmAreaEntry parsed_entry{};
            if (!parse_dm_area_entry_json(entry, parsed_entry, error)) {
                return false;
            }
            parsed_areas.push_back(std::move(parsed_entry));
        }
    }

    uint32_t resolved_area_slot = UINT32_MAX;
    for (const auto& area : parsed_areas) {
        if (parsed_area != ObjectHandle{} && area.area_handle == parsed_area) {
            resolved_area_slot = area.area_slot;
            break;
        }
    }
    if (resolved_area_slot == UINT32_MAX && !parsed_area_resref.empty()) {
        for (const auto& area : parsed_areas) {
            if (area.area_resref == parsed_area_resref) {
                resolved_area_slot = area.area_slot;
                break;
            }
        }
    }

    if (session.world != parsed_world || session.controlled_actor != parsed_actor) {
        clear_live_dialogue(session);
    }
    session.world = parsed_world;
    session.run_mode = parsed_mode;
    session.role = parsed_role;
    session.module_time = parsed_module_time;
    LOG_F(INFO, "Live session module time: start={}h dawn={}h dusk={}h min/hr={} tps={}",
        parsed_module_time.start_hour, parsed_module_time.dawn_hour,
        parsed_module_time.dusk_hour, parsed_module_time.minutes_per_hour,
        parsed_module_time.ticks_per_second);
    session.dm_areas = std::move(parsed_areas);
    session.possessing = false;
    session.controlled_actor = parsed_actor;
    session.area_handle = parsed_area;
    session.area_resref = std::move(parsed_area_resref);
    session.area_document_id = parsed_area_doc_id;
    session.current_area_slot = resolved_area_slot;
    session.catalog_generation = parsed_catalog_gen;
    session.pending_area_view_reload = false;
    session.phase = LiveSessionPhase::ready;
    session.diagnostic.clear();
    return true;
}

bool apply_live_dm_areas_chunk_json(LivePlaySession& session, std::string_view json_bytes, std::string& error)
{
    error.clear();
    if (session.phase != LiveSessionPhase::ready || session.role != server::SimSessionRole::dm) {
        error = "Unexpected dm_areas_chunk for non-DM or unready session";
        return false;
    }
    nlohmann::json doc;
    if (!server::detail::read_json(json_bytes, doc) || !doc.is_object()) {
        error = "Invalid dm_areas_chunk JSON";
        return false;
    }
    if (!doc.contains("version") || !doc["version"].is_number_unsigned()
        || doc["version"].get<uint64_t>() != server::protocol_version) {
        error = "Unsupported protocol version in dm_areas_chunk";
        return false;
    }
    if (!doc.contains("kind") || !doc["kind"].is_string()
        || doc["kind"].get_ref<const std::string&>() != "dm_areas_chunk") {
        error = "Expected dm_areas_chunk message";
        return false;
    }
    uint64_t parsed_world = 0;
    if (!doc.contains("world") || !server::detail::identity(doc["world"], parsed_world)
        || parsed_world == 0 || parsed_world != session.world) {
        error = "World mismatch in dm_areas_chunk";
        return false;
    }
    if (!doc.contains("areas") || !doc["areas"].is_array()) {
        error = "Missing areas array in dm_areas_chunk";
        return false;
    }
    const auto& areas_json = doc["areas"];
    if (areas_json.size() > live_max_dm_areas
        || session.dm_areas.size() > live_max_dm_areas - areas_json.size()) {
        error = "dm_areas_chunk exceeds live_max_dm_areas";
        return false;
    }
    if (doc.contains("total")) {
        if (!doc["total"].is_number_unsigned() || doc["total"].get<uint64_t>() > live_max_dm_areas) {
            error = "Invalid total in dm_areas_chunk";
            return false;
        }
    }

    std::vector<LiveDmAreaEntry> parsed;
    parsed.reserve(areas_json.size());
    for (const auto& entry : areas_json) {
        LiveDmAreaEntry parsed_entry{};
        if (!parse_dm_area_entry_json(entry, parsed_entry, error)) {
            return false;
        }
        parsed.push_back(std::move(parsed_entry));
    }

    for (auto& entry : parsed) {
        const auto existing = std::ranges::find(session.dm_areas, entry.area_slot, &LiveDmAreaEntry::area_slot);
        if (existing != session.dm_areas.end()) {
            *existing = std::move(entry);
        } else {
            session.dm_areas.push_back(std::move(entry));
        }
    }

    if (session.current_area_slot == UINT32_MAX) {
        for (const auto& area : session.dm_areas) {
            if (session.area_handle != ObjectHandle{} && area.area_handle == session.area_handle) {
                session.current_area_slot = area.area_slot;
                break;
            }
        }
    }
    if (session.current_area_slot == UINT32_MAX && !session.area_resref.empty()) {
        for (const auto& area : session.dm_areas) {
            if (area.area_resref == session.area_resref) {
                session.current_area_slot = area.area_slot;
                break;
            }
        }
    }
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

bool live_conversation_active(const LivePlaySession& session) noexcept
{
    // The last snapshot stays available for history and late reply handling.
    return session.active_conversation && session.active_conversation->status == uint8_t(gameplay::ConversationStatus::active);
}

bool live_controlled_actor_dead(const LivePlaySession& session) noexcept
{
    const auto* actor = find_live_actor(session, session.controlled_actor);
    return actor && dead_pose(actor->current);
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

        const bool was_dead = live_controlled_actor_dead(session);
        if (is_baseline) {
            session.attack_target = ObjectHandle{};
            session.actors.clear();
            session.actor_index_by_handle.clear();
            if (frame.area != ObjectHandle{}) {
                session.area_handle = frame.area;
            }
            session.resync_in_progress = false;
            session.has_pose_clock_origin = false;
        } else if (session.area_handle != ObjectHandle{}
            && frame.area != ObjectHandle{}
            && frame.area != session.area_handle) {
            ++stats.dropped_stale;
            continue;
        }

        session.effect_visuals = frame.effect_visuals;
        session.active_spells = frame.active_spells;
        const uint64_t tps = (session.module_time.ticks_per_second >= 1u
                                 && session.module_time.ticks_per_second <= 1000u)
            ? session.module_time.ticks_per_second
            : uint64_t{60};
        const double server_time_s = static_cast<double>(frame.tick) / static_cast<double>(tps);
        const double raw_origin_s = receive_time_s - server_time_s;
        if (!session.has_pose_clock_origin
            || std::abs(raw_origin_s - session.pose_clock_origin_s) > 0.035) {
            session.pose_clock_origin_s = raw_origin_s;
            session.has_pose_clock_origin = true;
        } else {
            session.pose_clock_origin_s += (raw_origin_s - session.pose_clock_origin_s) * 0.05;
        }
        const double sample_time_s = session.pose_clock_origin_s + server_time_s;

        auto push_actor_history = [](LiveActorState& actor, const server::SimPoseWireRow& row,
                                      uint64_t tick, double time_s) {
            const LiveActorPoseSample sample{.pose = row, .tick = tick, .time_s = time_s};
            if (actor.history_count > 0 && actor.history[actor.history_count - 1].tick == tick) {
                actor.history[actor.history_count - 1] = sample;
                return;
            }
            if (actor.history_count < live_pose_history_capacity) {
                actor.history[actor.history_count++] = sample;
            } else {
                for (size_t k = 1; k < live_pose_history_capacity; ++k) {
                    actor.history[k - 1] = actor.history[k];
                }
                actor.history[live_pose_history_capacity - 1] = sample;
            }
        };

        for (const auto& row : frame.actors) {
            if (row.actor == ObjectHandle{} || !is_valid_scale(row.scale) || !finite_vec3(row.position)
                || !std::isfinite(row.yaw) || !std::isfinite(row.speed)) {
                continue;
            }
            if ((row.pose_flags & (server::sim_pose_flag_attack_target | server::pose_flag_dead)) == server::sim_pose_flag_attack_target
                && row.actor.type == ObjectType::creature && row.actor != session.controlled_actor) {
                session.attack_target = row.actor;
            } else if (session.attack_target == row.actor) {
                session.attack_target = ObjectHandle{};
            }
            const uint64_t key = row.actor.to_ull();
            const auto it = session.actor_index_by_handle.find(key);
            if (it != session.actor_index_by_handle.end()) {
                auto& state = session.actors[it->second];
                if (state.has_pose_sample) {
                    if (dead_pose(row) != dead_pose(state.current)) {
                        if (dead_pose(row)) {
                            state.death_tick = frame.tick;
                        } else {
                            // A respawn is a discontinuity even if the entry is
                            // only a few steps away from the body.
                            state.history_count = 0;
                            state.death_tick = state.windup_tick = state.swing_tick = state.reaction_tick = UINT64_MAX;
                            state.damage = {};
                            state.alternate_guard = false;
                            state.lethal = false;
                        }
                    }
                    state.previous = state.current;
                    state.previous_tick = state.current_tick;
                    state.previous_time_s = state.current_time_s;
                    state.has_previous = state.history_count != 0;
                } else {
                    state.previous = row;
                    state.previous_tick = frame.tick;
                    state.previous_time_s = sample_time_s;
                    state.has_previous = false;
                }
                if (row.action_phase == static_cast<uint8_t>(gameplay::ActionPhase::casting)
                    && (!state.has_pose_sample || state.current.action_phase != row.action_phase || row.cast.ability >= 0)) {
                    state.cast_applied = false;
                    state.cast_tick = frame.tick - std::min<uint64_t>(frame.tick, row.cast.elapsed_ticks);
                }
                state.current = row;
                state.current_tick = frame.tick;
                state.current_time_s = sample_time_s;
                state.has_pose_sample = true;
                push_actor_history(state, row, frame.tick, sample_time_s);
            } else if (session.actors.size() < live_max_replicated_actors) {
                const auto idx = static_cast<uint32_t>(session.actors.size());
                LiveActorState created{
                    .actor = row.actor,
                    .previous = row,
                    .current = row,
                    .previous_tick = frame.tick,
                    .current_tick = frame.tick,
                    .previous_time_s = sample_time_s,
                    .current_time_s = sample_time_s,
                    .has_previous = false,
                    .has_pose_sample = true,
                };
                if (row.action_phase == static_cast<uint8_t>(gameplay::ActionPhase::casting)) { created.cast_tick = frame.tick - std::min<uint64_t>(frame.tick, row.cast.elapsed_ticks); }
                push_actor_history(created, row, frame.tick, sample_time_s);
                session.actors.push_back(created);
                session.actor_index_by_handle.emplace(key, idx);
            }
        }

        for (const ObjectHandle removed : frame.removed) {
            remove_actor_by_handle(session, removed);
        }

        const bool dead = live_controlled_actor_dead(session);
        if (dead) { session.attack_target = ObjectHandle{}; }
        if (dead != was_dead) {
            session.respawn = LiveRespawnState::ready;
            session.pending_move_axis.reset();
            session.last_move_axis_nonzero = false;
            std::erase_if(session.pending_commands, [](const auto& cmd) { return !server::is_dm_command_kind(cmd.kind); });
            session.pending_heal = 0;
            if (!dead) { session.outcomes = {}; }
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
            case server::SimEventKind::attack_windup: {
                if (batch.area != session.area_handle || ev.status != static_cast<uint8_t>(server::Status::ok)
                    || ev.source.type != ObjectType::creature || ev.value0 < 0 || ev.value0 > UINT8_MAX) { break; }
                const auto src = session.actor_index_by_handle.find(ev.source.to_ull());
                if (src == session.actor_index_by_handle.end()) { break; }
                auto& actor = session.actors[src->second];
                if (ev.value0 == 0) {
                    if (ev.target == ObjectHandle{}) { actor.windup_tick = UINT64_MAX; }
                } else if (ev.target.type == ObjectType::creature && ev.target != ev.source
                    && session.actor_index_by_handle.contains(ev.target.to_ull())) {
                    actor.windup_tick = batch.tick;
                }
                break;
            }
            case server::SimEventKind::visual_effect: {
                if (batch.area != session.area_handle || ev.status != 0 || ev.flags != 0
                    || ev.value0 < 0 || ev.value1 < 0 || ev.value1 > UINT16_MAX || ev.value2 != 0
                    || !finite_vec3(ev.point) || session.pending_visuals.size() >= live_recent_event_limit) { break; }
                if (ev.target == batch.area && ev.target.type == ObjectType::area) {
                    const auto* caster = ev.value1 ? find_live_actor(session, ev.source) : nullptr;
                    if (ev.value1 ? (!caster || ev.source.type != ObjectType::creature) : ev.source != batch.area) { break; }
                    session.pending_visuals.push_back({ev.source, ev.target, caster ? caster->current.position : ev.point,
                        ev.point, ev.value0, static_cast<uint16_t>(ev.value1)});
                    break;
                }
                if (ev.target.type != ObjectType::creature || ev.source.type != ObjectType::creature) { break; }
                const auto* target = find_live_actor(session, ev.target);
                if (target) {
                    session.pending_visuals.push_back({ev.source, ev.target, ev.point,
                        target->current.position, ev.value0, static_cast<uint16_t>(ev.value1)});
                }
                break;
            }
            case server::SimEventKind::vitals_changed: {
                if (batch.area == session.area_handle && ev.status == static_cast<uint8_t>(server::Status::ok)
                    && ev.source.type == ObjectType::creature && ev.target.type == ObjectType::creature
                    && (ev.source == session.controlled_actor || ev.target == session.controlled_actor)
                    && ev.value2 > 0 && ev.value2 <= ev.value0 && ev.value0 <= ev.value1) {
                    LOG_F(INFO, "[ability] Restored {} HP.", ev.value2);
                }
                break;
            }
            case server::SimEventKind::ability_damage: {
                if (batch.area != session.area_handle || ev.source.type != ObjectType::creature
                    || ev.target.type != ObjectType::creature || ev.value0 <= 0 || (ev.value1 != 0 && ev.value1 != 1)) { break; }
                const auto victim = session.actor_index_by_handle.find(ev.target.to_ull());
                if (victim == session.actor_index_by_handle.end()) { break; }
                auto& defender = session.actors[victim->second];
                defender.dodged = false;
                defender.reaction_tick = batch.tick;
                defender.reaction_at_contact = true;
                defender.lethal = ev.value1 != 0;
                std::shift_right(defender.damage.begin(), defender.damage.end(), 1);
                defender.damage.front() = {batch.tick, ev.value0, false, defender.lethal, true};
                if (ev.source == session.controlled_actor) {
                    LOG_F(INFO, "[ability] Spell hit for {} damage.", ev.value0);
                }
                break;
            }
            case server::SimEventKind::ability_resolved: {
                if (batch.area != session.area_handle) { break; }
                // Release may arrive before the next replicated pose.
                const auto src = session.actor_index_by_handle.find(ev.source.to_ull());
                if (src != session.actor_index_by_handle.end()) {
                    auto& actor = session.actors[src->second];
                    // The finished pose can arrive before its event and has no cast payload.
                    const auto& cast = actor.current.action_phase == static_cast<uint8_t>(gameplay::ActionPhase::casting)
                        ? actor.current.cast
                        : actor.previous.cast;
                    if (actor.cast_tick <= batch.tick && cast.domain == ev.value0 && cast.ability == ev.value1) {
                        actor.cast_tick = UINT64_MAX;
                        actor.cast_applied = ev.status == static_cast<uint8_t>(gameplay::ActionStatus::applied);
                    }
                }
                if (ev.source == session.controlled_actor) {
                    if (ev.status == static_cast<uint8_t>(gameplay::ActionStatus::full_health)) {
                        LOG_F(INFO, "[ability] Target is already at full health.");
                    } else if (ev.status != static_cast<uint8_t>(gameplay::ActionStatus::applied)) {
                        LOG_F(INFO, "[ability] The cast failed or was interrupted.");
                    } else if (!ev.flags && ev.target != ObjectHandle{}) {
                        LOG_F(INFO, "[ability] No targets were affected.");
                    }
                }
                break;
            }
            case server::SimEventKind::attack_resolved:
            case server::SimEventKind::item_transferred: {
                if (session.area_handle != ObjectHandle{} && batch.area != session.area_handle) { break; }
                if (ev.kind == server::SimEventKind::attack_resolved) {
                    const auto result = static_cast<AttackResult>(ev.value1);
                    const auto windup = static_cast<uint64_t>(ev.flags >> 8);
                    if (ev.status != static_cast<uint8_t>(server::Status::ok) || ev.source == ev.target
                        || ev.source.type != ObjectType::creature || ev.target.type != ObjectType::creature
                        || windup > batch.tick || ev.value0 < 0 || (ev.value2 != 0 && ev.value2 != 1)
                        || (!is_attack_type_hit(result) && !is_attack_type_miss(result))) { break; }
                    const auto src = session.actor_index_by_handle.find(ev.source.to_ull());
                    const auto dst = session.actor_index_by_handle.find(ev.target.to_ull());
                    if (src == session.actor_index_by_handle.end() || dst == session.actor_index_by_handle.end()) { break; }
                    auto& attacker = session.actors[src->second];
                    // A baseline can arrive mid-swing. The confirmed lead alone
                    // recovers the contact pose without replaying the windup.
                    const auto start = batch.tick - windup;
                    if (windup) { attacker.windup_tick = UINT64_MAX; }
                    if (attacker.swing_tick != start) {
                        attacker.alternate_guard = !attacker.alternate_guard;
                        attacker.swing_tick = start;
                    }
                    auto& defender = session.actors[dst->second];
                    defender.dodged = is_attack_type_miss(result);
                    defender.reaction_tick = defender.dodged ? start : batch.tick;
                    defender.reaction_at_contact = windup != 0;
                    defender.lethal = ev.value2 != 0;
                    if (!defender.dodged) {
                        std::shift_right(defender.damage.begin(), defender.damage.end(), 1);
                        defender.damage.front() = {batch.tick, ev.value0, result == AttackResult::hit_by_critical, defender.lethal, windup != 0};
                    }
                    if (ev.source != session.controlled_actor && ev.target != session.controlled_actor) { break; }
                } else {
                    if (ev.target.type != ObjectType::item) { break; }
                    const bool baseline = (ev.flags & 1u) != 0u;
                    if (ev.status != (baseline ? static_cast<uint8_t>(server::Status::ok) : static_cast<uint8_t>(gameplay::ActionStatus::applied))) { break; }
                    if (ev.value0 == static_cast<int32_t>(gameplay::ActionKind::pickup)) {
                        session.item_transfers[ev.target.to_ull()] = std::nullopt;
                    } else if (ev.value0 == static_cast<int32_t>(gameplay::ActionKind::drop) && finite_vec3(ev.point)) {
                        LivePlaySession::GroundItem item{.position = ev.point};
                        // Take only this item's columns. Both the transfer and the
                        // v1 area fallback expire independently of its placement.
                        const auto copy_visual = [&](const auto& rows, const server::ViewObject& src) {
                            if (src.models.first > rows.models.size() || src.models.count > rows.models.size() - src.models.first
                                || src.lights.first > rows.lights.size() || src.lights.count > rows.lights.size() - src.lights.first) {
                                return false;
                            }
                            auto& object = item.visual.objects.emplace_back(src);
                            const auto models = std::span{rows.models}.subspan(src.models.first, src.models.count);
                            const auto lights = std::span{rows.lights}.subspan(src.lights.first, src.lights.count);
                            item.visual.models.assign(models.begin(), models.end());
                            item.visual.lights.assign(lights.begin(), lights.end());
                            object.models.first = object.lights.first = 0;
                            return true;
                        };
                        const auto& rows = batch.dropped_items;
                        const auto found = std::ranges::find(rows.objects, ev.target, &server::ViewObject::object);
                        if (found != rows.objects.end()) {
                            const auto index = static_cast<size_t>(found - rows.objects.begin());
                            if (index >= batch.drop_names.size() || !copy_visual(rows, *found)) { break; }
                            item.name = batch.drop_names[index];
                        } else {
                            if (!session.area_view) { break; }
                            const auto& view = session.area_view->view;
                            const auto src = std::ranges::find(view.objects, ev.target, &server::ViewObject::object);
                            if (src == view.objects.end() || !copy_visual(view, *src)) { break; }
                        }
                        session.item_transfers[ev.target.to_ull()] = std::move(item);
                    } else {
                        break;
                    }
                    if (baseline || ev.source != session.controlled_actor) { break; }
                }
                std::shift_right(session.outcomes.begin(), session.outcomes.end(), 1);
                session.outcomes.front() = {batch.tick, batch.area, ev};
                break;
            }
            case server::SimEventKind::item_used:
                if (ev.source == session.controlled_actor) {
                    if (ev.value0 > 0) {
                        session.pending_heal = ev.value0;
                    } else if (ev.value0 == 0) {
                        LOG_F(INFO, "[inventory] Already at full health. Potion kept.");
                    }
                }
                break;
            case server::SimEventKind::command_rejected:
                if (ev.source == session.controlled_actor) {
                    const auto kind = static_cast<server::SimCommandKind>(ev.value0);
                    if (kind == server::SimCommandKind::respawn && live_controlled_actor_dead(session)) {
                        session.respawn = LiveRespawnState::rejected;
                    } else if (kind == server::SimCommandKind::stack_item) {
                        LOG_F(INFO, "[inventory] Cannot stack those items. Check the quantity and destination.");
                    } else if (kind == server::SimCommandKind::loot) {
                        LOG_F(INFO, "[inventory] Cannot transfer that item. Check the space and try again.");
                    } else if (kind == server::SimCommandKind::equipment_visibility) {
                        LOG_F(INFO, "[inventory] Cannot change visibility for that item.");
                    } else if (kind == server::SimCommandKind::inventory_page) {
                        LOG_F(INFO, "[inventory] Inventory unavailable. Close and reopen to retry.");
                    } else if (kind == server::SimCommandKind::use_ability) {
                        LOG_F(INFO, "[ability] Cannot use that ability.");
                    } else if (kind == server::SimCommandKind::use_item) {
                        LOG_F(INFO, "[inventory] Cannot use that item.");
                    } else if (kind == server::SimCommandKind::drop_item) {
                        LOG_F(INFO, "[inventory] Cannot drop that item here.");
                    } else if (kind == server::SimCommandKind::equip_item || kind == server::SimCommandKind::unequip_item
                        || kind == server::SimCommandKind::move_inventory) {
                        LOG_F(INFO, "[inventory] Cannot move that item. Check the slot, requirements and pack space.");
                    }
                }
                break;
            case server::SimEventKind::resync_required:
                session.inventory.reset();
                session.loot.reset();
                session.loot_sequence = 0;
                session.item_inspection = {};
                session.pending_equipment_visuals.clear();
                session.outcomes = {};
                session.pending_visuals.clear();
                session.effect_visuals.clear();
                session.active_spells.clear();
                session.pending_heal = 0;
                session.respawn = LiveRespawnState::ready;
                session.attack_target = ObjectHandle{};
                session.resync_in_progress = true;
                session.actors.clear();
                session.actor_index_by_handle.clear();
                session.has_pose_clock_origin = false;
                session.doors.clear();
                session.open_containers.clear();
                session.door_slot_by_index.clear();
                if (ev.target != ObjectHandle{}) {
                    session.area_handle = ev.target;
                }
                break;

            case server::SimEventKind::container_state_changed: {
                if (ev.source != session.area_handle || ev.target.type != ObjectType::placeable
                    || ev.target.id == object_invalid || (ev.value0 != 0 && ev.value0 != 1)) { break; }
                auto& open = session.open_containers;
                const auto it = std::ranges::lower_bound(open, ev.target);
                if (it != open.end() && *it == ev.target) {
                    if (!ev.value0) { open.erase(it); }
                } else if (ev.value0 && open.size() < live_max_replicated_doors) {
                    open.insert(it, ev.target);
                }
                break;
            }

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

            case server::SimEventKind::area_changed: {
                session.item_transfers.clear();
                session.inventory.reset();
                session.loot.reset();
                session.loot_sequence = 0;
                session.item_inspection = {};
                session.pending_equipment_visuals.clear();
                session.outcomes = {};
                session.pending_visuals.clear();
                session.effect_visuals.clear();
                session.active_spells.clear();
                session.pending_heal = 0;
                session.respawn = LiveRespawnState::ready;
                session.attack_target = ObjectHandle{};
                session.area_handle = ev.target;
                session.current_area_slot = ev.value0 >= 0
                    ? static_cast<uint32_t>(ev.value0)
                    : UINT32_MAX;
                session.area_document_id = ev.value1 >= 0
                    ? static_cast<uint32_t>(ev.value1)
                    : 0u;
                bool matched_resref = false;
                if (session.current_area_slot != UINT32_MAX) {
                    for (const auto& area : session.dm_areas) {
                        if (area.area_slot == session.current_area_slot) {
                            session.area_resref = area.area_resref;
                            if (session.area_document_id == 0u) {
                                session.area_document_id = area.area_document_id;
                            }
                            matched_resref = true;
                            break;
                        }
                    }
                }
                if (!matched_resref && session.area_handle != ObjectHandle{}) {
                    for (const auto& area : session.dm_areas) {
                        if (area.area_handle == session.area_handle) {
                            session.area_resref = area.area_resref;
                            session.current_area_slot = area.area_slot;
                            if (session.area_document_id == 0u) {
                                session.area_document_id = area.area_document_id;
                            }
                            matched_resref = true;
                            break;
                        }
                    }
                }
                if (!matched_resref) {
                    session.area_resref.clear();
                }
                session.actors.clear();
                session.actor_index_by_handle.clear();
                session.has_pose_clock_origin = false;
                session.doors.clear();
                session.open_containers.clear();
                session.door_slot_by_index.clear();
                session.area_view.reset();
                session.area_view_ready = false;
                ++session.area_switch_generation;
                session.pending_area_view_reload = true;
                break;
            }

            case server::SimEventKind::control_changed:
                session.outcomes = {};
                session.pending_visuals.clear();
                session.effect_visuals.clear();
                session.active_spells.clear();
                session.pending_heal = 0;
                session.respawn = LiveRespawnState::ready;
                session.attack_target = ObjectHandle{};
                if (ev.target != ObjectHandle{} && ev.target != session.controlled_actor) {
                    clear_live_dialogue(session);
                    session.inventory.reset();
                    session.loot.reset();
                    session.loot_sequence = 0;
                    session.item_inspection = {};
                    session.pending_equipment_visuals.clear();
                    session.active_journal.reset();
                    session.controlled_actor = ev.target;
                }
                session.possessing = (ev.value0 != 0);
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
        if (session.controlled_actor != ObjectHandle{} && snap.listener != session.controlled_actor) {
            ++stats.dropped_invalid;
            continue;
        }
        if (session.has_conversation_tick && snap.tick < session.last_conversation_tick) {
            ++stats.dropped_stale;
            continue;
        }
        const auto& previous = session.active_conversation;
        if (previous && *previous == snap) {
            ++stats.applied;
            continue;
        }
        const bool same_turn_source = previous && previous->world == snap.world
            && previous->conversation_id == snap.conversation_id && previous->listener == snap.listener
            && previous->speaker == snap.speaker && previous->role == snap.role
            && previous->status == uint8_t(gameplay::ConversationStatus::active);
        const auto append = [&](const std::string& speaker, const std::string& text, bool reply) {
            if (text.empty()) { return; }
            auto& lines = session.dialogue_history;
            if (lines.size() == live_dialogue_history_limit) { lines.pop_front(); }
            lines.push_back({speaker, text, reply});
        };
        session.observed_reply.clear();
        if (snap.status == uint8_t(gameplay::ConversationStatus::active)
            || snap.status == uint8_t(gameplay::ConversationStatus::ended)) {
            // Only an acknowledged choice can contribute a line. A late join
            // has no previous visible choices to resolve against.
            if (same_turn_source && snap.selected_reply != UINT32_MAX) {
                const auto chosen = std::ranges::find(previous->replies, snap.selected_reply, &server::SimConversationReplyRow::reply_index);
                if (chosen != previous->replies.end() && chosen->locked_reason.empty()) {
                    const bool observing = snap.role == uint8_t(server::SimConversationRole::observer);
                    if (observing) { session.observed_reply = chosen->text; }
                    append(observing ? "Player" : "You", chosen->text, true);
                }
            }
            const bool replay = same_turn_source && snap.selected_reply == UINT32_MAX
                && previous->entry_node_index == snap.entry_node_index
                && previous->entry_text == snap.entry_text && previous->speaker_tag == snap.speaker_tag;
            if (!replay) { append(snap.speaker_tag.empty() ? "Speaker" : snap.speaker_tag, snap.entry_text, false); }
        }
        session.active_conversation = snap;
        session.last_conversation_tick = snap.tick;
        session.has_conversation_tick = true;
        ++stats.applied;
    }
    return stats;
}

LiveIngestStats apply_live_equipment_visuals(LivePlaySession& session,
    std::span<server::ObjectVisualSnapshot> snapshots)
{
    LiveIngestStats stats;
    for (auto& snapshot : snapshots) {
        if (!session.world || snapshot.context.world != session.world || snapshot.scope != session.area_handle
            || snapshot.scope.type != ObjectType::area || snapshot.view.objects.size() != 1
            || !snapshot.view.toolset.objects.empty()) {
            ++stats.dropped_invalid;
            continue;
        }
        const auto actor = snapshot.view.objects.front().object;
        const auto key = actor.to_ull();
        // Reliable models can precede the first unreliable pose for a new actor.
        auto& pending = session.pending_equipment_visuals;
        if (actor.type != ObjectType::creature || actor == session.controlled_actor || snapshot.context.subscription != key
            || (!pending.contains(key) && pending.size() >= live_max_replicated_actors)) {
            ++stats.dropped_invalid;
            continue;
        }
        if (const auto it = pending.find(key); it != pending.end() && it->second.context.sequence > snapshot.context.sequence) {
            ++stats.dropped_stale;
            continue;
        }
        pending[key] = std::move(snapshot);
        ++stats.applied;
    }
    return stats;
}

LiveIngestStats apply_live_inventory_snapshots(LivePlaySession& session,
    std::span<server::SimInventorySnapshot> snapshots)
{
    LiveIngestStats stats;
    for (auto& snapshot : snapshots) {
        const auto& grid = snapshot.grid;
        if (snapshot.viewer != ObjectHandle{}) {
            const bool container = grid.scope.type == ObjectType::placeable
                || (grid.scope.type == ObjectType::creature && grid.scope != snapshot.viewer);
            if (!session.world || grid.context.world != session.world || snapshot.viewer != session.controlled_actor
                || snapshot.area != session.area_handle
                || (!grid.pages.empty() && (!container || grid.pages.size() != 1 || grid.pages[0].selection.owner != grid.scope))) {
                ++stats.dropped_invalid;
                continue;
            }
            if (snapshot.inspection.request) {
                session.item_inspection = std::move(snapshot.inspection);
                ++stats.applied;
                continue;
            }
            if (grid.context.sequence <= session.loot_sequence) {
                ++stats.dropped_stale;
                continue;
            }
            session.loot_sequence = grid.context.sequence;
            if (grid.pages.empty()) {
                session.loot.reset();
            } else {
                session.loot = std::move(snapshot);
            }
            ++stats.applied;
            continue;
        }
        if (!session.world || grid.context.world != session.world || grid.scope != session.controlled_actor
            || grid.pages.size() != 1 || grid.pages[0].selection.owner != session.controlled_actor) {
            ++stats.dropped_invalid;
            continue;
        }
        if (session.inventory && grid.context.sequence <= session.inventory->grid.context.sequence) {
            ++stats.dropped_stale;
            continue;
        }
        if (!snapshot.appearance.view.objects.empty()) {
            session.pending_equipment_visuals[grid.scope.to_ull()] = std::move(snapshot.appearance);
        }
        session.inventory = std::move(snapshot);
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
        if (session.controlled_actor != ObjectHandle{} && snap.actor != session.controlled_actor) {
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
        const server::SimPoseWireRow* from_pose = &actor.current;
        const server::SimPoseWireRow* to_pose = &actor.current;
        float t = 1.0f;

        if (actor.history_count >= 2) {
            const size_t last_idx = static_cast<size_t>(actor.history_count - 1);
            if (render_time_s <= actor.history[0].time_s) {
                from_pose = &actor.history[0].pose;
                to_pose = &actor.history[0].pose;
                t = 0.0f;
            } else if (render_time_s >= actor.history[last_idx].time_s) {
                from_pose = &actor.history[last_idx].pose;
                to_pose = &actor.history[last_idx].pose;
                t = 1.0f;
            } else {
                for (size_t k = 0; k < last_idx; ++k) {
                    const auto& s0 = actor.history[k];
                    const auto& s1 = actor.history[k + 1];
                    if (render_time_s <= s1.time_s) {
                        from_pose = &s0.pose;
                        to_pose = &s1.pose;
                        const double span = s1.time_s - s0.time_s;
                        const glm::vec3 diff = s1.pose.position - s0.pose.position;
                        const float dist_sq = diff.x * diff.x + diff.y * diff.y + diff.z * diff.z;
                        if (s1.pose.speed < 0.01f && dist_sq > live_teleport_distance_squared) {
                            t = 1.0f;
                        } else if (span > 0.0) {
                            t = static_cast<float>(std::clamp((render_time_s - s0.time_s) / span, 0.0, 1.0));
                        } else {
                            t = 1.0f;
                        }
                        break;
                    }
                }
            }
        } else if (actor.has_previous && actor.current_time_s > actor.previous_time_s) {
            from_pose = &actor.previous;
            to_pose = &actor.current;
            const double alpha = (render_time_s - actor.previous_time_s)
                / (actor.current_time_s - actor.previous_time_s);
            t = static_cast<float>(std::clamp(alpha, 0.0, 1.0));
        }

        const bool same_sample = (from_pose == to_pose);
        const glm::vec3 pos = same_sample
            ? to_pose->position
            : (from_pose->position + (to_pose->position - from_pose->position) * t);
        const float yaw = same_sample
            ? wrap_radians(to_pose->yaw)
            : lerp_angle_shortest(from_pose->yaw, to_pose->yaw, t);
        const float speed = same_sample
            ? to_pose->speed
            : (from_pose->speed + (to_pose->speed - from_pose->speed) * t);

        output[i] = LiveActorRenderPose{
            .scale = same_sample ? to_pose->scale : glm::mix(from_pose->scale, to_pose->scale, t),
            .actor = actor.actor,
            .position = pos,
            .yaw = yaw,
            .speed = speed,
            .locomotion = to_pose->locomotion,
            .pose_flags = to_pose->pose_flags,
            .action_kind = to_pose->action_kind,
            .action_phase = to_pose->action_phase,
            .item_pose = to_pose->item_pose && from_pose->item_pose && !same_sample && gameplay::item_pose_clip(from_pose->item_pose) == gameplay::item_pose_clip(to_pose->item_pose)
                ? static_cast<uint16_t>(std::lround(glm::mix(float(from_pose->item_pose), float(to_pose->item_pose), t)))
                : to_pose->item_pose,
            .hp_current = to_pose->hp_current,
            .hp_max = to_pose->hp_max,
        };
    }
    return count;
}

LiveCommandBuildStats enqueue_live_preview_inputs(LivePlaySession& session,
    std::span<const PreviewInputSample> samples)
{
    LiveCommandBuildStats stats{};
    if (session.controlled_actor == ObjectHandle{} || live_controlled_actor_dead(session)) {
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
            case gameplay::ActionKind::use_item:
                item_cmd.kind = server::SimCommandKind::use_item;
                valid_item = item_cmd.target.type == ObjectType::item && sample.item_action.slot == -1;
                break;
            case gameplay::ActionKind::drop:
                item_cmd.kind = server::SimCommandKind::drop_item;
                item_cmd.param0 = sample.item_action.slot;
                if (sample.item_action.drop_position) {
                    item_cmd.flags = server::sim_command_flag_has_point;
                    item_cmd.point = *sample.item_action.drop_position;
                }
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
            const uint8_t move_flags = (sample.flags & preview_input_camera_relative_move) != 0
                ? server::sim_command_flag_world_move
                : uint8_t{0};
            session.pending_move_axis = server::SimCommand{
                .actor = session.controlled_actor,
                .point = {clamped_move.x, clamped_move.y, clamped_turn},
                .kind = server::SimCommandKind::move_axis,
                .flags = move_flags,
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

    const bool dead = live_controlled_actor_dead(session);
    for (const auto& action : actions) {
        const bool respawn = action.kind == server::SimCommandKind::respawn;
        if (!valid_discrete_action_kind(action.kind) || !finite_vec3(action.point)
            || (!server::is_dm_command_kind(action.kind) && dead != respawn)
            || (respawn && (session.possessing || session.paused || session.resync_in_progress || session.phase != LiveSessionPhase::ready || session.respawn == LiveRespawnState::pending))) {
            ++stats.rejected_invalid;
            continue;
        }
        if (server::is_dm_command_kind(action.kind)) {
            if (session.role != server::SimSessionRole::dm) {
                ++stats.rejected_invalid;
                continue;
            }
            bool valid_dm = true;
            switch (action.kind) {
            case server::SimCommandKind::dm_jump_area:
                valid_dm = action.param0 >= -1;
                break;
            case server::SimCommandKind::dm_set_paused:
                valid_dm = (action.param0 == 0 || action.param0 == 1);
                break;
            case server::SimCommandKind::dm_possess:
                valid_dm = action.target == ObjectHandle{}
                    || (action.target.type == ObjectType::creature
                        && action.target.id != object_invalid);
                break;
            case server::SimCommandKind::dm_set_vitals:
                valid_dm = action.target != ObjectHandle{}
                    && action.target.id != object_invalid
                    && action.param0 >= -1;
                break;
            default:
                valid_dm = false;
                break;
            }
            if (!valid_dm) {
                ++stats.rejected_invalid;
                continue;
            }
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
            .stack = action.stack,
        };
        if (cmd.kind == server::SimCommandKind::move_to
            || (cmd.kind == server::SimCommandKind::dm_jump_area
                && (cmd.flags & server::sim_command_flag_auto_position) == 0u)) {
            cmd.flags |= server::sim_command_flag_has_point;
        }
        if (enqueue_discrete_command(session, cmd, stats) && respawn) {
            session.respawn = LiveRespawnState::pending;
        }
    }

    return stats;
}

LiveCommandBuildStats enqueue_live_dm_jump_area(LivePlaySession& session,
    ObjectHandle target_actor, int32_t target_area_slot, glm::vec3 position,
    int32_t yaw_mrad, bool auto_position)
{
    const std::array actions{LiveActionRequest{
        .kind = server::SimCommandKind::dm_jump_area,
        .target = target_actor,
        .point = position,
        .param0 = target_area_slot,
        .param1 = yaw_mrad,
        .flags = auto_position ? server::sim_command_flag_auto_position
                               : server::sim_command_flag_has_point,
    }};
    return enqueue_live_actions(session, actions);
}

LiveCommandBuildStats enqueue_live_dm_set_paused(LivePlaySession& session, bool paused)
{
    const std::array actions{LiveActionRequest{
        .kind = server::SimCommandKind::dm_set_paused,
        .param0 = paused ? 1 : 0,
    }};
    return enqueue_live_actions(session, actions);
}

LiveCommandBuildStats enqueue_live_dm_possess(LivePlaySession& session,
    ObjectHandle target_creature)
{
    const std::array actions{LiveActionRequest{
        .kind = server::SimCommandKind::dm_possess,
        .target = target_creature,
    }};
    return enqueue_live_actions(session, actions);
}

LiveCommandBuildStats enqueue_live_dm_set_vitals(LivePlaySession& session,
    ObjectHandle target_actor, int32_t hp_current)
{
    const std::array actions{LiveActionRequest{
        .kind = server::SimCommandKind::dm_set_vitals,
        .target = target_actor,
        .param0 = hp_current,
    }};
    return enqueue_live_actions(session, actions);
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
