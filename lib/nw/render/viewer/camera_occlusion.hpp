#pragma once

#include <nw/objects/ObjectHandle.hpp>
#include <nw/render/model.hpp>
#include <nw/render/render_context.hpp>

#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace nw::render::viewer {

class AreaRenderScene;
struct PreviewScene;

struct CameraOcclusionConfig {
    bool enabled = false;
    bool character_silhouette = true;
    glm::vec3 focus_position{0.0f};
    // Strictly protects floors/terrain at or below this world Z from triggering
    // character silhouettes or foreground tile fade.
    float floor_cutoff_z = 0.5f;
    nw::ObjectHandle ignored_object{};
    float probe_radius = 0.35f;
    // Smooth fade transition durations (seconds) for source-authored tile_fade
    // primitives. Zero or negative snaps immediately.
    float fade_out_seconds = 0.16f;
    float fade_in_seconds = 0.22f;
    // While panned, keep the actor's sightline as well as the view's cutaway.
    std::optional<glm::vec3> actor_focus;
};

struct CameraOcclusionQuery {
    glm::vec3 camera_position{0.0f};
    glm::vec3 focus_position{0.0f};
    float floor_cutoff_z = 0.5f;
    float probe_radius = 0.35f;
    nw::ObjectHandle ignored_object{};
    bool test_solid = true;
};

struct CameraOcclusionQueryResult {
    uint32_t tested_record_count = 0;
    uint32_t bounds_hit_record_count = 0;
    uint32_t faded_record_begin = 0;
    uint32_t faded_record_count = 0;
    uint32_t eye_record_count = 0;    // prefix of direct hits intersecting the eye probe
    uint32_t direct_record_count = 0; // prefix before adjacent tiles
    // True when any solid (non-fadeable: tile_fade 0 or 2 base cap) geometry
    // blocks sightline above floor_cutoff_z (gates the depth-fail character
    // silhouette pass).
    bool occluded = false;
    // True when any source-authored fadeable (tile_fade 1 or 4) geometry blocks
    // sightline or encloses the camera eye.
    bool fade_occluded = false;
    bool valid = false;
};

// Direct hits dissolve authored 1 and 4 meshes. Adjacency dissolves only 4.
// Both channels are finite opacity reductions in [0, 1].
struct TileCutaway {
    float direct = 0.0f;
    float neighbor = 0.0f;

    [[nodiscard]] bool active(float threshold) const noexcept { return direct > threshold || neighbor > threshold; }

    [[nodiscard]] float amount(uint8_t tile_fade) const noexcept
    {
        if (tile_fade == kTileFadeNeighbor) { return std::max(direct, neighbor); }
        return tile_fade == kTileFadeFadeable ? direct : 0.0f;
    }
};

[[nodiscard]] inline TileCutaway tile_cutaway_at(std::span<const TileCutaway> fades, size_t model) noexcept
{
    if (model >= fades.size()) { return {}; }
    const auto bounded = [](float amount) { return std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 0.0f; };
    return {bounded(fades[model].direct), bounded(fades[model].neighbor)};
}

// Retained per-session sightline occlusion state used to gate the depth-fail
// occluded character silhouette pass and smooth whole-mesh tile_fade opacity.
struct AreaCameraOcclusionFrame {
    bool occluded = false;
    bool fade_occluded = false;
    bool active = false;
    bool has_active_fades = false;
    // Dense per-model fade factor indexed by PreviewScene::static_models index.
    // Value in [0.0, 1.0]: 0.0 = opaque, 1.0 = completely faded.
    std::vector<TileCutaway> model_fade_amounts;
    // Scratch buffers retained across frames to avoid per-frame allocations.
    std::vector<uint32_t> faded_record_indices;
    std::vector<uint8_t> target_model_faded;

    [[nodiscard]] std::span<const TileCutaway> active_model_fade_amounts() const noexcept
    {
        return (active && has_active_fades)
            ? std::span<const TileCutaway>{model_fade_amounts}
            : std::span<const TileCutaway>{};
    }

    void clear() noexcept
    {
        occluded = false;
        fade_occluded = false;
        active = false;
        has_active_fades = false;
        model_fade_amounts.clear();
        faded_record_indices.clear();
        target_model_faded.clear();
    }
};

// Distance to the nearest authored cutaway surface in units of the probe
// radius, clamped to [0, 1]. Missing geometry and invalid inputs return 1.
void measure_camera_tile_clearances(std::span<const CameraOcclusionQuery> queries,
    const AreaRenderScene& records, const PreviewScene& scene, std::span<float> clearances) noexcept;

// Batch transform: evaluates N camera-to-focus sightline queries against
// AreaRenderScene. Sets out_results[i].occluded = true when any solid
// (tile_fade 0 or 2 base cap) tile, placeable, or door blocks sightline above
// floor_cutoff_z, and sets fade_occluded + appends unique faded record indices
// (including 8-neighbor tile_fade == 4 propagation and camera-enclosing
// fadeable primitives) into out_faded_record_indices when non-null.
// Invalid/non-finite queries produce out_results[i].valid = false without
// failing valid siblings.
[[nodiscard]] bool evaluate_area_camera_occlusion_queries(
    std::span<const CameraOcclusionQuery> queries,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    std::span<CameraOcclusionQueryResult> out_results,
    std::vector<uint32_t>* out_faded_record_indices = nullptr) noexcept;

// Single-camera per-frame update updating retained silhouette sightline state
// and per-model smooth tile_fade amounts, returning SceneCameraOcclusion for
// RenderContext. Non-positive dt_seconds snaps fades directly to target.
[[nodiscard]] nw::render::SceneCameraOcclusion update_area_camera_occlusion_frame(
    AreaCameraOcclusionFrame& frame,
    const CameraOcclusionConfig& config,
    const glm::vec3& camera_position,
    const AreaRenderScene& records,
    const PreviewScene& scene,
    float dt_seconds = 0.0f) noexcept;

} // namespace nw::render::viewer
