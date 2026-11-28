#include "workspace_insertions.hpp"

#include "../kernel/Config.hpp"
#include "../kernel/Kernel.hpp"
#include "../objects/Area.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "browser_protocol.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace nw::server {
PreparedWorkspaceInsertions::~PreparedWorkspaceInsertions() { clear(); }
PreparedWorkspaceInsertions::PreparedWorkspaceInsertions(PreparedWorkspaceInsertions&& other) noexcept
{ *this = std::move(other); }
PreparedWorkspaceInsertions& PreparedWorkspaceInsertions::operator=(PreparedWorkspaceInsertions&& other) noexcept
{
    if (this != &other) {
        clear();
        objects_ = std::exchange(other.objects_, nullptr);
        service_generation_ = std::exchange(other.service_generation_, 0);
        operations_ = std::move(other.operations_);
        roots_ = std::move(other.roots_);
        selection_ = std::move(other.selection_);
    }
    return *this;
}
void PreparedWorkspaceInsertions::clear() noexcept
{
    // Service teardown already destroys the old native world. Never dereference
    // its manager if a disconnected peer is cleaned up after replacement.
    if (objects_ && service_generation_ == kernel::services().generation()
        && kernel::services().get<ObjectManager>() == objects_) {
        for (const auto root : roots_) {
            objects_->destroy(root);
        }
    }
    release_roots();
}
void PreparedWorkspaceInsertions::release_roots() noexcept
{
    objects_ = nullptr;
    service_generation_ = 0;
    roots_.clear();
    selection_.clear();
}

size_t PreparedWorkspaceInsertions::storage_bytes() const noexcept
{
    size_t bytes = sizeof(*this) + operations_.profile.capacity() + 1
        + operations_.owners.capacity() * sizeof(WorkspaceObjectTarget)
        + operations_.memberships.capacity() * sizeof(WorkspaceMembershipOperation)
        + (roots_.capacity() + selection_.capacity()) * sizeof(ObjectHandle);
    for (const auto& owner : operations_.owners) {
        bytes += owner.path.capacity() + 1;
    }
    for (const auto& row : operations_.memberships) {
        bytes += row.archive.capacity() + 1;
    }
    return bytes;
}

bool PreparedWorkspaceInsertions::capture_poses(std::span<nlohmann::json> archives, std::string& error)
{
    try {
        require_with_context(objects_ && archives.size() == roots_.size()
                && operations_.memberships.size() == roots_.size(),
            "Insertion archive and root shapes differ");
        auto& components = objects_->components();
        size_t bytes = 0;
        for (size_t i = 0; i < archives.size(); ++i) {
            ERRARE("[server/insertions] archive={} copy={}", i, roots_[i].to_ull());
            auto& archive = archives[i];
            auto& fields = archive.at("components");
            auto& location = fields.at("location");
            const auto* spatial = components.find_spatial(roots_[i]);
            require_with_context(spatial && spatial->area == object_invalid && location.is_object(), "Prepared insertion is not detached");
            location["position"] = {spatial->position.x, spatial->position.y, spatial->position.z};
            location["orientation"] = {spatial->orientation.x, spatial->orientation.y, spatial->orientation.z};
            if (fields.contains("scale") || spatial->scale != glm::vec3{1.0f}) {
                fields["scale"] = {spatial->scale.x, spatial->scale.y, spatial->scale.z};
            }
            if (fields.contains("spawn_points")) {
                auto& rows = fields.at("spawn_points").get_ref<nlohmann::json::array_t&>();
                const auto* geometry = components.find_geometry(roots_[i]);
                const size_t count = geometry ? geometry->spawn_points.size() : 0;
                require_with_context(rows.size() == count, "Insertion policy changed spawn topology");
                for (size_t point = 0; point < count; ++point) {
                    const auto& value = geometry->spawn_points[point];
                    auto& destination = rows[point];
                    require_with_context(destination.is_object(), "Invalid insertion spawn archive");
                    destination["position"] = {value.position.x, value.position.y, value.position.z};
                    destination["orientation"] = value.orientation;
                }
            } else {
                const auto* geometry = components.find_geometry(roots_[i]);
                require_with_context(!geometry || geometry->spawn_points.empty(), "Insertion policy added unarchived spawn points");
            }
            auto& row = operations_.memberships[i];
            row.archive = detail::encode_workspace_json(archive, workspace_operation_limit - bytes);
            bytes += row.archive.size();
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_placement_drops(ObjectManager& objects, uint64_t world, ObjectHandle area_handle,
    std::string_view path, std::span<const ObjectSpatialState> poses, PreparedWorkspaceInsertions&& preview,
    PreparedWorkspaceInsertions& output, std::string& error, AdmissionFailure* failure,
    std::span<const std::span<const glm::vec3>> points)
{
    ERRARE("[server/placement] prepare drop world={} area={} count={}", world, area_handle.to_ull(), poses.size());
    PreparedWorkspaceInsertions staged{std::move(preview)};
    error.clear();
    if (failure) { *failure = AdmissionFailure::unavailable; }
    try {
        require_with_context(&objects == &kernel::objects() && world && staged.objects_ == &objects
                && staged.service_generation_ == kernel::services().generation()
                && !poses.empty() && poses.size() <= browser_request_limit && poses.size() == staged.selection_.size()
                && staged.operations_.owners.size() == 1 && staged.operations_.owners[0].path == path,
            "Placement drop has a stale token, wrong path or invalid batch");
        const auto* area = objects.get<Area>(area_handle);
        require_with_context(area && staged.roots_.size() == poses.size(), "Placement drop Area or roots are stale");
        require_with_context(points.empty() || points.size() == poses.size(), "Placement point spans differ from pose count");
        for (size_t i = 0; i < poses.size(); ++i) {
            require_with_context(poses[i].owner == staged.selection_[i] && poses[i].area == area_handle.id,
                "Placement pose does not match preview order or destination");
            if (!points.empty() && !points[i].empty()) {
                require_with_context(points[i].size() >= 3 && points[i].size() <= 1024, "Placement polygon requires 3..1024 points");
                for (const auto point : points[i]) {
                    require_with_context(std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z), "Placement polygon requires finite points");
                }
            }
        }
        std::vector<nlohmann::json> archives;
        if (!decode_workspace_membership_archives(staged.operations_, archives, error)) { return false; }
        for (size_t i = 0; i < points.size(); ++i) {
            if (!points[i].empty()) {
                require_with_context(objects.components().set_geometry(poses[i].owner, points[i]), "Cannot prepare detached placement geometry");
            }
        }
        auto status = smalls::ProfileValidationStatus::unavailable;
        if (!kernel::runtime().profile_prepare_area_placements(area_handle, poses, error, &status)) {
            if (failure) {
                *failure = status == smalls::ProfileValidationStatus::rejected ? AdmissionFailure::rejected
                    : status == smalls::ProfileValidationStatus::conflict      ? AdmissionFailure::conflict
                                                                               : AdmissionFailure::unavailable;
            }
            return false;
        }
        std::array next{area->creatures.size(), area->doors.size(), area->encounters.size(),
            area->items.size(), area->placeables.size(), area->sounds.size(), area->stores.size(), area->triggers.size(), area->waypoints.size()};
        static_assert(next.size() == area_membership_types.size());
        for (auto& row : staged.operations_.memberships) {
            const auto collection = area_membership_index(row.type);
            require_with_context(collection < next.size() && next[collection] < UINT32_MAX, "Placement collection is invalid or full");
            row.index = static_cast<uint32_t>(next[collection]++);
        }
        for (size_t i = 0; i < points.size(); ++i) {
            if (points[i].empty()) { continue; }
            const auto root = std::ranges::find(staged.roots_, poses[i].owner);
            require_with_context(root != staged.roots_.end(), "Placement geometry root is missing");
            const auto* geometry = objects.components().find_geometry(poses[i].owner);
            require_with_context(geometry && geometry->points.size() >= 3 && geometry->points.size() <= 1024,
                "Placement policy returned missing or oversized geometry");
            auto& encoded = archives[static_cast<size_t>(root - staged.roots_.begin())]["components"]["geometry"];
            encoded = nlohmann::json::array();
            for (const auto point : geometry->points) {
                encoded.push_back({point.x, point.y, point.z});
            }
        }
        if (!staged.capture_poses(archives, error) || !validate_workspace_operations({&staged.operations_, 1}, error)) { return false; }
        output = std::move(staged);
        if (failure) { *failure = AdmissionFailure::none; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_placement_previews(ObjectManager& objects, uint64_t world, ObjectHandle area_handle,
    std::string_view path, std::span<const WorkspaceInstanceSource> input,
    PreparedWorkspaceInsertions& output, ViewObjectRows& visuals, std::string& error)
{
    ERRARE("[server/placement] prepare previews world={} area={} count={}", world, area_handle.to_ull(), input.size());
    error.clear();
    try {
        require_with_context(&objects == &kernel::objects() && world && !input.empty() && input.size() <= browser_request_limit,
            "Invalid placement preview context or batch");
        require_with_context(area_handle.type == ObjectType::area && objects.valid(area_handle),
            "Placement preview destination is not a live Area");
        const auto* area = objects.get<Area>(area_handle);
        require_with_context(area, "Placement preview Area is stale");
        const auto& profile = kernel::config().profile();
        require_with_context(profile.has_value(), "Placement preview profile is unavailable");
        PreparedWorkspaceInsertions staged;
        staged.operations_.profile = *profile;
        staged.operations_.owners = {{std::string{path}, {}, ObjectType::area}};
        std::array next{area->creatures.size(), area->doors.size(), area->encounters.size(),
            area->items.size(), area->placeables.size(), area->sounds.size(), area->stores.size(),
            area->triggers.size(), area->waypoints.size()};
        static_assert(next.size() == area_membership_types.size());
        std::vector<uint32_t> order(input.size());
        std::iota(order.begin(), order.end(), 0u);
        std::ranges::stable_sort(order, {}, [&](uint32_t i) { return area_membership_index(input[i].type); });
        size_t bytes = 0;
        for (const auto i : order) {
            ERRARE("[server/placement] preview source={} type={}", i, int(input[i].type));
            const auto collection = area_membership_index(input[i].type);
            require_with_context(input[i].value && collection < next.size() && next[collection] < UINT32_MAX,
                "Placement preview collection is invalid or full");
            const auto uuid = uuids::uuid::from_string(input[i].value->at("object").at("uuid").get_ref<const std::string&>());
            require_with_context(uuid && !uuid->is_nil(), "Placement preview root UUID is invalid");
            auto encoded = detail::encode_workspace_json(*input[i].value, workspace_operation_limit - bytes);
            bytes += encoded.size();
            staged.operations_.memberships.push_back({0, *uuid, input[i].type,
                static_cast<WorkspaceCollection>(static_cast<uint8_t>(WorkspaceCollection::creatures) + collection),
                static_cast<uint32_t>(next[collection]++), false, std::move(encoded)});
        }
        // The common reconstruction preflight validates every ownership graph
        // and UUID collision before allocating any native object.
        staged.roots_.resize(input.size());
        if (!reconstruct_workspace_memberships(objects, world, staged.operations_, staged.roots_, error)) { return false; }
        staged.objects_ = &objects;
        staged.service_generation_ = kernel::services().generation();
        staged.selection_.resize(input.size());
        for (size_t i = 0; i < staged.roots_.size(); ++i) {
            staged.selection_[order[i]] = staged.roots_[i];
            require_with_context(objects.components().set_area(staged.roots_[i], object_invalid),
                "Cannot detach placement preview spatial owner");
        }
        ViewObjectRows projected;
        if (!capture_workspace_object_visuals(objects, world, staged.selection_, true, projected, error)) { return false; }
        output = std::move(staged);
        visuals = std::move(projected);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::server
