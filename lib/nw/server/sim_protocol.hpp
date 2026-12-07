#pragma once

#include "../objects/ObjectHandle.hpp"
#include "world.hpp"

#include <glm/vec3.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::server {

constexpr uint16_t sim_command_wire_version = 1;
constexpr uint16_t sim_pose_wire_version = 1;
constexpr uint16_t sim_event_wire_version = 1;

constexpr size_t sim_command_batch_limit = 16;
constexpr size_t sim_pose_frame_actor_limit = 256;
constexpr size_t sim_pose_frame_removed_limit = 256;
constexpr size_t sim_event_batch_limit = 64;

constexpr uint8_t sim_pose_frame_flag_baseline = 1u << 0;
constexpr uint8_t sim_pose_frame_flag_paused = 1u << 1;

constexpr uint8_t sim_command_flag_has_point = 1u << 0;
constexpr uint8_t sim_command_flag_hostile = 1u << 1;

// Bounded gameplay command (Client -> Server, RNSC v1).
enum class SimCommandKind : uint8_t {
    none = 0,
    move_axis = 1, // held direct movement: point = {strafe, forward, turn_axis} (coalescible)
    move_to = 2,   // click-to-move destination in point
    cancel_action = 3,
    pickup_item = 4,    // target = item
    drop_item = 5,      // target = item
    equip_item = 6,     // target = item, param0 = equip slot
    unequip_item = 7,   // target = item, param0 = equip slot, param1 = packed inventory cell (-1 auto)
    move_inventory = 8, // target = item, param1 = packed inventory cell
    attack_target = 9,  // target = creature/door/placeable (reach resolved strictly server-side)
    stop_attack = 10,
    use_ability = 11,   // param0 = domain, param1 = ability_id, param2 = source_class, point = AoE origin, flags bit 0/1, target = target (range/AoE/cast_ticks resolved strictly server-side)
    interact_door = 12, // param0 = door_index, param1 = target_state (-1 = toggle), param2 = side (0/1)
    interact_placeable = 13,
    start_conversation = 14,        // target = speaker (creature/door/placeable)
    select_conversation_reply = 15, // param0 = visible reply index
    abort_conversation = 16,
};

struct SimCommand {
    uint64_t sequence = 0;
    uint32_t session_index = UINT32_MAX; // Server-populated on admission, never read from wire.
    uint32_t area_slot = UINT32_MAX;     // Server-populated on admission, never read from wire.
    ObjectHandle actor{};
    ObjectHandle target{};
    glm::vec3 point{0.0f};
    int32_t param0 = -1;
    int32_t param1 = -1;
    int32_t param2 = -1;
    SimCommandKind kind = SimCommandKind::none;
    uint8_t flags = 0;

    bool operator==(const SimCommand&) const = default;
};

struct SimCommandPacket {
    uint64_t world = 0;
    uint8_t flags = 0;
    std::vector<SimCommand> commands;

    bool operator==(const SimCommandPacket&) const = default;
};

// Lane A replaceable actor pose row (Server -> Client, RNSP v1, 20 Hz unreliable).
struct SimPoseWireRow {
    ObjectHandle actor{};
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
    float speed = 0.0f;
    uint16_t locomotion = 0;
    uint16_t pose_flags = 0;
    uint8_t action_kind = 0;
    uint8_t action_phase = 0;
    int32_t hp_current = 0;
    int32_t hp_max = 0;

    bool operator==(const SimPoseWireRow&) const = default;
};

struct SimPoseFrame {
    uint64_t world = 0;
    uint64_t tick = 0;
    ObjectHandle area{};
    uint8_t flags = 0;
    std::vector<SimPoseWireRow> actors;
    std::vector<ObjectHandle> removed;

    bool operator==(const SimPoseFrame&) const = default;
};

// Lane B reliable gameplay event row (Server -> Client, RNSE v1).
enum class SimEventKind : uint8_t {
    none = 0,
    command_rejected = 1,
    door_state_changed = 2,
    item_transferred = 3,
    equipment_changed = 4,
    attack_resolved = 5,
    ability_resolved = 6,
    vitals_changed = 7,
    propset_dirty = 8,
    resync_required = 9,
    actor_entered = 10,
    actor_left = 11,
    conversation_started = 12,  // source = listener, target = speaker, value0 = entry_index, value1 = reply_count
    conversation_advanced = 13, // source = listener, target = speaker, value0 = entry_index, value1 = reply_count
    conversation_ended = 14,    // source = listener, target = speaker, value0 = aborted (0/1), value1 = entry_index
    journal_updated = 15,       // source = actor, value0 = entry_id, value1 = completed (0/1), value2 = xp_awarded
};

struct SimEventRow {
    ObjectHandle source{};
    ObjectHandle target{};
    glm::vec3 point{0.0f};
    int32_t value0 = 0;
    int32_t value1 = 0;
    int32_t value2 = 0;
    SimEventKind kind = SimEventKind::none;
    uint8_t status = 0;
    uint16_t flags = 0;

    bool operator==(const SimEventRow&) const = default;
};

struct SimEventBatch {
    uint64_t world = 0;
    uint64_t tick = 0;
    ObjectHandle area{};
    uint8_t flags = 0;
    std::vector<SimEventRow> events;

    bool operator==(const SimEventBatch&) const = default;
};

// Packs (page, row, col) into a single int32 for SimCommand::param1.
// Returns -1 when automatic placement (-1, -1, -1) is requested.
[[nodiscard]] constexpr int32_t pack_sim_inventory_cell(int32_t page, int32_t row, int32_t col) noexcept
{
    if (page < 0 || row < 0 || col < 0 || page > 254 || row > 254 || col > 254) {
        return -1;
    }
    return ((page & 0xFF) << 16) | ((row & 0xFF) << 8) | (col & 0xFF);
}

constexpr void unpack_sim_inventory_cell(int32_t packed, int32_t& page, int32_t& row, int32_t& col) noexcept
{
    if (packed < 0) {
        page = -1;
        row = -1;
        col = -1;
        return;
    }
    page = (packed >> 16) & 0xFF;
    row = (packed >> 8) & 0xFF;
    col = packed & 0xFF;
}

// Batch RNSC v1 codecs. Mismatched sizes, invalid kinds, non-finite coordinates,
// empty or >16 command rows, wrong magic/version, or trailing bytes reject atomically.
bool encode_sim_commands(std::span<const SimCommandPacket> input,
    std::span<std::string> output, std::string& error);
bool decode_sim_commands(std::span<const std::string_view> input,
    std::span<SimCommandPacket> output, std::string& error);

// Batch RNSP v1 codecs (Lane A 20 Hz replaceable pose frames).
bool encode_sim_pose_frames(std::span<const SimPoseFrame> input,
    std::span<std::string> output, std::string& error);
bool decode_sim_pose_frames(std::span<const std::string_view> input,
    std::span<SimPoseFrame> output, std::string& error);

// Batch RNSE v1 codecs (Lane B reliable gameplay events).
bool encode_sim_event_batches(std::span<const SimEventBatch> input,
    std::span<std::string> output, std::string& error);
bool decode_sim_event_batches(std::span<const std::string_view> input,
    std::span<SimEventBatch> output, std::string& error);

} // namespace nw::server
