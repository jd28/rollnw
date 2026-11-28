#pragma once

#include "../util/field_edit_failure.hpp"
#include "ObjectHandle.hpp"

#include <glm/vec3.hpp>

#include <array>
#include <span>
#include <string>

namespace nw {

enum class ObjectSpatialField : uint8_t { position,
    orientation,
    scale };
struct ObjectSpatialTarget {
    ObjectHandle owner{};
    ObjectSpatialField field = ObjectSpatialField::position;
    bool operator==(const ObjectSpatialTarget&) const = default;
    auto operator<=>(const ObjectSpatialTarget&) const = default;
};
struct ObjectSpatialAssignment {
    ObjectSpatialTarget target;
    glm::vec3 expected{0.0f}, desired{0.0f};
};

constexpr size_t object_spatial_slots_limit = 48;
constexpr size_t object_spatial_owners_limit = 16;

// Native values only: no permission, placement policy, history or persistence.
// <=48 distinct slots / <=16 existing owners, matching output span. Captured
// expected/desired are equal. Invalid targets/values preserve the entire output.
bool capture_object_spatial_fields(std::span<const ObjectSpatialTarget> input,
    std::span<ObjectSpatialAssignment> output, std::string& error);

// Fixed owned values, no pointers into component storage. Preparation/publication
// share one exclusive owner-thread interval; no interleaved writers or service
// changes. Publication checks all expectations and area IDs before any write.
// A successful publish consumes the token, including an empty batch. Moving
// invalidates the source. No component creation or allocation during publication.
class PreparedObjectSpatialFields {
public:
    PreparedObjectSpatialFields() = default;
    PreparedObjectSpatialFields(const PreparedObjectSpatialFields&) = delete;
    PreparedObjectSpatialFields& operator=(const PreparedObjectSpatialFields&) = delete;
    PreparedObjectSpatialFields(PreparedObjectSpatialFields&& other) noexcept;
    PreparedObjectSpatialFields& operator=(PreparedObjectSpatialFields&& other) noexcept;
    bool ready() const noexcept { return generation_ != 0; }

private:
    friend class PreparedObjectFields;
    bool can_publish() const noexcept;
    void publish_unchecked() noexcept;
    friend bool prepare_object_spatial_fields(std::span<const ObjectSpatialAssignment>, uint64_t,
        PreparedObjectSpatialFields&, std::string&, FieldEditFailure*);
    friend bool publish_object_spatial_fields(PreparedObjectSpatialFields&&) noexcept;
    std::array<ObjectSpatialAssignment, object_spatial_slots_limit> rows_{};
    std::array<ObjectID, object_spatial_slots_limit> areas_{};
    size_t count_ = 0;
    uint64_t generation_ = 0;
};

// Finite vectors only; scale components must be strictly positive. Expectations
// compare exact float bits (including signed zero). Same-output preparation is
// atomic; errors preserve an earlier prepared token and all live fields.
bool prepare_object_spatial_fields(std::span<const ObjectSpatialAssignment> input,
    uint64_t service_generation, PreparedObjectSpatialFields& output,
    std::string& error, FieldEditFailure* failure = nullptr);
bool publish_object_spatial_fields(PreparedObjectSpatialFields&& prepared) noexcept;

} // namespace nw
