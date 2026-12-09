#pragma once

#include <nw/objects/ObjectHandle.hpp>
#include <nw/render/render_context.hpp>

#include <glm/vec3.hpp>

#include <cstdint>
#include <span>

namespace nw::render::viewer {

class AreaRenderScene;
struct PreviewScene;

struct CameraOcclusionConfig {
    bool enabled = false;
    glm::vec3 focus_position{0.0f};
    // Strictly protects floors/terrain at or below this world Z from triggering
    // character silhouettes.
    float floor_cutoff_z = 0.5f;
    nw::ObjectHandle ignored_object{};
    float probe_radius = 0.35f;
};

struct CameraOcclusionQuery {
    glm::vec3 camera_position{0.0f};
    glm::vec3 focus_position{0.0f};
    float floor_cutoff_z = 0.5f;
    float probe_radius = 0.35f;
    nw::ObjectHandle ignored_object{};
};

struct CameraOcclusionQueryResult {
    uint32_t tested_record_count = 0;
    uint32_t bounds_hit_record_count = 0;
    bool occluded = false;
    bool valid = false;
};

// Retained per-session sightline occlusion state used to gate the depth-fail
// occluded character silhouette pass.
struct AreaCameraOcclusionFrame {
    bool occluded = false;
    bool active = false;

    void clear() noexcept
    {
        occluded = false;
        active = false;
    }
};

// Batch transform: evaluates N camera-to-focus sightline queries against
// AreaRenderScene. Sets out_results[i].occluded = true when any solid tile,
// placeable, or door blocks sightline above floor_cutoff_z. Invalid/non-finite
// queries produce out_results[i].valid = false without failing valid siblings.
[[nodiscard]] bool evaluate_area_camera_occlusion_queries(
    std::span<const CameraOcclusionQuery> queries,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<CameraOcclusionQueryResult> out_results) noexcept;

// Single-camera per-frame update updating retained silhouette sightline state
// and returning the SceneCameraOcclusion payload for RenderContext.
[[nodiscard]] nw::render::SceneCameraOcclusion update_area_camera_occlusion_frame(
    AreaCameraOcclusionFrame& frame,
    const CameraOcclusionConfig& config,
    const glm::vec3& camera_position,
    const AreaRenderScene& records,
    const PreviewScene& scene) noexcept;

} // namespace nw::render::viewer
