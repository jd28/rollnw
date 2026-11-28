#include "ObjectGeometryEdits.hpp"

#include "../kernel/Kernel.hpp"
#include "../util/error_context.hpp"
#include "ObjectManager.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace nw {
namespace {
bool same(std::span<const ObjectSpawnPoint> lhs, std::span<const ObjectSpawnPoint> rhs) noexcept
{
    if (lhs.size() != rhs.size()) { return false; }
    for (size_t i = 0; i < lhs.size(); ++i) {
        for (int axis = 0; axis < 3; ++axis) {
            if (std::bit_cast<uint32_t>(lhs[i].position[axis]) != std::bit_cast<uint32_t>(rhs[i].position[axis])) { return false; }
        }
        if (std::bit_cast<uint32_t>(lhs[i].orientation) != std::bit_cast<uint32_t>(rhs[i].orientation)) { return false; }
    }
    return true;
}
void validate(std::span<const ObjectSpawnPoint> points)
{
    require_with_context(points.size() <= object_spawn_points_limit, "Spawn points exceed 1024 rows");
    for (size_t i = 0; i < points.size(); ++i) {
        const auto& point = points[i];
        ERRARE("[objects/geometry] point={} position=({},{},{}) orientation={}", i,
            point.position.x, point.position.y, point.position.z, point.orientation);
        require_with_context(std::isfinite(point.position.x) && std::isfinite(point.position.y)
                && std::isfinite(point.position.z) && std::isfinite(point.orientation),
            "Nonfinite spawn point");
    }
}
void targets(std::span<const ObjectHandle> owners)
{
    require_with_context(owners.size() <= object_spawn_owners_limit, "Spawn assignments exceed 16 owners");
    for (size_t i = 0; i < owners.size(); ++i) {
        ERRARE("[objects/geometry] row={} owner={}", i, owners[i].to_ull());
        require_with_context(kernel::objects().valid(owners[i])
                && kernel::objects().components().find_geometry(owners[i])
                && kernel::objects().components().find_spatial(owners[i]),
            "Missing live geometry or spatial owner");
        require_with_context(std::ranges::find(owners.first(i), owners[i]) == owners.first(i).end(), "Duplicate spawn owner");
    }
}
} // namespace

PreparedObjectSpawnPoints::PreparedObjectSpawnPoints(PreparedObjectSpawnPoints&& other) noexcept { *this = std::move(other); }
PreparedObjectSpawnPoints& PreparedObjectSpawnPoints::operator=(PreparedObjectSpawnPoints&& other) noexcept
{
    if (this != &other) {
        rows_ = std::move(other.rows_);
        areas_ = std::move(other.areas_);
        generation_ = std::exchange(other.generation_, 0);
    }
    return *this;
}

bool capture_object_spawn_points(std::span<const ObjectHandle> owners, std::span<ObjectSpawnAssignment> output, std::string& error)
{
    ERRARE("[objects/geometry] capture owners={}", owners.size());
    try {
        require_with_context(owners.size() == output.size(), "Spawn capture requires matching output span");
        targets(owners);
        std::vector<ObjectSpawnAssignment> staged;
        staged.reserve(owners.size());
        for (const auto owner : owners) {
            ERRARE("[objects/geometry] capture owner={}", owner.to_ull());
            const auto& points = kernel::objects().components().find_geometry(owner)->spawn_points;
            validate(points);
            staged.push_back({owner, points, points});
        }
        std::move(staged.begin(), staged.end(), output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_object_spawn_points(std::span<const ObjectSpawnAssignment> input, uint64_t service_generation,
    PreparedObjectSpawnPoints& output, std::string& error, FieldEditFailure* failure)
{
    ERRARE("[objects/geometry] prepare count={} generation={}", input.size(), service_generation);
    auto reason = FieldEditFailure::unavailable;
    try {
        require_with_context(service_generation && service_generation == kernel::services().generation(), "Stale geometry service generation");
        require_with_context(input.size() <= object_spawn_owners_limit, "Spawn assignments exceed 16 owners");
        std::array<ObjectHandle, object_spawn_owners_limit> owners{};
        for (size_t i = 0; i < input.size(); ++i) {
            owners[i] = input[i].owner;
        }
        reason = FieldEditFailure::target_changed;
        targets(std::span{owners}.first(input.size()));
        PreparedObjectSpawnPoints staged;
        staged.rows_.reserve(input.size());
        staged.areas_.reserve(input.size());
        for (const auto& row : input) {
            ERRARE("[objects/geometry] prepare owner={}", row.owner.to_ull());
            reason = FieldEditFailure::unavailable;
            validate(row.expected);
            validate(row.desired);
            reason = FieldEditFailure::value_changed;
            require_with_context(same(kernel::objects().components().find_geometry(row.owner)->spawn_points, row.expected), "Spawn points changed before preparation");
            staged.rows_.push_back(row);
            staged.areas_.push_back(kernel::objects().components().find_spatial(row.owner)->area);
        }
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

bool PreparedObjectSpawnPoints::can_publish() const noexcept
{
    if (!ready() || generation_ != kernel::services().generation()) { return false; }
    auto& objects = kernel::objects();
    for (size_t i = 0; i < rows_.size(); ++i) {
        const auto& row = rows_[i];
        if (!objects.valid(row.owner)) { return false; }
        const auto* geometry = objects.components().find_geometry(row.owner);
        const auto* spatial = objects.components().find_spatial(row.owner);
        if (!geometry || !spatial || spatial->area != areas_[i] || !same(geometry->spawn_points, row.expected)) { return false; }
    }
    return true;
}
void PreparedObjectSpawnPoints::publish_unchecked() noexcept
{
    for (auto& row : rows_) {
        kernel::objects().components().find_geometry(row.owner)->spawn_points.swap(row.desired);
    }
    generation_ = 0;
}
bool publish_object_spawn_points(PreparedObjectSpawnPoints&& prepared) noexcept
{
    if (!prepared.can_publish()) { return false; }
    prepared.publish_unchecked();
    return true;
}
} // namespace nw
