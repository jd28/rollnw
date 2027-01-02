#pragma once

#include "play_sounds.hpp"

#include "live_play_hud.hpp"
#include "live_session.hpp"
#include "pc_input.hpp"
#include "preview_session.hpp"

#ifdef ROLLNW_WITH_SERVER
#include "live_connection.hpp"
#endif

#include <nw/nav/NavGeometry.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectHandle.hpp>
#include <nw/physics/PhysicsCamera.hpp>
#include <nw/physics/PhysicsNwnGeometry.hpp>
#include <nw/physics/PhysicsWorld.hpp>
#include <nw/render/viewer/preview_model_animation.hpp>
#include <nw/render/viewer/preview_scene.hpp>
#include <nw/render/viewer/session.hpp>

#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>
#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::toolset {

constexpr float k_live_camera_focus_height_offset = 1.25f;
constexpr float k_live_walk_speed_threshold = 0.15f;
constexpr float k_live_run_speed_threshold = 3.5f;
constexpr uint8_t k_live_door_side_auto = 0xffu;
constexpr float k_live_hold_steer_deadzone_m = 0.45f;
constexpr double k_live_hold_steer_delay_s = 0.28;

enum class LivePlayTargetKind : uint8_t {
    invalid = 0,
    endpoint = 1,
    module_path = 2,
};

// Classifies a `--play <target>` argument into host:port endpoint vs module path.
// Rejects empty strings or malformed endpoints with port 0.
[[nodiscard]] LivePlayTargetKind classify_live_play_target(std::string_view target) noexcept;

enum class LiveWorldClickKind : uint8_t {
    none = 0,
    ground = 1,
    door = 2,
    placeable = 3,
    item = 4,
    creature = 5,
    remains = 6,
};

struct LiveWorldClickInput {
    LiveWorldClickKind kind = LiveWorldClickKind::none;
    ObjectHandle target{};
    glm::vec3 point{0.0f};
    uint32_t door_index = UINT32_MAX;
    uint8_t door_side = 0;
    bool hostile_modifier = false;
    bool dm_teleport_modifier = false;
};

// Batch transform: maps world click hits into discrete LiveActionRequest rows.
// Mismatched span sizes clear outputs and return false. Out-of-range kinds,
// non-finite ground points, invalid handles, or invalid door indices/sides emit
// std::nullopt for that row without affecting sibling rows.
bool build_live_world_click_commands(std::span<const LiveWorldClickInput> inputs,
    std::span<std::optional<LiveActionRequest>> outputs) noexcept;

// Singular event wrapper (count = 1) over build_live_world_click_commands.
[[nodiscard]] std::optional<LiveActionRequest> build_live_world_click_command(
    const LiveWorldClickInput& input) noexcept;

// Computes a normalized 2D world-space steering axis from actor_position toward
// cursor_ground_point for LMB click-and-hold navigation. Returns false when
// inputs are non-finite or the cursor is within k_live_hold_steer_deadzone_m.
[[nodiscard]] bool compute_live_hold_steer_axis(const glm::vec3& actor_position,
    const glm::vec3& cursor_ground_point,
    glm::vec2& out_world_axis) noexcept;

// Reusable per-frame render-row scratch produced from LivePlaySession without
// touching ObjectManager. Retains allocations across frames.
struct LiveSceneFrameUpdates {
    std::vector<LiveActorRenderPose> poses;
    struct Damage {
        uint32_t pose_index;
        float progress;
        int32_t amount;
        bool critical;
    };
    std::vector<Damage> damage;
    std::vector<nw::ObjectSpatialState> spatial_rows;
    std::vector<render::viewer::AreaCreatureAnimationInput> creature_animations;
    std::vector<render::viewer::AreaDoorAnimationInput> door_animations;
    absl::flat_hash_map<uint64_t, nav::NavDoorState> previous_door_states;
    bool has_camera_heading = false;
    bool has_camera_focus = false;
};

// Pure locomotion mapper from replicated pose flags/locomotion/speed into
// viewer AreaCreatureLocomotion (idle/walk/run/strafe/turn/dead).
[[nodiscard]] render::viewer::AreaCreatureLocomotion resolve_live_creature_locomotion(
    const LiveActorRenderPose& pose) noexcept;

// Pure batch render-row extractor: samples interpolated actor poses at
// render_time_s, emits ObjectSpatialState rows, creature animation inputs,
// door animation inputs (with transition detection), and updates camera.focus
// to the controlled actor's interpolated position (+ height offset).
// Non-finite render_time_s clears output vectors and returns false.
// Zero ObjectManager / GPU / SDL dependencies.
bool build_live_scene_frame_updates(const LivePlaySession& session,
    double render_time_s,
    PreviewCameraState& camera,
    LiveSceneFrameUpdates& out, render::viewer::PreviewScene* scene = nullptr);

// Project only active hits against the current camera and target models.
// Culled, unavailable and off-screen targets produce no HUD rows.
void project_live_damage_numbers(const LiveSceneFrameUpdates& frame, ObjectHandle controlled_actor,
    const render::viewer::ViewerSession& viewer, render::viewer::ViewerViewport viewport,
    std::vector<LiveDamageNumber>& out);

// Both preview and replicated actors use the same confirmed hit positions.
void sync_effect_visuals(render::viewer::PreviewScene& scene, std::span<const EffectVisual> effects);
void play_visuals(render::viewer::PreviewScene& scene, std::span<const VisualCue> cues, PlaySounds& sounds);

// A confirmed drink pulses one reusable world-space emitter per installed scene.
void emit_potion_healing(render::viewer::PreviewScene& scene, glm::vec3 position);

void apply_cast_animation(render::viewer::AreaCreatureAnimationInput& input, float seconds,
    int32_t domain, int32_t ability, uint32_t duration_ticks, render::viewer::PreviewScene* scene);
void sync_cast_visuals(render::viewer::PreviewScene& scene, std::span<const render::viewer::AreaCreatureAnimationInput> animations, PlaySounds& sounds);
void apply_item_animation(render::viewer::AreaCreatureAnimationInput& input, uint16_t pose) noexcept;

[[nodiscard]] bool is_live_lootable_remains(const LivePlaySession& session, ObjectHandle target) noexcept;
[[nodiscard]] bool is_live_hostile(const LivePlaySession& session, ObjectHandle target) noexcept;

// Batch transform: maps authoritative simulation tick numbers into normalized
// viewer day/night cycle elapsed seconds in [0, kAreaDayNightCycleSeconds)
// using the module's start_hour, dawn_hour, dusk_hour, minutes_per_hour, and
// ticks_per_second. Mismatched span sizes fill outputs with 0.0f and return false.
// Out-of-range config fields fall back to NWN defaults (13h start, 6h dawn,
// 18h dusk, 2 min/hour, 60 ticks/sec).
bool compute_live_day_night_elapsed_seconds_batch(const ModuleTimeConfig& config,
    std::span<const uint64_t> ticks,
    std::span<float> out_elapsed) noexcept;

// Singular wrapper (count = 1) over compute_live_day_night_elapsed_seconds_batch.
[[nodiscard]] float compute_live_day_night_elapsed_seconds(
    const ModuleTimeConfig& config,
    uint64_t tick) noexcept;

// Continuous fractional-tick variant for smooth per-frame day/night progression
// between discrete 20 Hz server pose packets (no second-hand stepping).
[[nodiscard]] float compute_live_day_night_elapsed_seconds_continuous(
    const ModuleTimeConfig& config,
    double continuous_tick) noexcept;

// Estimates the smooth continuous server tick at render_time_s using the
// dejittered pose_clock_origin_s, clamped within +-6 ticks of last_pose_tick
// and frozen when paused.
[[nodiscard]] double compute_live_continuous_tick(
    const LivePlaySession& session,
    double render_time_s) noexcept;

// Applies PreviewCameraState orbit parameters to a ViewerSession Camera.
void apply_live_preview_camera(render::viewer::Camera& target,
    const PreviewCameraState& source) noexcept;

// Applies the gameplay orbit and its authored cutaway sightline. An available
// physics world protects clearance at the eye. The requested orbit is read-only.
void apply_live_preview_camera_with_occlusion(render::viewer::ViewerSession& viewer,
    const PreviewCameraState& source,
    ObjectHandle controlled_actor,
    float dt_seconds,
    const physics::PhysicsWorldState* physics_world = nullptr,
    physics::PhysicsCameraState* camera_physics_state = nullptr,
    bool reset_camera_smoothing = false) noexcept;

// Live and preview cameras share the same query-only WOK terrain and walls.
// Fills adjacency only for tilesets requiring boundary extrusion.
bool build_gameplay_camera_world(nav::NavGeometry& tile_geom,
    physics::PhysicsWorldState& out_world,
    physics::NwnAreaPhysicsHandles& out_handles,
    physics::NwnPhysicsHullStats& out_stats);

bool build_live_area_physics_world(const server::AreaViewSnapshot& snapshot,
    physics::PhysicsWorldState& out_world,
    physics::NwnAreaPhysicsHandles& out_handles,
    physics::NwnPhysicsHullStats& out_stats, nav::NavGeometry* ground = nullptr);

// Builds a gameplay-mode (nw::ObjectVisualRenderMode::game, zero editor helpers)
// external PreviewScene from a replicated AreaViewSnapshot using local resman.
// Gracefully skips creatures whose visual models are missing from resman.
bool build_live_area_preview_scene(const server::AreaViewSnapshot& snapshot,
    render::viewer::PreviewRenderResources& resources,
    std::unique_ptr<render::viewer::PreviewScene>& out_scene,
    std::vector<ObjectHandle>& out_installed_actors,
    std::string& error);

// Collects door handles and corresponding server door indices for viewport
// door hit-testing. Merges session.area_view doors with authoritative indices
// and states from session.doors. When closed_only is true, omits non-transition
// doors known to be open so clicks pass through open doorways.
void collect_live_door_pick_candidates(const LivePlaySession& session,
    std::vector<ObjectHandle>& out_handles,
    std::vector<uint32_t>& out_indices,
    bool closed_only = false);

// Collects all genuinely interactive live-play pick candidates (closed or
// open-transition doors, usable non-static placeables, ground items, and
// pickable creatures) in deterministic unique order, plus parallel door
// handle/index lookup tables for resolving door hits in one unified raycast.
void collect_live_interactive_pick_candidates(const LivePlaySession& session,
    std::vector<ObjectHandle>& out_door_handles,
    std::vector<uint32_t>& out_door_indices,
    std::vector<ObjectHandle>& out_interactive_handles);

// Resolves replicated nw::object_interact_* bitmask for an object in session.area_view.
// When an older/synthetic snapshot omits interaction_flags, defaults doors/placeables/
// items/creatures to nw::object_interact_usable.
[[nodiscard]] uint8_t lookup_live_object_interaction_flags(
    const LivePlaySession& session,
    ObjectHandle handle) noexcept;

// Returns true when a door is currently known to be open in session.doors.
[[nodiscard]] bool is_live_door_open(
    const LivePlaySession& session,
    ObjectHandle handle) noexcept;

// Returns true when a placed placeable is usable or has an inventory.
[[nodiscard]] bool is_live_placeable_usable(
    const LivePlaySession& session,
    ObjectHandle handle) noexcept;

// Cached world-space frame for a door or placeable carrying interactive visual
// indicators (area transition, locked, trapped). Built once on area install so
// door frames stay anchored to the doorway even after a door swings open.
struct LiveInteractiveOverlayAnchor {
    ObjectHandle handle{};
    glm::vec3 origin{0.0f};
    glm::vec3 tangent{1.0f, 0.0f, 0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec3 bounds_min{0.0f};
    glm::vec3 bounds_max{0.0f};
    float half_width = 0.85f;
    float height = 2.4f;
    uint8_t flags = 0u;
};

// Cached world-space polygon for a trigger carrying interactive transition or
// trap indicators. Area transition triggers are painted on hover (like NWN).
struct LiveTriggerOverlayAnchor {
    ObjectHandle handle{};
    std::vector<glm::vec3> world_points;
    float highlight_height = 0.65f;
    uint8_t flags = 0u;
};

// Returns the handle of the first interactive trigger polygon containing the
// given ground world point (2D XY ray-casting), or ObjectHandle{} if none.
[[nodiscard]] ObjectHandle find_live_hovered_trigger(
    std::span<const LiveTriggerOverlayAnchor> triggers,
    const glm::vec3& world_point) noexcept;

// Intersects a viewport ray (origin + t * displacement, t in (0, 1]) against
// the flat doorway planes of currently OPEN area-transition doors so hovering
// or clicking the open doorway space itself activates the transition.
[[nodiscard]] ObjectHandle find_live_hovered_open_transition_door(
    const LivePlaySession& session,
    std::span<const LiveInteractiveOverlayAnchor> anchors,
    const glm::vec3& ray_origin,
    const glm::vec3& ray_displacement) noexcept;

// Batch transform: builds translucent world-space indicators for area
// transitions (cyan/blue doorway glow + hover-painted trigger transition
// polygons), trapped doors/placeables/triggers (crimson warning frame), and
// locked doors/placeables (amber-gold lock indicator).
// Rejects mismatched door_open_flags size by clearing outputs and returning false.
bool build_live_interactive_overlays(
    std::span<const LiveInteractiveOverlayAnchor> anchors,
    std::span<const uint8_t> door_open_flags,
    std::span<const LiveTriggerOverlayAnchor> trigger_anchors,
    ObjectHandle hovered_target,
    std::vector<render::viewer::DebugShapeVertex>& out_vertices,
    std::vector<uint32_t>& out_indices);

// Resolves the 16-direction click-and-hold navigation semantic cursor role
// ("game_hold_00".."game_hold_15", or "game_walk" within the center deadzone).
[[nodiscard]] const char* select_live_hold_cursor_name(
    glm::vec2 viewport_center,
    glm::vec2 cursor_point) noexcept;

// Resolves the semantic live-play hover cursor role ("game_door", "game_lock",
// "game_trap", "game_transition", "game_use", "game_pickup", "game_talk",
// "game_attack", "game_walk", or "game_default") matching click priority.
[[nodiscard]] bool live_click_attacks(const LivePlaySession& session, ObjectHandle target, bool modifier) noexcept;
[[nodiscard]] const char* resolve_live_hover_cursor_name(
    const LivePlaySession& session,
    ObjectHandle hovered_door,
    ObjectHandle hovered_object,
    bool has_ground_hit,
    bool hostile_modifier = false,
    ObjectHandle hovered_trigger = ObjectHandle{}) noexcept;

// Reusable scratch for the active quickbar targeting gesture in all three modes.
struct GroundAim {
    gameplay::GroundPatch patch;
    std::vector<glm::vec3> enemies;
    std::vector<gameplay::GroundRay> rays;
    std::vector<render::viewer::DebugShapeVertex> vertices;
    std::vector<uint32_t> indices;
    bool visible = false;
};

bool build_ground_indicator(GroundAim& aim, gameplay::GroundMesh mesh, glm::vec3 point, glm::vec3 caster, float radius);

// Owner of live-play client state, transport, follow camera, scene membership,
// reusable render-row scratch, and HUD snapshot. Zero SDL or RmlUi ownership.
struct LivePlayRuntime {
    LivePlaySession session;
#ifdef ROLLNW_WITH_SERVER
    LiveConnection connection;
#endif
    PreviewCameraState camera;
    PreviewFixedStepState fixed_step;
    std::array<PreviewInputSample, pc_max_ticks_per_frame> tick_inputs{};
    LivePlayHudState hud;
    LiveSceneFrameUpdates frame_updates;
    PlaySounds pending_sounds;
    std::vector<LiveDamageNumber> damage_numbers;
    std::vector<ObjectHandle> ground_items;
    bool locate_items = false;

    // Installed external area scene tracking & dynamic AOI actor membership.
    bool scene_installed = false;
    bool scene_build_failed = false;
    uint64_t installed_scene_generation = 0;
    uint64_t installed_area_switch_generation = 0;
    ObjectHandle installed_area_handle{};
    uint64_t installed_area_sequence = 0;
    uint64_t failed_area_switch_generation = 0;
    ObjectHandle failed_area_handle{};
    uint64_t failed_area_sequence = 0;
    ObjectHandle selected_target{};
    bool dm_jump_targeting = false;
    double last_camera_render_time_s = -1.0;
    absl::flat_hash_set<uint64_t> scene_actors;
    absl::flat_hash_set<uint64_t> installed_bags;
    std::vector<ObjectHandle> lootable_actors;
    absl::flat_hash_set<uint64_t> skipped_actors;
    absl::flat_hash_map<uint64_t, glm::vec3> installed_items;

    // Reusable scratch for interactive/door hit-testing and membership reconciliation.
    std::vector<ObjectHandle> door_handles_scratch;
    std::vector<uint32_t> door_indices_scratch;
    std::vector<ObjectHandle> interactive_handles_scratch;

    // Cached interactive world overlays (door transitions, trigger transitions, locked/trapped markers).
    std::vector<LiveInteractiveOverlayAnchor> overlay_anchors;
    std::vector<LiveTriggerOverlayAnchor> trigger_overlay_anchors;
    std::vector<uint8_t> overlay_door_open_scratch;
    std::vector<render::viewer::DebugShapeVertex> overlay_vertices_scratch;
    std::vector<uint32_t> overlay_indices_scratch;
    ObjectHandle hovered_overlay_target{};
    uint64_t last_overlay_state_hash = 0;
    bool overlays_dirty = false;

    // LMB click-and-hold continuous world-relative steering state.
    bool lmb_ground_held = false;
    bool lmb_hold_steering = false;
    double lmb_hold_start_s = 0.0;
    glm::vec2 lmb_hold_start_point{0.0f};
    glm::vec2 lmb_hold_cursor_point{0.0f};

    // Per-area query-only physics world for camera terrain/ground clearance
    // and future dynamic/world queries.
    nav::NavGeometry ground_geometry;
    Vector<uint8_t> ground_walkable;
    nav::NavObjectObstacleSnapshot ground_obstacles;
    [[nodiscard]] gameplay::GroundMesh ground_mesh() noexcept;
    physics::PhysicsWorldState physics_world;
    physics::NwnAreaPhysicsHandles physics_handles;
    physics::PhysicsCameraState camera_physics_state;
    bool physics_world_ready = false;

    // Launch/connection metadata.
    std::string target;
    LivePlayTargetKind target_kind = LivePlayTargetKind::invalid;
    server::RunMode run_mode = server::RunMode::live_game;
    server::SimSessionRole requested_role = server::SimSessionRole::player;
    bool local_server_connecting = false;
    std::string diagnostic;
};

// Resets scene membership and runtime state without dropping capacity.
void reset_live_play_runtime(LivePlayRuntime& runtime) noexcept;

// Synchronizes LivePlaySession into ViewerSession for one frame:
//  1. Installs the gameplay external PreviewScene once session.area_view arrives.
//  2. Reconciles dynamic AOI actor joins/leaves via update_prepared_area_memberships.
//  3. Builds batch spatial/creature-anim/door-anim rows and applies them + follow camera.
// Returns true when an external live scene is active and ready to draw.
bool sync_live_play_scene(LivePlayRuntime& runtime,
    render::viewer::ViewerSession& viewer,
    double render_time_s);

} // namespace nw::toolset
