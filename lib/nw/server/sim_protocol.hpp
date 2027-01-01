#pragma once

#include "../gameplay/journal_types.hpp"
#include "../gameplay/visual_effects.hpp"
#include "../objects/ObjectHandle.hpp"
#include "view_data.hpp"
#include "world.hpp"

#include <glm/vec3.hpp>

#include <bit>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::server {

constexpr uint16_t sim_command_wire_version = 1;
constexpr uint16_t sim_pose_wire_version = 7;
constexpr uint16_t sim_event_wire_version = 2;
constexpr uint16_t sim_conversation_wire_version = 2;
constexpr uint16_t sim_journal_wire_version = 2;

constexpr size_t sim_command_batch_limit = 16;
constexpr size_t quickbar_columns = 12;
constexpr size_t quickbar_capacity = 3 * quickbar_columns;
constexpr size_t sim_pose_frame_actor_limit = 256;
constexpr size_t sim_pose_frame_removed_limit = 256;
constexpr size_t sim_event_batch_limit = 64;
constexpr size_t sim_conversation_reply_limit = 64;
constexpr size_t sim_conversation_text_limit = 8192;
constexpr size_t sim_conversation_tag_limit = 128;
constexpr size_t sim_conversation_wire_bytes_limit = 60 * 1024;
constexpr size_t sim_journal_entry_limit = 256;
constexpr size_t sim_journal_tag_limit = 128;
constexpr size_t sim_journal_wire_bytes_limit = 60 * 1024;

constexpr uint8_t sim_pose_frame_flag_baseline = 1u << 0;
constexpr uint8_t sim_pose_frame_flag_paused = 1u << 1;

constexpr uint8_t sim_journal_flag_baseline = 1u << 0;

enum class SimSessionRole : uint8_t {
    player = 0,
    dm = 1,
};

enum class SimConversationRole : uint8_t {
    controller = 0,
    observer = 1,
};

constexpr uint8_t sim_command_flag_has_point = 1u << 0;
constexpr uint8_t sim_command_flag_hostile = 1u << 1;
constexpr uint8_t sim_command_flag_world_move = 1u << 2;
constexpr uint8_t sim_command_flag_auto_position = 1u << 3;

// Bounded gameplay command (Client -> Server, RNSC v1).
enum class SimCommandKind : uint8_t {
    none = 0,
    move_axis = 1, // held direct movement: point = {strafe, forward, turn_axis} or {world_x, world_y, 0} when sim_command_flag_world_move is set (coalescible)
    move_to = 2,   // click-to-move destination in point
    cancel_action = 3,
    pickup_item = 4,    // target = item
    drop_item = 5,      // target = item, param0 = source slot (-1 backpack). With has_point, approach and place at point.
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
    abort_conversation = 16,        // param0 = 1 leaves an observation, otherwise aborts as controller
    dm_jump_area = 17,              // target = actor to move (or invalid for controlled actor), param0 = target area_slot (-1 same-area teleport), point = {x,y,z} (ignored when sim_command_flag_auto_position is set -> spawn near area center), param1 = optional yaw in milliradians (-1/0 = 0.0f)
    dm_set_paused = 18,             // param0 = 1 pause, 0 unpause
    dm_possess = 19,                // target = live creature in current area to possess, or invalid ObjectHandle{} to unpossess back to own_avatar
    dm_set_vitals = 20,             // target = live actor, param0 = target hp_current clamped to [0, hp_max] (or -1 for full heal hp_max)
    inventory_page = 21,            // param0 = page of the sender's controlled actor, read-only
    respawn = 22,                   // dead own avatar only, no target, location or parameters
    equipment_visibility = 23,      // target = equipped item, param0 = slot, param1 = hidden (0/1)
    loot = 24,                      // target = placeable or remains, flags = LootOperation, param0/1 = item low/high, param2 = packed cell or page
    inspect_item = 25,              // target = item, param0 = -2 loot / -1 pack / equipment slot, param1 = positive menu request id
    use_item = 26,                  // target = item in the actor's backpack
    bind_quickslot = 27,            // target = owned item or empty to clear, param0 = position, param1 = request id
    stack_item = 28,                // As loot, with a stack payload replacing the point. Target the actor for a pack split/merge.
};

enum class LootOperation : uint8_t { pack = 0,
    close = 1,
    take,
    store,
    take_all,
    page,
    move,
    open_remains };

// RNSC kind 28 only. An empty destination requires a free rectangle.
// Zero quantity fills an existing stack up to its cap. Positive amounts
// must fit exactly. A stale source count rejects the entire operation.
struct StackTransfer {
    ObjectHandle destination{};
    uint16_t expected = 0;
    uint16_t quantity = 0;
    bool operator==(const StackTransfer&) const = default;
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
    StackTransfer stack{};

    bool operator==(const SimCommand&) const = default;
};

struct SimCommandPacket {
    uint64_t world = 0;
    uint8_t flags = 0;
    std::vector<SimCommand> commands;

    bool operator==(const SimCommandPacket&) const = default;
};

// Lane A replaceable actor pose row (Server -> Client, RNSP v1–v7, 20 Hz unreliable).
constexpr uint16_t sim_pose_flag_hostile = 1u << 4; // Viewer-relative, never written into the simulation.
constexpr uint16_t sim_pose_flag_attack_target = 1u << 5; // This viewer's active attack, including pursuit.
// RNSP v5 appends this payload only to casting rows. A late observer
// samples the same cast phase as the player, including after a resync.
struct SimCastPose {
    int32_t ability = -1;
    uint32_t elapsed_ticks = 0;
    uint32_t duration_ticks = 0;
    uint8_t domain = 0;
    bool operator==(const SimCastPose&) const = default;
};

struct SimPoseWireRow {
    ObjectHandle actor{};
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
    float speed = 0.0f;
    uint16_t locomotion = 0;
    uint16_t pose_flags = 0;
    uint8_t action_kind = 0;
    uint8_t action_phase = 0;
    uint16_t item_pose = 0; // v3+ item_action_pose, reserved zero in v1/v2.
    int32_t hp_current = 0;
    int32_t hp_max = 0;

    glm::vec3 scale{1.0f};

    SimCastPose cast;

    bool operator==(const SimPoseWireRow&) const = default;
};

struct SimPoseFrame {
    uint64_t world = 0;
    uint64_t tick = 0;
    ObjectHandle area{};
    uint8_t flags = 0;
    std::vector<SimPoseWireRow> actors;
    std::vector<ObjectHandle> removed;
    std::vector<EffectVisual> effect_visuals; // v6. Full AOI set, independent of pose deltas.
    std::vector<ActiveSpell> active_spells;   // v7. Controlled actor only.

    bool operator==(const SimPoseFrame&) const = default;
};

// Lane B reliable gameplay event row (Server -> Client, RNSE v1/v2).
enum class SimEventKind : uint8_t {
    none = 0,
    command_rejected = 1,
    door_state_changed = 2,
    item_transferred = 3,
    equipment_changed = 4,
    attack_resolved = 5, // flags bit 0 = kill, high byte = preceding windup in ticks (0 for immediate attacks)
    ability_resolved = 6,
    vitals_changed = 7,
    propset_dirty = 8,
    resync_required = 9,
    actor_entered = 10,
    actor_left = 11,
    conversation_started = 12,    // source = listener, target = speaker, value0 = entry_index, value1 = reply_count
    conversation_advanced = 13,   // source = listener, target = speaker, value0 = entry_index, value1 = reply_count
    conversation_ended = 14,      // source = listener, target = speaker, value0 = aborted (0/1), value1 = entry_index
    journal_updated = 15,         // source = actor, value0 = entry_id, value1 = completed (0/1), value2 = xp_awarded
    area_changed = 16,            // source = actor, target = new_area_handle, value0 = new_area_slot, value1 = new_area_document_id, value2 = 0
    control_changed = 17,         // source = previous_actor, target = new_controlled_actor, value0 = possessed (0/1)
    attack_windup = 18,           // source starts a swing at target, value0 = 1..255 ticks to impact. Zero cancels source's windup.
    container_state_changed = 19, // source = area, target = placeable, value0 = open (0/1), no contents
    item_used = 20,               // source = drinker, value0 = HP restored, zero for private full-health response
    ability_damage = 21,          // source = caster, target = victim, value0 = HP lost, value1 = lethal
    visual_effect = 22,           // point = origin, value0 = profile visual ID, value1 = flight ticks (0 = at target)
};

[[nodiscard]] constexpr bool is_valid_command_kind(uint8_t raw) noexcept
{
    return raw >= static_cast<uint8_t>(SimCommandKind::move_axis)
        && raw <= static_cast<uint8_t>(SimCommandKind::stack_item);
}

[[nodiscard]] constexpr bool is_dm_command_kind(SimCommandKind kind) noexcept
{
    const auto raw = static_cast<uint8_t>(kind);
    return raw >= static_cast<uint8_t>(SimCommandKind::dm_jump_area)
        && raw <= static_cast<uint8_t>(SimCommandKind::dm_set_vitals);
}

[[nodiscard]] constexpr bool is_valid_event_kind(uint8_t raw) noexcept
{
    return raw >= static_cast<uint8_t>(SimEventKind::command_rejected)
        && raw <= static_cast<uint8_t>(SimEventKind::visual_effect);
}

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

    // RNSE v2 appends game-only display rows and names for distinct drops.
    // Batches without visuals retain v1. No inventory or editor data is sent.
    ViewObjectRows dropped_items;
    std::vector<std::string> drop_names;

    bool operator==(const SimEventBatch&) const = default;
};

// Lane B reliable rich conversation turn snapshot (Server -> Client, RNCV v1/v2).
struct SimConversationReplyRow {
    uint32_t reply_index = 0;
    std::string text;
    std::string speaker_tag;

    std::string tag;
    std::string check;
    std::string locked_reason;

    bool operator==(const SimConversationReplyRow&) const = default;
};

struct SimConversationSnapshot {
    uint64_t world = 0;
    uint64_t tick = 0;
    uint64_t conversation_id = 0;
    ObjectHandle listener{};
    ObjectHandle speaker{};
    uint8_t status = 0;                                                   // Matches nw::gameplay::ConversationStatus (0=active, 1=ended, 2=aborted, ...).
    uint8_t role = static_cast<uint8_t>(SimConversationRole::controller); // 0=controller, 1=observer.
    uint8_t flags = 0;
    uint32_t entry_node_index = UINT32_MAX;
    uint16_t animation = 0;
    uint32_t delay = 0;
    std::string entry_text;
    std::string speaker_tag;
    std::string sound;
    std::vector<SimConversationReplyRow> replies;
    // Confirmed controller choice in the preceding turn, if available.
    uint32_t selected_reply = UINT32_MAX;

    bool operator==(const SimConversationSnapshot&) const = default;
};

// Lane B reliable actor journal snapshot (Server -> Client, RNJV v1/v2).
struct SimJournalEntryRow {
    std::string quest_tag;
    uint32_t entry_id = 0;
    uint32_t xp_awarded = 0;
    bool completed = false;

    gameplay::JournalObjective objective;

    bool operator==(const SimJournalEntryRow&) const = default;
};

// RNJV v2 and RNLC v2 share an objective suffix. A zero length denotes a legacy stage.
inline size_t journal_objective_wire_bytes(const gameplay::JournalObjective& objective) noexcept
{
    return objective.name.empty() ? 1 : 20 + objective.name.size();
}

void append_journal_objective(std::string& wire, const gameplay::JournalObjective& objective);
bool read_journal_objective(std::string_view data, size_t& offset, gameplay::JournalObjective& objective);

struct SimJournalSnapshot {
    uint64_t world = 0;
    uint64_t tick = 0;
    ObjectHandle actor{};
    uint8_t flags = 0;
    std::vector<SimJournalEntryRow> entries;

    bool operator==(const SimJournalSnapshot&) const = default;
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

// A drag can outlive its source page. For take and move, the high byte
// of param2 is source page + 1, or zero for the currently displayed page.
// The low 24 bits are the destination cell. -1 still means first-fit take.
[[nodiscard]] constexpr int32_t pack_loot_drag_cell(int32_t source_page, int32_t cell) noexcept
{
    if (cell < 0 || cell > 0xffffff || source_page < 0 || source_page > 254) { return -1; }
    return std::bit_cast<int32_t>((uint32_t(source_page + 1) << 24) | uint32_t(cell));
}

// Batch RNSC v1 codecs. Mismatched sizes, invalid kinds, non-finite coordinates,
// empty or >16 command rows, wrong magic/version, or trailing bytes reject atomically.
bool encode_sim_commands(std::span<const SimCommandPacket> input,
    std::span<std::string> output, std::string& error);
bool decode_sim_commands(std::span<const std::string_view> input,
    std::span<SimCommandPacket> output, std::string& error);

// Batch RNSP v1–v7 codecs (Lane A 20 Hz replaceable pose frames).
bool encode_sim_pose_frames(std::span<const SimPoseFrame> input,
    std::span<std::string> output, std::string& error);
bool decode_sim_pose_frames(std::span<const std::string_view> input,
    std::span<SimPoseFrame> output, std::string& error);

// Batch RNSE v1/v2 codecs (Lane B reliable gameplay events).
bool encode_sim_event_batches(std::span<const SimEventBatch> input,
    std::span<std::string> output, std::string& error);
bool decode_sim_event_batches(std::span<const std::string_view> input,
    std::span<SimEventBatch> output, std::string& error);

// Batch RNCV v1/v2 codecs (Lane B reliable rich conversation snapshots).
// Enforces reply count, string length, role/status, and 60 KiB packet limits atomically.
bool encode_sim_conversation_snapshots(std::span<const SimConversationSnapshot> input,
    std::span<std::string> output, std::string& error);
bool decode_sim_conversation_snapshots(std::span<const std::string_view> input,
    std::span<SimConversationSnapshot> output, std::string& error);

// Batch RNJV v1/v2 codecs (Lane B reliable actor journal snapshots).
// Enforces entry count, non-empty bounded quest tags, and 60 KiB packet limits atomically.
bool encode_sim_journal_snapshots(std::span<const SimJournalSnapshot> input,
    std::span<std::string> output, std::string& error);
bool decode_sim_journal_snapshots(std::span<const std::string_view> input,
    std::span<SimJournalSnapshot> output, std::string& error);

} // namespace nw::server
