#include "PhysicsCamera.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace nw::physics {
namespace {

[[nodiscard]] bool is_finite(float v) noexcept
{
    return std::isfinite(v);
}

[[nodiscard]] bool is_finite(const glm::vec3& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool config_valid(const PhysicsCameraConfig& c) noexcept
{
    return is_finite(c.probe_radius) && c.probe_radius > 0.0f
        && is_finite(c.wall_skin_width) && c.wall_skin_width >= 0.0f
        && is_finite(c.min_collision_distance) && c.min_collision_distance > 0.0f
        && is_finite(c.ground_clearance) && c.ground_clearance >= 0.0f
        && is_finite(c.zoom_tau_s) && c.zoom_tau_s >= 0.0f
        && is_finite(c.pitch_up_tau_s) && c.pitch_up_tau_s >= 0.0f
        && is_finite(c.dao_close_zoom_m) && is_finite(c.dao_far_zoom_m)
        && c.dao_far_zoom_m > c.dao_close_zoom_m
        && is_finite(c.dao_close_min_pitch_rad) && is_finite(c.dao_far_min_pitch_rad)
        && is_finite(c.ease_out_delay_s) && c.ease_out_delay_s >= 0.0f
        && is_finite(c.ease_out_tau_s) && c.ease_out_tau_s >= 0.0f;
}

constexpr size_t k_inline_batch_capacity = 16u;
constexpr float k_initial_overlap_epsilon = 1.0e-4f;
constexpr float k_ease_out_snap_epsilon = 0.01f;
constexpr float k_max_pitch_lift_rad = 1.44862328f; // 83 degrees
constexpr float k_pitch_lift_margin_rad = 0.025f;   // ~1.4 degrees roof clearance
constexpr int k_pitch_lift_search_steps = 7;

[[nodiscard]] float compute_dao_min_pitch_rad(
    const PhysicsCameraConfig& config,
    float distance) noexcept
{
    const float t = std::clamp(
        (distance - config.dao_close_zoom_m) / (config.dao_far_zoom_m - config.dao_close_zoom_m),
        0.0f, 1.0f);
    const float smooth = t * t * (3.0f - 2.0f * t);
    return config.dao_close_min_pitch_rad
        + (config.dao_far_min_pitch_rad - config.dao_close_min_pitch_rad) * smooth;
}

/// Tests whether placing the camera eye at `eye` would enter a solid structural
/// volume (hollow building/roof) or clip too close to terrain.
/// Uses a HORIZONTAL eye-altitude swept sphere from `(focus.x, focus.y, eye.z)`
/// to `eye` against `camera_structural` so an elevated camera already ABOVE a
/// building roof never false-triggers on lower walls between focus and eye.
[[nodiscard]] bool dao_eye_obstructed(
    const PhysicsWorldState& world,
    const PhysicsCameraConfig& config,
    const glm::vec3& focus,
    const glm::vec3& eye,
    PhysicsBodyId ignored_body,
    uint32_t& out_layer,
    glm::vec3& out_normal)
{
    const uint32_t structural_mask = config.collision_mask & ~config.ground_mask;
    if (structural_mask != PhysicsLayer::none) {
        const glm::vec3 horiz_origin{focus.x, focus.y, eye.z};
        const glm::vec3 horiz_disp{eye.x - focus.x, eye.y - focus.y, 0.0f};
        const float horiz_len = std::hypot(horiz_disp.x, horiz_disp.y);
        if (horiz_len > 1.0e-4f) {
            const PhysicsSphereCastInput cast_in{
                .origin = horiz_origin,
                .displacement = horiz_disp,
                .radius = config.probe_radius,
                .layer_mask = structural_mask,
                .back_face_mode = config.back_face_mode,
                .ignored_body = ignored_body,
            };
            PhysicsSphereCastHit hit{};
            (void)cast_spheres(world, std::span{&cast_in, 1u}, std::span{&hit, 1u});
            if (hit.status == PhysicsStatus::ok && hit.hit) {
                if (hit.fraction <= k_initial_overlap_epsilon) {
                    const glm::vec3 dir = horiz_disp / horiz_len;
                    const float clearance_probe = std::min(horiz_len, config.probe_radius + config.wall_skin_width + 0.02f);
                    const PhysicsRayInput forward_ray{
                        .origin = horiz_origin,
                        .displacement = dir * clearance_probe,
                        .layer_mask = structural_mask,
                        .back_face_mode = config.back_face_mode,
                        .ignored_body = ignored_body,
                    };
                    PhysicsRayHit ray_hit{};
                    (void)cast_rays(world, std::span{&forward_ray, 1u}, std::span{&ray_hit, 1u});
                    if (ray_hit.status == PhysicsStatus::ok && ray_hit.hit) {
                        out_layer = ray_hit.layer;
                        out_normal = ray_hit.normal;
                        return true;
                    }
                    const float start_offset = std::min(config.probe_radius + 0.02f, horiz_len * 0.5f);
                    const float remaining = horiz_len - start_offset;
                    if (remaining > 1.0e-4f) {
                        const PhysicsSphereCastInput retry_cast{
                            .origin = horiz_origin + dir * start_offset,
                            .displacement = dir * remaining,
                            .radius = config.probe_radius,
                            .layer_mask = structural_mask,
                            .back_face_mode = config.back_face_mode,
                            .ignored_body = ignored_body,
                        };
                        PhysicsSphereCastHit retry_hit{};
                        (void)cast_spheres(world, std::span{&retry_cast, 1u}, std::span{&retry_hit, 1u});
                        if (retry_hit.status == PhysicsStatus::ok && retry_hit.hit) {
                            out_layer = retry_hit.layer;
                            out_normal = retry_hit.normal;
                            return true;
                        }
                    }
                } else {
                    out_layer = hit.layer;
                    out_normal = hit.normal;
                    return true;
                }
            }
        }
    }

    // Keep camera eye cleanly above local terrain/hills/stairs.
    if (config.ground_mask != PhysicsLayer::none && config.ground_clearance > 0.0f) {
        const float probe_top_z = std::max(focus.z + 2.5f, eye.z + 1.5f);
        const float probe_bottom_z = eye.z - (config.ground_clearance + 0.5f);
        const PhysicsRayInput ground_ray{
            .origin = {eye.x, eye.y, probe_top_z},
            .displacement = {0.0f, 0.0f, probe_bottom_z - probe_top_z},
            .layer_mask = config.ground_mask,
            .back_face_mode = config.back_face_mode,
            .ignored_body = ignored_body,
        };
        PhysicsRayHit ground_hit{};
        (void)cast_rays(world, std::span{&ground_ray, 1u}, std::span{&ground_hit, 1u});
        if (ground_hit.status == PhysicsStatus::ok && ground_hit.hit
            && eye.z < ground_hit.position.z + config.ground_clearance) {
            out_layer = ground_hit.layer;
            out_normal = ground_hit.normal;
            return true;
        }
    }

    return false;
}

PhysicsBatchStats resolve_dao_crpg_cameras(
    const PhysicsWorldState& world,
    const PhysicsCameraConfig& config,
    std::span<const PhysicsCameraInput> inputs,
    std::span<PhysicsCameraState> states,
    std::span<PhysicsCameraResult> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};

    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        if (!is_finite(in.focus)
            || !is_finite(in.desired_eye)
            || !is_finite(in.desired_distance)
            || !(in.desired_distance > 0.0f)
            || !is_finite(in.dt_seconds)
            || in.dt_seconds < 0.0f) {
            ++stats.rejected_count;
            continue;
        }

        const glm::vec3 displacement = in.desired_eye - in.focus;
        const float seg_len = std::sqrt(
            displacement.x * displacement.x
            + displacement.y * displacement.y
            + displacement.z * displacement.z);
        if (!(seg_len > 1.0e-5f)) {
            states[i].current_distance = in.desired_distance;
            states[i].current_pitch_rad = 0.0f;
            states[i].clear_elapsed_s = 0.0f;
            states[i].collided = false;
            states[i].initialized = true;
            results[i] = {
                .resolved_eye = in.desired_eye,
                .resolved_distance = in.desired_distance,
                .resolved_pitch_rad = 0.0f,
                .hit_normal = glm::vec3{0.0f},
                .hit_layer = PhysicsLayer::none,
                .collided = false,
                .status = PhysicsStatus::ok,
            };
            ++stats.output_count;
            continue;
        }

        auto& state = states[i];

        // 1. Smooth wheel zoom glide (100% player-owned, never wall-yanked).
        if (!state.initialized || in.reset_smoothing || !is_finite(state.current_distance)) {
            state.current_distance = in.desired_distance;
        } else if (config.zoom_tau_s <= 1.0e-5f) {
            state.current_distance = in.desired_distance;
        } else if (in.dt_seconds > 0.0f) {
            const float alpha = 1.0f - std::exp(-in.dt_seconds / config.zoom_tau_s);
            state.current_distance += (in.desired_distance - state.current_distance) * alpha;
            if (std::abs(in.desired_distance - state.current_distance) <= k_ease_out_snap_epsilon) {
                state.current_distance = in.desired_distance;
            }
        }

        const float smooth_dist = std::max(state.current_distance, 0.25f);
        const float radius_scale = smooth_dist / in.desired_distance;
        const float orbit_len = seg_len * radius_scale;

        // 2. DA:O zoom-coupled minimum pitch floor (close = low adventure angle;
        //    far = naturally elevated tactical angle over rooftops).
        const float raw_pitch = std::asin(std::clamp(displacement.z / seg_len, -1.0f, 1.0f));
        const float dao_floor_pitch = compute_dao_min_pitch_rad(config, smooth_dist);
        const float base_pitch = std::clamp(
            std::max(raw_pitch, dao_floor_pitch), -k_max_pitch_lift_rad, k_max_pitch_lift_rad);

        const float horiz_len = std::hypot(displacement.x, displacement.y);
        const glm::vec2 horiz_dir = (horiz_len > 1.0e-5f)
            ? glm::vec2{displacement.x / horiz_len, displacement.y / horiz_len}
            : glm::vec2{1.0f, 0.0f};

        const auto eye_at_pitch = [&](float pitch_rad) -> glm::vec3 {
            const float cos_p = std::cos(pitch_rad);
            return {
                in.focus.x + orbit_len * cos_p * horiz_dir.x,
                in.focus.y + orbit_len * cos_p * horiz_dir.y,
                in.focus.z + orbit_len * std::sin(pitch_rad),
            };
        };

        // 3. Horizontal eye-altitude roof & ground clearance:
        //    Only lifts pitch if the eye ITSELF would enter a hollow building
        //    or dip into terrain, never false-triggering when already above roofs.
        uint32_t hit_layer = PhysicsLayer::none;
        glm::vec3 hit_normal{0.0f};
        float target_pitch = base_pitch;
        bool collided = false;
        bool blocked_even_at_max_pitch = false;

        if (dao_eye_obstructed(
                world, config, in.focus, eye_at_pitch(base_pitch), in.ignored_body, hit_layer, hit_normal)) {
            collided = true;
            float lo = base_pitch;
            float hi = std::max(base_pitch, k_max_pitch_lift_rad);
            uint32_t probe_layer = PhysicsLayer::none;
            glm::vec3 probe_normal{0.0f};
            if (dao_eye_obstructed(
                    world, config, in.focus, eye_at_pitch(hi), in.ignored_body, probe_layer, probe_normal)) {
                blocked_even_at_max_pitch = true;
                target_pitch = hi;
            } else {
                for (int step = 0; step < k_pitch_lift_search_steps; ++step) {
                    const float mid = 0.5f * (lo + hi);
                    if (dao_eye_obstructed(
                            world, config, in.focus, eye_at_pitch(mid), in.ignored_body, probe_layer, probe_normal)) {
                        lo = mid;
                    } else {
                        hi = mid;
                    }
                }
                target_pitch = std::min(hi + k_pitch_lift_margin_rad, k_max_pitch_lift_rad);
            }
        }

        // 4. Smooth asymmetric pitch motion (fast smooth lift over roofs — no
        //    violent 1-frame snap; delayed smooth glide back down once clear).
        state.collided = collided;
        if (collided) {
            state.clear_elapsed_s = 0.0f;
        }
        if (!state.initialized || in.reset_smoothing || !is_finite(state.current_pitch_rad)) {
            state.current_pitch_rad = target_pitch;
            state.clear_elapsed_s = 0.0f;
            state.initialized = true;
        } else if (target_pitch > state.current_pitch_rad) {
            state.clear_elapsed_s = 0.0f;
            if (config.pitch_up_tau_s <= 1.0e-5f) {
                state.current_pitch_rad = target_pitch;
            } else if (in.dt_seconds > 0.0f) {
                const float alpha = 1.0f - std::exp(-in.dt_seconds / config.pitch_up_tau_s);
                state.current_pitch_rad += (target_pitch - state.current_pitch_rad) * alpha;
                if (target_pitch - state.current_pitch_rad <= 0.002f) {
                    state.current_pitch_rad = target_pitch;
                }
            }
        } else if (target_pitch < state.current_pitch_rad) {
            if (in.dt_seconds > 0.0f) {
                // Only apply corner hysteresis when recovering from a roof/ground lift;
                // manual pitch changes & zoom-in relaxation glide immediately!
                const bool wait_hysteresis = state.clear_elapsed_s < config.ease_out_delay_s
                    && (state.current_pitch_rad > base_pitch + 0.005f);
                if (wait_hysteresis) {
                    state.clear_elapsed_s += in.dt_seconds;
                }
                const float post_delay_dt = wait_hysteresis
                    ? (state.clear_elapsed_s - config.ease_out_delay_s)
                    : in.dt_seconds;
                if (post_delay_dt > 0.0f) {
                    const float ease_dt = std::min(in.dt_seconds, post_delay_dt);
                    if (config.ease_out_tau_s <= 1.0e-5f) {
                        state.current_pitch_rad = target_pitch;
                    } else {
                        const float alpha = 1.0f - std::exp(-ease_dt / config.ease_out_tau_s);
                        state.current_pitch_rad += (target_pitch - state.current_pitch_rad) * alpha;
                        if (state.current_pitch_rad - target_pitch <= 0.002f) {
                            state.current_pitch_rad = target_pitch;
                        }
                    }
                }
            } else if (config.ease_out_delay_s <= 0.0f && config.ease_out_tau_s <= 1.0e-5f) {
                state.current_pitch_rad = target_pitch;
            }
        }

        const float resolved_pitch = std::clamp(
            state.current_pitch_rad, -k_max_pitch_lift_rad, k_max_pitch_lift_rad);
        glm::vec3 resolved_eye = eye_at_pitch(resolved_pitch);
        float resolved_dist = smooth_dist;

        // 5. Anti-clip safety net: if the smoothed eye (or a building taller
        //    than focus.z + distance even at max pitch) would STILL enter a hollow
        //    structural wall, smoothly ease distance inside the wall instead of
        //    snapping for a single frame.
        const uint32_t structural_mask = config.collision_mask & ~config.ground_mask;
        if ((collided || blocked_even_at_max_pitch) && structural_mask != PhysicsLayer::none) {
            const glm::vec3 horiz_origin{in.focus.x, in.focus.y, resolved_eye.z};
            const glm::vec3 horiz_disp{resolved_eye.x - in.focus.x, resolved_eye.y - in.focus.y, 0.0f};
            const float safety_horiz_len = std::hypot(horiz_disp.x, horiz_disp.y);
            if (safety_horiz_len > 1.0e-4f) {
                const PhysicsSphereCastInput safety_cast{
                    .origin = horiz_origin,
                    .displacement = horiz_disp,
                    .radius = config.probe_radius,
                    .layer_mask = structural_mask,
                    .back_face_mode = config.back_face_mode,
                    .ignored_body = in.ignored_body,
                };
                PhysicsSphereCastHit safety_hit{};
                (void)cast_spheres(world, std::span{&safety_cast, 1u}, std::span{&safety_hit, 1u});
                if (safety_hit.status == PhysicsStatus::ok && safety_hit.hit) {
                    const float cos_p = std::max(std::cos(resolved_pitch), 1.0e-3f);
                    const float safe_horiz = std::max(
                        safety_hit.fraction * safety_horiz_len - config.wall_skin_width,
                        0.0f);
                    const float safe_dist = std::clamp(
                        safe_horiz / cos_p,
                        std::min(config.min_collision_distance, smooth_dist),
                        smooth_dist);
                    if (in.reset_smoothing || config.pitch_up_tau_s <= 1.0e-5f || in.dt_seconds <= 0.0f) {
                        state.current_distance = safe_dist;
                    } else {
                        const float alpha = 1.0f - std::exp(-in.dt_seconds / config.pitch_up_tau_s);
                        state.current_distance += (safe_dist - state.current_distance) * alpha;
                    }
                    const float clamped_dist = std::min(state.current_distance, smooth_dist);
                    const float scale = clamped_dist / smooth_dist;
                    resolved_dist = clamped_dist;
                    resolved_eye = in.focus + (resolved_eye - in.focus) * scale;
                }
            }
        }

        results[i] = {
            .resolved_eye = resolved_eye,
            .resolved_distance = resolved_dist,
            .resolved_pitch_rad = resolved_pitch,
            .hit_normal = hit_normal,
            .hit_layer = hit_layer,
            .collided = collided,
            .status = PhysicsStatus::ok,
        };
        ++stats.output_count;
    }

    return stats;
}

PhysicsBatchStats resolve_crpg_free_cameras(
    const PhysicsWorldState& world,
    const PhysicsCameraConfig& config,
    std::span<const PhysicsCameraInput> inputs,
    std::span<PhysicsCameraState> states,
    std::span<PhysicsCameraResult> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};

    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        if (!is_finite(in.focus)
            || !is_finite(in.desired_eye)
            || !is_finite(in.desired_distance)
            || !(in.desired_distance > 0.0f)
            || !is_finite(in.dt_seconds)
            || in.dt_seconds < 0.0f) {
            ++stats.rejected_count;
            continue;
        }

        const glm::vec3 displacement = in.desired_eye - in.focus;
        const float seg_len = std::sqrt(
            displacement.x * displacement.x
            + displacement.y * displacement.y
            + displacement.z * displacement.z);
        if (!(seg_len > 1.0e-5f)) {
            states[i].current_distance = in.desired_distance;
            states[i].current_pitch_rad = 0.0f;
            states[i].ground_lift = 0.0f;
            states[i].wall_offset = {};
            states[i].settling_orbit = false;
            states[i].previous_requested_eye = in.desired_eye;
            states[i].previous_focus = in.focus;
            states[i].clear_elapsed_s = 0.0f;
            states[i].collided = false;
            states[i].initialized = true;
            results[i] = {
                .resolved_eye = in.desired_eye,
                .resolved_distance = in.desired_distance,
                .resolved_pitch_rad = 0.0f,
                .hit_normal = glm::vec3{0.0f},
                .hit_layer = PhysicsLayer::none,
                .collided = false,
                .status = PhysicsStatus::ok,
            };
            ++stats.output_count;
            continue;
        }

        auto& state = states[i];

        // 1. Smooth wheel zoom glide (100% player-owned, never altered by walls).
        if (!state.initialized || in.reset_smoothing || !is_finite(state.current_distance)) {
            state.current_distance = in.desired_distance;
        } else if (config.zoom_tau_s <= 1.0e-5f) {
            state.current_distance = in.desired_distance;
        } else if (in.dt_seconds > 0.0f) {
            const float alpha = 1.0f - std::exp(-in.dt_seconds / config.zoom_tau_s);
            state.current_distance += (in.desired_distance - state.current_distance) * alpha;
            if (std::abs(in.desired_distance - state.current_distance) <= k_ease_out_snap_epsilon) {
                state.current_distance = in.desired_distance;
            }
        }

        const float smooth_dist = std::max(state.current_distance, 0.25f);
        const glm::vec3 requested_eye = in.focus + displacement * (smooth_dist / in.desired_distance);
        glm::vec3 desired_smoothed_eye = requested_eye;
        float required_lift = 0.0f;
        uint32_t hit_layer = PhysicsLayer::none;
        glm::vec3 hit_normal{0.0f};
        bool collided = false;

        const uint32_t wall_mask = config.collision_mask & ~config.ground_mask;
        const bool reset = !state.initialized || in.reset_smoothing;
        const float requested_step = reset ? 0.0f : glm::distance(requested_eye, state.previous_requested_eye);
        if (reset || in.recenter || in.focus != state.previous_focus) {
            state.settling_orbit = false;
        } else if (requested_step > 0.0f) {
            state.settling_orbit = true;
        }
        if (wall_mask) {
            // Start at the actual eye between frames. Only a cut or first frame
            // lacks a path, so seed that probe locally on the focus side.
            const float previous_lift = reset ? 0.0f : state.ground_lift;
            const glm::vec3 requested = requested_eye + glm::vec3{0.0f, 0.0f, in.recenter ? 0.0f : previous_lift};
            glm::vec3 start = state.previous_requested_eye + state.wall_offset;
            start.z += previous_lift;
            if (reset) {
                const glm::vec2 planar{requested - in.focus};
                const float length = glm::length(planar);
                const float reach = 2.0f * config.probe_radius + config.wall_skin_width;
                start = requested - glm::vec3{planar * std::min(1.0f, reach / std::max(length, 1.0e-5f)), 0.0f};
                state.wall_offset = {};
            } else if (in.recenter) {
                // Home releases the old offset but keeps the actual sweep origin.
                // A hard cut here could put the eye through a thin wall.
                state.wall_offset = {};
            } else if ((requested_step > 0.0f || state.settling_orbit) && state.wall_offset != glm::vec3{0.0f}) {
                // An offset left in world space can carry the eye past the
                // actor during a turn. Keep the inward part along the new
                // bearing and shed sideways error at most as fast as the turn.
                const glm::vec2 bearing{requested_eye - in.focus};
                const float span_sq = glm::dot(bearing, bearing);
                if (state.settling_orbit && requested_step > 0.0f && span_sq > 1.0e-10f) {
                    const glm::vec2 offset{state.wall_offset};
                    const glm::vec2 lateral = offset - bearing * (std::min(0.0f, glm::dot(offset, bearing)) / span_sq);
                    // Taper the correction inside half an orbit radius so it
                    // doesn't abruptly stop as the eye crosses the bearing.
                    const float fraction = std::min(1.0f, requested_step / std::max(glm::length(lateral), smooth_dist * 0.5f));
                    state.wall_offset -= glm::vec3{lateral * fraction, 0.0f};
                }
                // Critically damped return from rest at the last contact. Ratios
                // of the decay curve compose across variable-length frames.
                const float tau = config.ease_out_tau_s;
                const float retain = tau > 1.0e-5f
                    ? (1.0f + in.dt_seconds / (tau + state.clear_elapsed_s)) * std::exp(-in.dt_seconds / tau)
                    : 0.0f;
                const float length = glm::length(state.wall_offset);
                const float release = length * retain < 0.001f ? length : length * (1.0f - retain);
                const float step = state.settling_orbit ? release : std::min(release, requested_step);
                state.wall_offset = step < length ? state.wall_offset * (1.0f - step / length) : glm::vec3{0.0f};
            }
            glm::vec3 target = requested + state.wall_offset;
            // At rest, only finish the ease if the entire path is clear.
            // A blocked eye stays put until the player moves again.
            const bool settling = state.settling_orbit && requested_step == 0.0f;
            // Slide along the first face. If the slide meets a second face,
            // stop at that contact so the projection cannot cut through a corner.
            for (int pass = 0; pass < 2; ++pass) {
                const glm::vec3 travel = (settling ? requested : target) - start;
                if (glm::dot(travel, travel) <= 1.0e-10f) { break; }
                const PhysicsSphereCastInput cast{
                    .origin = start,
                    .displacement = travel,
                    .radius = config.probe_radius + config.wall_skin_width,
                    .layer_mask = wall_mask,
                    .back_face_mode = config.back_face_mode,
                    .ignored_body = in.ignored_body,
                };
                PhysicsSphereCastHit wall{};
                (void)cast_spheres(world, std::span{&cast, 1u}, std::span{&wall, 1u});
                if (!wall.hit || glm::dot(travel, wall.normal) >= 0.0f) { break; }
                hit_layer = wall.layer;
                hit_normal = wall.normal;
                collided = true;
                if (settling) {
                    target = start;
                    state.settling_orbit = false;
                    break;
                }
                // Leave a millimetre between the cast sphere and the surface so
                // the next tangential sweep starts outside the contact plane.
                const float separation = glm::dot(wall.center_at_hit - wall.contact_point, wall.normal);
                start = wall.center_at_hit + wall.normal * std::max(0.0f, cast.radius + 0.001f - separation);
                if (pass == 0 && !in.recenter) {
                    target += wall.normal * std::max(0.0f, glm::dot(start - target, wall.normal));
                    // If the viewing ray meets this face between the subject and
                    // the requested eye, slide toward that point on the face.
                    const float depth = glm::dot(start - requested, wall.normal);
                    const float span = -glm::dot(requested_eye - in.focus, wall.normal);
                    if (depth > 0.0f && span >= depth && !reset && in.focus != state.previous_focus) {
                        const glm::vec3 on_axis = requested + (in.focus - requested_eye) * (depth / span);
                        const glm::vec3 along_face = on_axis - target;
                        const float follow_step = glm::distance(in.focus, state.previous_focus);
                        const float length = glm::length(along_face);
                        if (length > 0.0f) { target += along_face * std::min(1.0f, follow_step / length); }
                    }
                } else {
                    target = start;
                }
            }
            if (collided) { state.wall_offset = target - requested; }
            if (collided || reset || state.wall_offset == glm::vec3{0.0f}) {
                state.clear_elapsed_s = 0.0f;
            } else if (requested_step > 0.0f || state.settling_orbit) {
                state.clear_elapsed_s += in.dt_seconds;
            }
            desired_smoothed_eye += state.wall_offset;
        } else {
            state.wall_offset = {};
        }

        if (config.ground_mask != PhysicsLayer::none && config.ground_clearance > 0.0f) {
            // A cut may begin inside terrain. During continuous follow, search
            // from the eye's travelled height so an overhead floor stays overhead.
            const float seed_top = std::max(in.focus.z + 4.0f, desired_smoothed_eye.z + 2.0f);
            const float probe_top_z = reset ? seed_top : std::min(seed_top, desired_smoothed_eye.z + state.ground_lift + requested_step);
            const float probe_bottom_z = desired_smoothed_eye.z - (config.ground_clearance + 1.0f);
            const PhysicsRayInput ground_ray{
                .origin = {desired_smoothed_eye.x, desired_smoothed_eye.y, probe_top_z},
                .displacement = {0.0f, 0.0f, probe_bottom_z - probe_top_z},
                .layer_mask = config.ground_mask,
                .back_face_mode = config.back_face_mode,
                .ignored_body = in.ignored_body,
            };
            PhysicsRayHit ground_hit{};
            (void)cast_rays(world, std::span{&ground_ray, 1u}, std::span{&ground_hit, 1u});
            if (ground_hit.status == PhysicsStatus::ok && ground_hit.hit) {
                const float min_eye_z = ground_hit.position.z + config.ground_clearance;
                if (desired_smoothed_eye.z < min_eye_z) {
                    required_lift = min_eye_z - desired_smoothed_eye.z;
                    hit_layer = ground_hit.layer;
                    hit_normal = ground_hit.normal;
                    collided = true;
                }
            }
        }

        // Keep the eye above the sampled point, including the first contact frame.
        // Ease only the excess vertical clearance on the way off the terrain.
        if (reset || in.recenter || !(state.ground_lift > required_lift)) {
            state.ground_lift = required_lift;
        } else {
            const float excess = state.ground_lift - required_lift;
            const float residual = config.ease_out_tau_s > 1.0e-5f ? excess * std::exp(-in.dt_seconds / config.ease_out_tau_s) : 0.0f;
            const float release = residual < 0.001f ? excess : excess - residual;
            state.ground_lift -= state.settling_orbit ? release : std::min(requested_step, release);
        }
        const glm::vec3 eye = desired_smoothed_eye + glm::vec3{0.0f, 0.0f, state.ground_lift};
        state.previous_requested_eye = requested_eye;
        state.previous_focus = in.focus;
        const glm::vec3 offset = eye - in.focus;
        state.current_pitch_rad = std::atan2(offset.z, std::hypot(offset.x, offset.y));
        state.collided = collided;
        state.initialized = true;
        results[i] = {
            .resolved_eye = eye,
            .resolved_distance = glm::length(offset),
            .resolved_pitch_rad = state.current_pitch_rad,
            .hit_normal = hit_normal,
            .hit_layer = hit_layer,
            .collided = collided,
            .status = PhysicsStatus::ok,
        };
        ++stats.output_count;
    }

    return stats;
}

} // namespace

PhysicsBatchStats resolve_physics_cameras(
    const PhysicsWorldState& world,
    const PhysicsCameraConfig& config,
    std::span<const PhysicsCameraInput> inputs,
    std::span<PhysicsCameraState> states,
    std::span<PhysicsCameraResult> results)
{
    PhysicsBatchStats stats{.input_count = inputs.size()};
    if (!world.valid()
        || !config_valid(config)
        || inputs.size() != states.size()
        || inputs.size() != results.size()) {
        for (auto& r : results) {
            r = {};
        }
        stats.rejected_count = inputs.size();
        return stats;
    }

    if (inputs.empty()) {
        return stats;
    }

    if (config.mode == PhysicsCameraMode::crpg_free) {
        return resolve_crpg_free_cameras(world, config, inputs, states, results);
    }
    if (config.mode == PhysicsCameraMode::dao_crpg) {
        return resolve_dao_crpg_cameras(world, config, inputs, states, results);
    }

    // Stack-backed batch arrays for the common small-batch case (<= 16 cameras),
    // avoiding per-frame heap allocations on desktop and mobile/tablet targets.
    std::array<PhysicsSphereCastInput, k_inline_batch_capacity> inline_casts{};
    std::array<PhysicsSphereCastHit, k_inline_batch_capacity> inline_hits{};
    std::array<size_t, k_inline_batch_capacity> inline_indices{};
    std::array<glm::vec3, k_inline_batch_capacity> inline_dirs{};
    std::array<float, k_inline_batch_capacity> inline_lengths{};

    Vector<PhysicsSphereCastInput> heap_casts;
    Vector<PhysicsSphereCastHit> heap_hits;
    Vector<size_t> heap_indices;
    Vector<glm::vec3> heap_dirs;
    Vector<float> heap_lengths;

    const bool use_heap = inputs.size() > k_inline_batch_capacity;
    if (use_heap) {
        heap_casts.reserve(inputs.size());
        heap_hits.resize(inputs.size());
        heap_indices.reserve(inputs.size());
        heap_dirs.reserve(inputs.size());
        heap_lengths.reserve(inputs.size());
    }

    size_t cast_count = 0u;
    for (size_t i = 0; i < inputs.size(); ++i) {
        results[i] = {};
        const auto& in = inputs[i];
        if (!is_finite(in.focus)
            || !is_finite(in.desired_eye)
            || !is_finite(in.desired_distance)
            || !(in.desired_distance > 0.0f)
            || !is_finite(in.dt_seconds)
            || in.dt_seconds < 0.0f) {
            ++stats.rejected_count;
            continue;
        }

        const glm::vec3 displacement = in.desired_eye - in.focus;
        const float seg_len = std::sqrt(
            displacement.x * displacement.x
            + displacement.y * displacement.y
            + displacement.z * displacement.z);
        if (!(seg_len > 1.0e-5f)) {
            states[i].current_distance = in.desired_distance;
            states[i].clear_elapsed_s = 0.0f;
            states[i].collided = false;
            states[i].initialized = true;
            results[i] = {
                .resolved_eye = in.desired_eye,
                .resolved_distance = in.desired_distance,
                .hit_normal = glm::vec3{0.0f},
                .hit_layer = PhysicsLayer::none,
                .collided = false,
                .status = PhysicsStatus::ok,
            };
            ++stats.output_count;
            continue;
        }

        const glm::vec3 dir = displacement / seg_len;
        const PhysicsSphereCastInput cast_input{
            .origin = in.focus,
            .displacement = displacement,
            .radius = config.probe_radius,
            .layer_mask = config.collision_mask,
            .back_face_mode = config.back_face_mode,
            .ignored_body = in.ignored_body,
        };
        if (use_heap) {
            heap_casts.push_back(cast_input);
            heap_indices.push_back(i);
            heap_dirs.push_back(dir);
            heap_lengths.push_back(seg_len);
        } else {
            inline_casts[cast_count] = cast_input;
            inline_indices[cast_count] = i;
            inline_dirs[cast_count] = dir;
            inline_lengths[cast_count] = seg_len;
        }
        ++cast_count;
    }

    if (cast_count == 0u) {
        return stats;
    }

    const std::span<const PhysicsSphereCastInput> cast_span = use_heap
        ? std::span<const PhysicsSphereCastInput>{heap_casts.data(), cast_count}
        : std::span<const PhysicsSphereCastInput>{inline_casts.data(), cast_count};
    const std::span<PhysicsSphereCastHit> hit_span = use_heap
        ? std::span<PhysicsSphereCastHit>{heap_hits.data(), cast_count}
        : std::span<PhysicsSphereCastHit>{inline_hits.data(), cast_count};

    (void)cast_spheres(world, cast_span, hit_span);

    for (size_t c = 0; c < cast_count; ++c) {
        const size_t i = use_heap ? heap_indices[c] : inline_indices[c];
        const glm::vec3 dir = use_heap ? heap_dirs[c] : inline_dirs[c];
        const float seg_len = use_heap ? heap_lengths[c] : inline_lengths[c];
        const auto& in = inputs[i];
        auto& state = states[i];
        PhysicsSphereCastHit hit = hit_span[c];

        const float effective_min = std::min(config.min_collision_distance, in.desired_distance);
        float target_distance = in.desired_distance;
        bool collided = false;
        uint32_t hit_layer = PhysicsLayer::none;
        glm::vec3 hit_normal{0.0f};

        // Disambiguate initial-overlap hits (fraction == 0):
        // If focus is near a wall behind the camera while casting into open space,
        // a thin ray forward along dir misses that rear wall and we re-cast from
        // just past the probe radius. If the thin ray hits immediately ahead,
        // the camera is pressed flush into a wall and clamps to effective_min.
        if (hit.status == PhysicsStatus::ok && hit.hit && hit.fraction <= k_initial_overlap_epsilon) {
            const float clearance_probe = std::min(seg_len, config.probe_radius + config.wall_skin_width + 0.02f);
            const PhysicsRayInput forward_ray{
                .origin = in.focus,
                .displacement = dir * clearance_probe,
                .layer_mask = config.collision_mask,
                .back_face_mode = config.back_face_mode,
                .ignored_body = in.ignored_body,
            };
            PhysicsRayHit ray_hit{};
            (void)cast_rays(world, std::span{&forward_ray, 1u}, std::span{&ray_hit, 1u});

            if (ray_hit.status == PhysicsStatus::ok && ray_hit.hit) {
                collided = true;
                hit_layer = ray_hit.layer;
                hit_normal = ray_hit.normal;
                const float ray_dist = ray_hit.fraction * clearance_probe;
                target_distance = std::clamp(
                    ray_dist - config.wall_skin_width, effective_min, in.desired_distance);
            } else {
                const float start_offset = std::min(config.probe_radius + 0.02f, seg_len * 0.5f);
                const float remaining_len = seg_len - start_offset;
                if (remaining_len > 1.0e-4f) {
                    const PhysicsSphereCastInput retry_cast{
                        .origin = in.focus + dir * start_offset,
                        .displacement = dir * remaining_len,
                        .radius = config.probe_radius,
                        .layer_mask = config.collision_mask,
                        .back_face_mode = config.back_face_mode,
                        .ignored_body = in.ignored_body,
                    };
                    PhysicsSphereCastHit retry_hit{};
                    (void)cast_spheres(world, std::span{&retry_cast, 1u}, std::span{&retry_hit, 1u});
                    if (retry_hit.status == PhysicsStatus::ok && retry_hit.hit) {
                        collided = true;
                        hit_layer = retry_hit.layer;
                        hit_normal = retry_hit.normal;
                        const float hit_dist = start_offset + retry_hit.fraction * remaining_len;
                        target_distance = std::clamp(
                            hit_dist - config.wall_skin_width, effective_min, in.desired_distance);
                    }
                }
            }
        } else if (hit.status == PhysicsStatus::ok && hit.hit) {
            collided = true;
            hit_layer = hit.layer;
            hit_normal = hit.normal;
            const float hit_dist = hit.fraction * seg_len;
            target_distance = std::clamp(
                hit_dist - config.wall_skin_width, effective_min, in.desired_distance);
        }

        // Asymmetric damping with corner-release hysteresis: instant push-in
        // (never penetrate buildings), brief hold on release, then smooth
        // exponential ease-out when clearing obstructions.
        state.collided = collided;
        if (collided) {
            state.clear_elapsed_s = 0.0f;
        }
        if (!state.initialized || in.reset_smoothing || !is_finite(state.current_distance)) {
            state.current_distance = target_distance;
            state.clear_elapsed_s = 0.0f;
            state.initialized = true;
        } else if (target_distance <= state.current_distance) {
            state.current_distance = target_distance;
            state.clear_elapsed_s = 0.0f;
        } else if (in.dt_seconds > 0.0f) {
            state.clear_elapsed_s += in.dt_seconds;
            const float post_delay_dt = state.clear_elapsed_s - config.ease_out_delay_s;
            if (post_delay_dt > 0.0f) {
                const float ease_dt = std::min(in.dt_seconds, post_delay_dt);
                if (config.ease_out_tau_s <= 1.0e-5f) {
                    state.current_distance = target_distance;
                } else {
                    const float alpha = 1.0f - std::exp(-ease_dt / config.ease_out_tau_s);
                    state.current_distance += (target_distance - state.current_distance) * alpha;
                    if (target_distance - state.current_distance <= k_ease_out_snap_epsilon) {
                        state.current_distance = target_distance;
                    }
                }
            }
        } else if (config.ease_out_delay_s <= 0.0f && config.ease_out_tau_s <= 1.0e-5f) {
            state.current_distance = target_distance;
        }

        state.current_distance = std::clamp(state.current_distance, effective_min, in.desired_distance);
        const float distance_scale = state.current_distance / in.desired_distance;
        const glm::vec3 resolved_eye = in.focus + dir * (seg_len * distance_scale);
        const float resolved_pitch = std::asin(std::clamp(dir.z, -1.0f, 1.0f));
        state.current_pitch_rad = resolved_pitch;
        results[i] = {
            .resolved_eye = resolved_eye,
            .resolved_distance = state.current_distance,
            .resolved_pitch_rad = resolved_pitch,
            .hit_normal = hit_normal,
            .hit_layer = hit_layer,
            .collided = collided,
            .status = PhysicsStatus::ok,
        };
        ++stats.output_count;
    }

    return stats;
}

PhysicsCameraResult resolve_physics_camera(
    const PhysicsWorldState& world,
    const PhysicsCameraConfig& config,
    const PhysicsCameraInput& input,
    PhysicsCameraState& state)
{
    PhysicsCameraResult result{};
    (void)resolve_physics_cameras(
        world,
        config,
        std::span{&input, 1u},
        std::span{&state, 1u},
        std::span{&result, 1u});
    return result;
}

} // namespace nw::physics
