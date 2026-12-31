#pragma once

#include "../objects/ObjectHandle.hpp"

#include <absl/functional/function_ref.h>
#include <glm/vec3.hpp>

#include <span>
#include <vector>

namespace nw::gameplay {

// Borrowed authored surface, independent of agent radius and pathfinding.
// Triangle i uses indices[3*i..3*i+2] and material[i] indexes walkable.
struct GroundMesh {
    std::span<const glm::vec3> vertices;
    std::span<const uint32_t> indices;
    std::span<const uint32_t> material;
    std::span<const uint8_t> walkable;

    // Door variants and placeables share the walkability table. Each obstacle
    // triangle indexes one state in the current world's dense active array.
    std::span<const glm::vec3> obstacle_vertices{};
    std::span<const uint32_t> obstacle_indices{};
    std::span<const uint32_t> obstacle_material{};
    std::span<const uint32_t> obstacle_owner{};
    std::span<const uint8_t> active{};
};

// Bound only on the simulation thread. The lookup and its navigation inputs
// must outlive the scope, including delayed callbacks executed within the tick.
class ScopedGroundQuery {
public:
    using Lookup = absl::FunctionRef<GroundMesh(ObjectHandle)>;
    explicit ScopedGroundQuery(const Lookup& lookup);
    ScopedGroundQuery(Lookup&&) = delete;
    ~ScopedGroundQuery();
    ScopedGroundQuery(const ScopedGroundQuery&) = delete;
    ScopedGroundQuery& operator=(const ScopedGroundQuery&) = delete;
    static GroundMesh mesh(ObjectHandle area);

private:
    const Lookup* previous_;
};

struct GroundPatch {
    struct Face {
        glm::vec3 a, b, c;
        bool floor;
        bool footprint = false;
    };
    struct Interval {
        float start, end, z0, z1;
    };
    std::vector<Face> faces;
    std::vector<Interval> spans;
    glm::vec3 center{};
    float radius = 0;
};

// One cursor/impact per patch. Gather local triangles once for the batch of
// rays. A missing floor or invalid data clears the patch and rejects the cast.
bool prepare_ground_patch(GroundMesh mesh, glm::vec3 center, float radius, GroundPatch& patch);
// Prepare a point selection and reject it if the caster cannot reach it
// along continuous floor. The marker reuses this patch for its radial rays.
bool prepare_ground_aim(GroundMesh mesh, glm::vec3 center, glm::vec3 caster, float radius, GroundPatch& patch);

struct GroundRay {
    glm::vec3 end{};
    bool reached = false;
};
// Clips each XY segment to continuous walkable floor and authored walls.
// Returns floor heights for the overlay. Creature tests also check XYZ range.
void trace_ground_rays(GroundPatch& patch, std::span<GroundRay> rays);

} // namespace nw::gameplay
