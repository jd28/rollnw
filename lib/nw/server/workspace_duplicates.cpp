#include "workspace_duplicates.hpp"

#include "../kernel/Config.hpp"
#include "../kernel/Kernel.hpp"
#include "../objects/Area.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"

#include <algorithm>
#include <numeric>
#include <tuple>
#include <utility>

namespace nw::server {
bool prepare_workspace_area_duplicates(ObjectManager& objects, uint64_t world,
    const WorkspaceCheckpointSources& sources, std::span<const WorkspaceAreaMemberArchive> expected,
    PreparedWorkspaceInsertions& output, std::string& error, AdmissionFailure* failure)
{
    ERRARE("[server/duplicates] world={} sources={}", world, expected.size());
    error.clear();
    if (failure) { *failure = AdmissionFailure::unavailable; }
    try {
        require_with_context(&objects == &kernel::objects() && world && !expected.empty() && expected.size() <= 128,
            "Invalid duplicate preparation context or batch");
        const auto area_handle = expected.front().area;
        const auto* area = objects.get<Area>(area_handle);
        require_with_context(area, "Duplicate Area is stale");
        std::vector<ObjectHandle> selected;
        size_t bytes = 0;
        for (const auto& row : expected) {
            require_with_context(row.area == area_handle && row.target.path == expected.front().target.path,
                "Duplicate batch requires one Area document");
            require_with_context(!row.bytes.empty() && row.bytes.size() <= workspace_operation_limit - bytes,
                "Duplicate source archives exceed limit");
            bytes += row.bytes.size();
            selected.push_back(row.object);
        }
        auto unique = selected;
        std::sort(unique.begin(), unique.end());
        require_with_context(std::adjacent_find(unique.begin(), unique.end()) == unique.end(), "Repeated duplicate source");
        std::vector<WorkspaceAreaMemberArchive> captured;
        const bool current = capture_workspace_area_members(objects, world, sources, selected, captured, error);
        require_with_context(current, error);
        if (!std::ranges::equal(expected, captured)) {
            if (failure) { *failure = AdmissionFailure::conflict; }
            error = error_with_context("Duplicate source membership or authored values changed");
            return false;
        }
        const auto& profile = kernel::config().profile();
        require_with_context(profile.has_value(), "Duplicate profile is unavailable");
        PreparedWorkspaceInsertions staged;
        staged.operations_.profile = *profile;
        staged.operations_.owners = {{expected.front().target.path, {}, ObjectType::area}};
        // Existing typed collection order, indexed by area_membership_index.
        std::array next{area->creatures.size(), area->doors.size(), area->encounters.size(),
            area->items.size(), area->placeables.size(), area->sounds.size(), area->stores.size(),
            area->triggers.size(), area->waypoints.size()};
        static_assert(next.size() == area_membership_types.size());
        std::vector<uint32_t> order(expected.size());
        std::iota(order.begin(), order.end(), 0u);
        std::ranges::stable_sort(order, {}, [&](uint32_t i) { return expected[i].collection; });
        // The existing bounded decoder validates native JSON structure and UUIDs
        // before copy generation. These rows already describe real insertions.
        for (const auto i : order) {
            const auto& source = expected[i];
            const auto collection = area_membership_index(source.object.type);
            require_with_context(collection < next.size() && next[collection] < UINT32_MAX, "Duplicate collection is invalid or full");
            staged.operations_.memberships.push_back({0, source.target.uuid, source.object.type,
                source.collection, static_cast<uint32_t>(next[collection]++), false, source.bytes});
        }
        std::vector<nlohmann::json> originals;
        const bool decoded = decode_workspace_membership_archives(staged.operations_, originals, error);
        require_with_context(decoded, error);
        std::vector<WorkspaceInstanceSource> inputs;
        for (size_t i = 0; i < originals.size(); ++i) {
            inputs.push_back({&originals[i], staged.operations_.memberships[i].type});
        }
        std::vector<nlohmann::json> archives(originals.size());
        const bool copied = copy_workspace_instance_archives(inputs, archives, error);
        require_with_context(copied, error);
        bytes = 0;
        for (size_t i = 0; i < archives.size(); ++i) {
            auto& row = staged.operations_.memberships[i];
            row.uuid = *uuids::uuid::from_string(archives[i].at("object").at("uuid").get_ref<const std::string&>());
            row.archive = detail::encode_workspace_json(archives[i], workspace_operation_limit - bytes);
            bytes += row.archive.size();
        }
        staged.roots_.resize(archives.size());
        const bool loaded = reconstruct_workspace_memberships(objects, world, staged.operations_, staged.roots_, error);
        require_with_context(loaded, error);
        staged.objects_ = &objects;
        staged.service_generation_ = kernel::services().generation();
        staged.selection_.resize(staged.roots_.size());
        auto& components = objects.components();
        for (size_t i = 0; i < staged.roots_.size(); ++i) {
            staged.selection_[order[i]] = staged.roots_[i];
            require_with_context(components.set_area(staged.roots_[i], object_invalid), "Cannot detach duplicate spatial owner");
        }
        auto status = smalls::ProfileValidationStatus::unavailable;
        if (!kernel::runtime().profile_prepare_area_duplicates(area_handle, selected, staged.selection_, error, &status)) {
            if (failure) {
                *failure = status == smalls::ProfileValidationStatus::rejected ? AdmissionFailure::rejected
                    : status == smalls::ProfileValidationStatus::conflict      ? AdmissionFailure::conflict
                                                                               : AdmissionFailure::unavailable;
            }
            return false;
        }
        if (!staged.capture_poses(archives, error)) { return false; }
        const bool valid = validate_workspace_operations({&staged.operations_, 1}, error);
        require_with_context(valid, error);
        output = std::move(staged);
        if (failure) { *failure = AdmissionFailure::none; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::server
