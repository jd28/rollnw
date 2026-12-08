#pragma once

#include "live_play_hud.hpp"
#include "live_session.hpp"
#include "pc_input.hpp"
#include "preview_session.hpp"

#ifdef ROLLNW_WITH_SERVER
#include "live_connection.hpp"
#endif

#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectHandle.hpp>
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

// Reusable per-frame render-row scratch produced from LivePlaySession without
// touching ObjectManager. Retains allocations across frames.
struct LiveSceneFrameUpdates {
    std::vector<LiveActorRenderPose> poses;
    std::vector<nw::ObjectSpatialState> spatial_rows;
    std::vector<render::viewer::AreaCreatureAnimationInput> creature_animations;
    std::vector<render::viewer::AreaDoorAnimationInput> door_animations;
    absl::flat_hash_map<uint64_t, nav::NavDoorState> previous_door_states;
    ObjectHandle camera_aligned_actor{};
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
    LiveSceneFrameUpdates& out);

// Applies look_axis, zoom_axis, and zoom_delta from a translated PreviewInputSample
// onto the follow camera with explicit pitch and distance clamping.
// Rejects non-finite inputs without mutating camera.
bool update_live_follow_camera(PreviewCameraState& camera,
    const PreviewInputSample& sample,
    double frame_seconds) noexcept;

// Batch transform: maps authoritative simulation tick numbers into normalized
// viewer day/night cycle elapsed seconds in [0, kAreaDayNightCycleSeconds)
// using the module's start_hour, dawn_hour, dusk_hour, minutes_per_hour, and
// ticks_per_second. Mismatched span sizes fill outputs with 0.0f and return false.
// Out-of-range config fields fall back to NWN defaults (13h start, 6h dawn,
// 18h dusk, 2 min/hour, 60 ticks/sec).
bool compute_live_day_night_elapsed_seconds_batch(const LiveModuleTimeConfig& config,
    std::span<const uint64_t> ticks,
    std::span<float> out_elapsed) noexcept;

// Singular wrapper (count = 1) over compute_live_day_night_elapsed_seconds_batch.
[[nodiscard]] float compute_live_day_night_elapsed_seconds(
    const LiveModuleTimeConfig& config,
    uint64_t tick) noexcept;

// Applies PreviewCameraState orbit parameters to a ViewerSession Camera.
void apply_live_preview_camera(render::viewer::Camera& target,
    const PreviewCameraState& source) noexcept;

// Builds a gameplay-mode (nw::ObjectVisualRenderMode::game, zero editor helpers)
// external PreviewScene from a replicated AreaViewSnapshot using local resman.
// Gracefully skips creatures whose visual models are missing from resman.
bool build_live_area_preview_scene(const server::AreaViewSnapshot& snapshot,
    render::viewer::PreviewRenderResources& resources,
    std::unique_ptr<render::viewer::PreviewScene>& out_scene,
    std::vector<ObjectHandle>& out_installed_actors,
    std::string& error);

// Collects door handles and corresponding server door indices for viewport
// door hit-testing. Prefers authoritative session.doors, falling back to doors
// in session.area_view before the first door state event arrives.
void collect_live_door_pick_candidates(const LivePlaySession& session,
    std::vector<ObjectHandle>& out_handles,
    std::vector<uint32_t>& out_indices);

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
    absl::flat_hash_set<uint64_t> scene_actors;
    absl::flat_hash_set<uint64_t> skipped_actors;

    // Reusable scratch for door hit-testing and membership reconciliation.
    std::vector<ObjectHandle> door_handles_scratch;
    std::vector<uint32_t> door_indices_scratch;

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
