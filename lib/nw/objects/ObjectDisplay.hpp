#pragma once

#include "ObjectHandle.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nw {

// Per-object interaction capability bitmask replicated to live clients.
constexpr uint8_t object_interact_usable = 1u << 0;     // Interactive door, usable/inventory placeable, item, or creature.
constexpr uint8_t object_interact_inventory = 1u << 1;  // Placeable has an openable inventory.
constexpr uint8_t object_interact_locked = 1u << 2;     // Door or placeable is currently locked.
constexpr uint8_t object_interact_transition = 1u << 3; // Door has a linked area transition target.
constexpr uint8_t object_interact_trapped = 1u << 4;    // Door or placeable is currently trapped.
constexpr uint8_t object_interact_mask = 0x1Fu;

// Consumer projection layouts, not profile storage. Marker diagnostics own their
// text and model names. Sound fields describe the existing radius/elevation
// display. Profiles resolve their own schemas/rules into these rows.
struct ObjectMarkerDisplay {
    std::string model;
    int32_t appearance = -1;
    std::string error;
    bool valid() const noexcept { return appearance >= 0 && !model.empty() && error.empty(); }
};
struct ObjectSoundDisplay {
    bool operator==(const ObjectSoundDisplay&) const = default;
    float distance_min = 0.0f, distance_max = 0.0f, elevation = 0.0f;
    bool positional = false, random_position = false;
};
struct ObjectNameSelection {
    ObjectHandle object{};
    bool last = false;
};

// Profile display v1. Indices match core.display. Clip names are ordered
// alternatives. One-shot windows and offsets are seconds from the combat event.
enum class CreatureMotion : uint8_t {
    idle,
    walk,
    run,
    back,
    strafe_left,
    strafe_right,
    turn_left,
    turn_right,
    pickup,
    draw_right,
    draw_left,
    ready,
    armed_ready,
    swing,
    armed_swing,
    dodge,
    flinch,
    fall,
    dead,
    drink,
    conjure,
    cast,
    count,
};
struct CreatureAnimationDisplay {
    std::vector<std::string> clips;
    // Optional second guard and its outgoing swing. Both use the same window.
    std::vector<std::string> alternate_clips;
    float delay = 0.0f;
    float duration = 0.0f;
};
struct CreatureAnimationSet {
    std::array<CreatureAnimationDisplay, static_cast<size_t>(CreatureMotion::count)> rows;
    const CreatureAnimationDisplay& operator[](CreatureMotion motion) const noexcept
    {
        return rows[static_cast<size_t>(motion)];
    }
};

// Immutable until the selected profile is unloaded.
const CreatureAnimationSet& creature_animations();

// Profile inputs are opaque integers; no native creature or propset is required.
struct CreatureModelSelection {
    int32_t appearance = -1, body_variant = 0;
};

// Ordered root candidates and already-resolved assembly policy. Owned for use
// across asynchronous acquisition; no resource or VM references escape.
struct CreatureModelDisplay {
    std::vector<std::string> models;
    std::string error;
    float wing_tail_scale = 1.0f, helmet_scale = 1.0f, hand_item_scale = 1.0f;
    bool humanoid = false, hand_item_visible = true;
    bool valid() const noexcept { return error.empty() && !models.empty(); }
};

struct CreatureModelBinding {
    CreatureModelSelection selection;
    CreatureModelDisplay display;
    std::string model; // First available candidate, fixed before acquisition.
};

// Metadata only; the profile interprets its model-kind/slot vocabulary.
struct SceneModelSelection {
    int32_t type = 0, kind = 0, slot = -1, part = 0;
    bool humanoid = false, hand_item_visible = true;
};
struct ToolsetModelSelection {
    int32_t type = 0;
    bool positional = false, random_position = false;
};
struct ToolsetModelDisplay {
    std::string model; // Empty means procedural fallback, with no resource request.
    float scale = 1.0f;
    bool render = true; // False means CPU geometry, not textured rendering.
};

struct ObjectSoundDisplayBatchStats {
    size_t input_count = 0;
    size_t output_count = 0;
    size_t rejected_count = 0;
};

// Best-effort per-row projection over the selected profile's marker/sound
// display hooks. Shape mismatch rejects without mutating marker outputs;
// individual stale or invalid handles reject only their corresponding row.
bool read_marker_displays(std::span<const ObjectHandle> markers,
    std::span<ObjectMarkerDisplay> states);

ObjectSoundDisplayBatchStats read_sound_displays(
    std::span<const ObjectHandle> sounds,
    std::span<ObjectSoundDisplay> states,
    std::span<uint8_t> valid);

[[nodiscard]] std::optional<ObjectSoundDisplay>
read_sound_display(ObjectHandle sound);

} // namespace nw
