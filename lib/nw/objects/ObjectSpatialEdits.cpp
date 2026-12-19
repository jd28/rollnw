#include "ObjectSpatialEdits.hpp"

#include "../kernel/Kernel.hpp"
#include "../util/error_context.hpp"
#include "ObjectManager.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace nw {
namespace {
glm::vec3* field(ObjectSpatialState* spatial, ObjectSpatialField slot) noexcept
{
    if (!spatial) { return nullptr; }
    switch (slot) {
    case ObjectSpatialField::position:
        return &spatial->position;
    case ObjectSpatialField::orientation:
        return &spatial->orientation;
    case ObjectSpatialField::scale:
        return &spatial->scale;
    }
    return nullptr;
}

bool valid(glm::vec3 value, ObjectSpatialField slot) noexcept
{
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(value[i]) || (slot == ObjectSpatialField::scale && value[i] <= 0.0f)) { return false; }
    }
    return true;
}

bool same(glm::vec3 lhs, glm::vec3 rhs) noexcept
{
    for (int i = 0; i < 3; ++i) {
        if (std::bit_cast<uint32_t>(lhs[i]) != std::bit_cast<uint32_t>(rhs[i])) { return false; }
    }
    return true;
}

void check_targets(std::span<const ObjectSpatialTarget> targets)
{
    require_with_context(targets.size() <= object_spatial_slots_limit, "Spatial fields exceed 48 slots");
    std::array<ObjectHandle, object_spatial_owners_limit> owners{};
    size_t count = 0;
    for (size_t i = 0; i < targets.size(); ++i) {
        const auto target = targets[i];
        ERRARE("[objects/spatial] row={} owner={} field={}", i, target.owner.to_ull(), int(target.field));
        require_with_context(kernel::objects().valid(target.owner), "Invalid spatial owner");
        require_with_context(field(kernel::objects().components().find_spatial(target.owner), target.field),
            "Missing spatial component or invalid field");
        require_with_context(std::ranges::find(targets.first(i), target) == targets.first(i).end(), "Duplicate spatial slot");
        const auto used = std::span{owners}.first(count);
        if (std::ranges::find(used, target.owner) == used.end()) {
            require_with_context(count < owners.size(), "Spatial fields exceed 16 owners");
            owners[count++] = target.owner;
        }
    }
}
} // namespace

PreparedObjectSpatialFields::PreparedObjectSpatialFields(PreparedObjectSpatialFields&& other) noexcept
{
    *this = std::move(other);
}

PreparedObjectSpatialFields& PreparedObjectSpatialFields::operator=(PreparedObjectSpatialFields&& other) noexcept
{
    if (this != &other) {
        rows_ = other.rows_;
        areas_ = other.areas_;
        count_ = std::exchange(other.count_, 0);
        generation_ = std::exchange(other.generation_, 0);
    }
    return *this;
}

bool capture_object_spatial_fields(std::span<const ObjectSpatialTarget> input,
    std::span<ObjectSpatialAssignment> output, std::string& error)
{
    ERRARE("[objects/spatial] capture count={}", input.size());
    try {
        require_with_context(input.size() == output.size(), "Spatial capture requires matching output span");
        check_targets(input);
        std::array<ObjectSpatialAssignment, object_spatial_slots_limit> staged{};
        for (size_t i = 0; i < input.size(); ++i) {
            const auto target = input[i];
            ERRARE("[objects/spatial] capture row={} owner={} field={}", i, target.owner.to_ull(), int(target.field));
            const auto* current = field(kernel::objects().components().find_spatial(target.owner), target.field);
            require_with_context(current != nullptr, "Missing spatial field");
            const auto value = *current;
            require_with_context(valid(value, target.field), "Invalid stored spatial value");
            staged[i] = {target, value, value};
        }
        std::copy_n(staged.begin(), input.size(), output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_object_spatial_fields(std::span<const ObjectSpatialAssignment> input,
    uint64_t service_generation, PreparedObjectSpatialFields& output,
    std::string& error, FieldEditFailure* failure)
{
    ERRARE("[objects/spatial] prepare count={} generation={}", input.size(), service_generation);
    auto reason = FieldEditFailure::unavailable;
    try {
        require_with_context(service_generation && service_generation == kernel::services().generation(), "Stale spatial service generation");
        require_with_context(input.size() <= object_spatial_slots_limit, "Spatial fields exceed 48 slots");
        std::array<ObjectSpatialTarget, object_spatial_slots_limit> targets{};
        for (size_t i = 0; i < input.size(); ++i) {
            targets[i] = input[i].target;
        }
        reason = FieldEditFailure::target_changed;
        check_targets(std::span{targets}.first(input.size()));
        PreparedObjectSpatialFields staged;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[objects/spatial] prepare row={} owner={} field={}", i, row.target.owner.to_ull(), int(row.target.field));
            reason = FieldEditFailure::unavailable;
            ERRARE("[objects/spatial] expected=({},{},{}) desired=({},{},{})", row.expected.x, row.expected.y, row.expected.z,
                row.desired.x, row.desired.y, row.desired.z);
            require_with_context(valid(row.expected, row.target.field) && valid(row.desired, row.target.field), "Invalid spatial assignment value");
            auto* spatial = kernel::objects().components().find_spatial(row.target.owner);
            const auto* current = field(spatial, row.target.field);
            ERRARE("[objects/spatial] current=({},{},{}) expected=({},{},{})", current->x, current->y, current->z,
                row.expected.x, row.expected.y, row.expected.z);
            reason = FieldEditFailure::value_changed;
            require_with_context(same(*current, row.expected), "Spatial value changed before preparation");
            staged.rows_[i] = row;
            staged.areas_[i] = spatial->area;
        }
        staged.count_ = input.size();
        staged.generation_ = service_generation;
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = FieldEditFailure::none; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = reason; }
        return false;
    }
}

bool PreparedObjectSpatialFields::can_publish() const noexcept
{
    if (!ready() || generation_ != kernel::services().generation()) { return false; }
    auto& objects = kernel::objects();
    for (size_t i = 0; i < count_; ++i) {
        const auto& row = rows_[i];
        if (!objects.valid(row.target.owner)) { return false; }
        auto* spatial = objects.components().find_spatial(row.target.owner);
        const auto* current = field(spatial, row.target.field);
        if (!current || spatial->area != areas_[i] || !same(*current, row.expected)) { return false; }
    }
    return true;
}

void PreparedObjectSpatialFields::publish_unchecked() noexcept
{
    auto& components = kernel::objects().components();
    for (size_t i = 0; i < count_; ++i) {
        const auto& row = rows_[i];
        if (auto* dest = field(components.find_spatial(row.target.owner), row.target.field)) {
            if (row.target.field == ObjectSpatialField::scale) {
                // Preparation validated the value and the existing component.
                components.set_scale(row.target.owner, row.desired);
                continue;
            }
            *dest = row.desired;
            if (row.target.field == ObjectSpatialField::position && areas_[i] != object_invalid) {
                components.spatial_index().notify_membership_changed(areas_[i]);
            }
        }
    }
    generation_ = 0;
    count_ = 0;
}

bool publish_object_spatial_fields(PreparedObjectSpatialFields&& prepared) noexcept
{
    if (!prepared.can_publish()) { return false; }
    prepared.publish_unchecked();
    return true;
}

} // namespace nw
