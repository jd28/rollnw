#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace nw::render {

inline glm::vec3 projectile_perpendicular(const glm::vec3& direction)
{
    glm::vec3 axis = glm::cross(direction, glm::vec3{0.0f, 0.0f, 1.0f});
    if (glm::dot(axis, axis) <= 1.0e-6f) {
        axis = glm::cross(direction, glm::vec3{1.0f, 0.0f, 0.0f});
    }
    const float length_sq = glm::dot(axis, axis);
    if (length_sq <= 1.0e-6f) {
        return glm::vec3{0.0f, 1.0f, 0.0f};
    }
    return axis / std::sqrt(length_sq);
}

inline float projectile_fract(float value)
{
    return value - std::floor(value);
}

inline float projectile_hash(float value)
{
    return projectile_fract(std::sin(value) * 43758.5453f);
}

inline glm::vec3 projectile_bezier(
    const glm::vec3& start, const glm::vec3& control, const glm::vec3& end, float t)
{
    const float inv_t = 1.0f - t;
    return inv_t * inv_t * start + 2.0f * inv_t * t * control + t * t * end;
}

// Compute once at launch. Keeping the control point fixed lets the endpoint
// follow the target without re-rolling the trajectory as the target moves.
inline glm::vec3 projectile_burst_control(glm::vec3 start, glm::vec3 end, float seed)
{
    const auto delta = end - start;
    const float distance = glm::length(delta);
    if (distance <= 1.0e-5f) { return start; }
    const auto direction = delta / distance;
    const glm::vec3 side = projectile_perpendicular(direction);
    const glm::vec3 bitangent = glm::normalize(glm::cross(direction, side));
    const float angle = glm::two_pi<float>() * projectile_hash(seed);
    const float cone_mix = 0.32f + 0.48f * projectile_hash(seed + 3.17f);
    const glm::vec3 radial = side * std::cos(angle) + bitangent * std::sin(angle);
    const glm::vec3 burst_direction = glm::normalize(direction * (1.0f - cone_mix) + radial * cone_mix);
    const float burst_distance = std::clamp(distance * (0.18f + 0.12f * projectile_hash(seed + 7.31f)),
        0.35f, 2.2f);
    const glm::vec3 control = start + burst_direction * burst_distance;
    return control;
}

} // namespace nw::render
