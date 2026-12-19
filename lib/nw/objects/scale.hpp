#pragma once

#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>

namespace nw {

inline bool is_valid_scale(glm::vec3 scale) noexcept
{
    return std::isfinite(scale.x) && std::isfinite(scale.y) && std::isfinite(scale.z)
        && scale.x > 0 && scale.y > 0 && scale.z > 0;
}

inline float horizontal_scale(glm::vec3 scale) noexcept
{
    return std::max(scale.x, scale.y);
}

} // namespace nw
