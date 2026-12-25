#pragma once

#include "../objects/ObjectHandle.hpp"
#include "../resources/assets.hpp"

#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace nw::smalls {
struct Runtime;
}

namespace nw::gameplay {

constexpr size_t default_game_event_queue_capacity = 4096;

// Engine-level lifecycle events resolved against native Module/Area script slots
// or startup-cached profile propset script slots (zero profile hardcoding).
enum class GameEventKind : uint8_t {
    none = 0,

    // Module lifecycle
    module_load = 1,
    module_heartbeat = 2,
    module_client_enter = 3,
    module_client_leave = 4,
    module_player_death = 5,
    module_player_equip = 6,
    module_player_unequip = 7,
    module_item_acquire = 8,
    module_item_unacquire = 9,
    module_user_defined = 10,

    // Area lifecycle
    area_enter = 11,
    area_exit = 12,
    area_heartbeat = 13,
    area_user_defined = 14,

    // Creature lifecycle
    creature_spawn = 15,
    creature_death = 16,
    creature_attacked = 17,
    creature_damaged = 18,
    creature_conversation = 19,
    creature_heartbeat = 20,
    creature_user_defined = 21,

    // Door lifecycle
    door_open = 22,
    door_closed = 23,
    door_damaged = 24,
    door_death = 25,
    door_click = 26,
    door_heartbeat = 27,
    door_user_defined = 28,

    // Placeable lifecycle
    placeable_used = 29,
    placeable_open = 30,
    placeable_closed = 31,
    placeable_damaged = 32,
    placeable_death = 33,
    placeable_heartbeat = 34,
    placeable_user_defined = 35,

    // Trigger lifecycle
    trigger_enter = 36,
    trigger_exit = 37,
    trigger_heartbeat = 38,
    trigger_user_defined = 39,

    custom = 40,
    placeable_inventory_disturbed = 41,
};

struct GameEvent {
    ObjectHandle target{}; // Owning object whose script slot resolves (self).
    ObjectHandle actor{};  // Secondary object (enterer, attacker, item, user; other).
    int32_t user_defined_id = 0;
    GameEventKind kind = GameEventKind::none;
    uint8_t _pad[3]{};

    bool operator==(const GameEvent&) const = default;
};
static_assert(sizeof(GameEvent) == 24);
static_assert(std::is_trivially_copyable_v<GameEvent>);

// Bounded FIFO queue for deferred non-reentrant gameplay lifecycle events.
// Events beyond capacity are dropped explicitly and counted in dropped_count.
struct GameEventQueue {
    std::vector<GameEvent> pending;
    size_t capacity = default_game_event_queue_capacity;
    size_t dropped_count = 0;

    void clear() noexcept
    {
        pending.clear();
        dropped_count = 0;
    }
};

// Appends valid events (kind != none) up to queue.capacity. Returns number accepted.
size_t enqueue_game_events(GameEventQueue& queue, std::span<const GameEvent> events);

// Moves all queued events into out (appending to out) and clears queue.pending.
size_t drain_game_events(GameEventQueue& queue, std::vector<GameEvent>& out);

// Batch transform: resolves each GameEvent's target script ResRef from native
// Module/Area script slots or startup-cached profile propset slots.
// Missing objects, unknown kinds, or unconfigured slots produce empty Resrefs.
// Mismatched span sizes reject explicitly and return false.
bool resolve_game_event_scripts(nw::smalls::Runtime& rt,
    std::span<const GameEvent> events,
    std::span<Resref> out_scripts);

// Batch transform: resolves each speaker's authored conversation ResRef
// (Creature, Door, or Placeable) via startup-cached profile propset slots.
// Invalid handles, unsupported object types, or missing slots produce empty Resrefs.
bool resolve_conversation_resrefs(nw::smalls::Runtime& rt,
    std::span<const ObjectHandle> speakers,
    std::span<Resref> out_resrefs);

enum class GameScriptStatus : uint8_t {
    ok = 0,
    missing = 1,
    gas_exhausted = 2,
    runtime_error = 3,
};

struct GameScriptResult {
    GameScriptStatus status = GameScriptStatus::missing;
    bool bool_value = false;
    uint64_t gas_used = 0;
    std::string error;
    std::optional<glm::vec3> position; // Spawn button script destination in the entry area.
};

// Executes one bounded Smalls gameplay script ("module" or "module:function").
// Passes 0, 1 (self), or 2 (self, other) arguments matching the compiled function's
// arity, scopes optional read-only params (for core.object.get_script_param), and
// captures condition results and optional respawn positions.
GameScriptResult execute_game_script(nw::smalls::Runtime& rt,
    StringView spec,
    StringView default_fn,
    ObjectHandle self,
    ObjectHandle other,
    uint64_t gas_limit,
    std::span<const std::pair<String, String>> params = {});

} // namespace nw::gameplay
