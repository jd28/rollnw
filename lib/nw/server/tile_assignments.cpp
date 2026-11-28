#include "tile_assignments.hpp"

#include "object_assignments.hpp"

#include "../objects/ObjectManager.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "view_data.hpp"

#include <algorithm>
#include <array>
#include <numeric>

namespace nw::server {

bool capture_tile_assignments(smalls::Runtime& runtime, const TileBindings& bindings,
    const ObjectFieldVersions& versions, std::span<const TileFieldTarget> grants,
    std::span<const TileGridIdentity> grids, std::span<const TileFieldTarget> requests,
    TileAssignmentBatch& output, std::string& error, AdmissionFailure* failure)
{
    ERRARE("[server/tile-assignments] capture world={} generation={} grants={} grids={} fields={}",
        bindings.world(), bindings.generation(), grants.size(), grids.size(), requests.size());
    auto reason = AdmissionFailure::unavailable;
    try {
        const bool current = current_tile_bindings(runtime, bindings, error);
        require_with_context(current, error);
        require_with_context(versions.world() == bindings.world() && versions.generation() == bindings.generation()
                && versions.runtime_generation() == runtime.propset_generation(),
            "Tile capture requires the current object-field version table");
        require_with_context(grants.size() <= propset_grants_limit, "Tile capture exceeds grant limit");
        const auto valid = [&](const TileFieldTarget& target) {
            return target.owner.type == ObjectType::area && target.owner.id != object_invalid
                && target.owner.version != ObjectHandle::max_version && target.field && target.field <= bindings.fields().size();
        };
        for (size_t i = 0; i < grants.size(); ++i) {
            require_with_context(valid(grants[i]) && (!i || grants[i - 1] < grants[i]),
                "Tile grants must contain sorted unique valid targets");
        }
        reason = AdmissionFailure::rejected;
        require_with_context(grids.size() <= area_tile_field_owners_limit && requests.size() <= tile_assignment_fields_limit,
            "Tile capture exceeds grid or field limit");
        for (size_t i = 0; i < grids.size(); ++i) {
            const auto& grid = grids[i];
            require_with_context(grid.owner.type == ObjectType::area && grid.width > 0 && grid.height > 0
                    && uint64_t(grid.width) * uint64_t(grid.height) <= view_cells_limit
                    && (!i || grids[i - 1].owner < grid.owner),
                "Tile grids must contain sorted unique owners and bounded positive dimensions");
        }
        reason = AdmissionFailure::rejected;
        std::array<bool, area_tile_field_owners_limit> used{};
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto& target = requests[i];
            ERRARE("[server/tile-assignments] request={} owner={} cell={} field={}", i, target.owner.to_ull(), target.tile, target.field);
            require_with_context(valid(target) && (!i || requests[i - 1] < target), "Tile requests must be sorted unique valid targets");
            require_with_context(std::ranges::binary_search(grants, target), "Tile target is not granted");
            const auto grid = std::ranges::lower_bound(grids, target.owner, {}, &TileGridIdentity::owner);
            require_with_context(grid != grids.end() && grid->owner == target.owner
                    && target.tile < uint64_t(grid->width) * uint64_t(grid->height),
                "Tile target is outside the declared grids");
            used[size_t(grid - grids.begin())] = true;
        }
        for (size_t i = 0; i < grids.size(); ++i) {
            const auto& grid = grids[i];
            ERRARE("[server/tile-assignments] grid={} owner={} dimensions={}x{} tileset='{}'", i,
                grid.owner.to_ull(), grid.width, grid.height, grid.tileset.view());
            reason = AdmissionFailure::rejected;
            require_with_context(used[i], "Unused tile grid descriptor");
            reason = AdmissionFailure::conflict;
            const auto* area = kernel::objects().get<Area>(grid.owner);
            require_with_context(area && area->handle() == grid.owner && area->width == grid.width
                    && area->height == grid.height && area->tileset_resref == grid.tileset
                    && area->tiles.size() == uint64_t(grid.width) * uint64_t(grid.height),
                "Tile grid identity changed before capture");
        }
        reason = AdmissionFailure::unavailable;
        std::vector<AreaTileFieldTarget> resolved(requests.size()), sorted(requests.size());
        const bool resolved_ok = resolve_tile_fields(runtime, bindings, requests, resolved, error);
        require_with_context(resolved_ok, error);
        std::vector<uint32_t> order(requests.size());
        std::iota(order.begin(), order.end(), 0u);
        std::ranges::sort(order, [&](uint32_t a, uint32_t b) { return resolved[a] < resolved[b]; });
        for (size_t i = 0; i < order.size(); ++i) {
            sorted[i] = resolved[order[i]];
        }
        std::vector<AreaTileFieldAssignment> captured(requests.size());
        const bool captured_ok = capture_area_tile_fields(sorted, captured, error);
        require_with_context(captured_ok, error);
        TileAssignmentBatch staged{bindings.world(), bindings.generation(), {grids.begin(), grids.end()}, {}};
        staged.fields.resize(requests.size());
        for (size_t i = 0; i < order.size(); ++i) {
            const auto target = sorted[i];
            const auto counter = std::ranges::lower_bound(versions.tile_rows(), target, {}, &TileSlotVersion::target);
            const uint64_t version = counter != versions.tile_rows().end() && counter->target == target ? counter->version : 1;
            staged.fields[order[i]] = {requests[order[i]], version, captured[i].expected, captured[i].desired};
        }
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = AdmissionFailure::none; }
        return true;
    } catch (const std::bad_alloc& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = AdmissionFailure::unavailable; }
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

void PreparedTileAssignments::prepare(smalls::Runtime& runtime, const TileBindings& bindings,
    ObjectFieldVersions& versions, std::span<const TileFieldTarget> grants,
    const TileAssignmentBatch& input, std::string& error, AdmissionFailure& failure, std::span<const ObjectHandle> removed_objects)
{
    failure = AdmissionFailure::conflict;
    require_with_context(input.world == bindings.world() && input.generation == bindings.generation(),
        "Tile assignment epoch changed");
    failure = AdmissionFailure::rejected;
    require_with_context(input.fields.size() <= tile_assignment_fields_limit, "Tile assignments exceed 2048 fields");
    std::vector<TileFieldTarget> targets;
    targets.reserve(input.fields.size());
    for (const auto& row : input.fields) {
        targets.push_back(row.target);
    }
    TileAssignmentBatch captured;
    const bool captured_ok = capture_tile_assignments(runtime, bindings, versions, grants, input.grids, targets, captured, error, &failure);
    require_with_context(captured_ok, error);
    std::vector<AreaTileFieldTarget> resolved(targets.size());
    failure = AdmissionFailure::unavailable;
    const bool resolved_ok = resolve_tile_fields(runtime, bindings, targets, resolved, error);
    require_with_context(resolved_ok, error);
    std::vector<AreaTileFieldAssignment> assignments;
    assignments.reserve(targets.size());
    effects_.world = input.world;
    effects_.generation = input.generation;
    for (size_t i = 0; i < input.fields.size(); ++i) {
        const auto& row = input.fields[i];
        ERRARE("[server/tile-assignments] prepare owner={} cell={} field={} version={}",
            row.target.owner.to_ull(), row.target.tile, row.target.field, row.version);
        failure = AdmissionFailure::rejected;
        const auto domain = bindings.fields()[row.target.field - 1].domain;
        require_with_context(row.version && row.version <= INT64_MAX, "Invalid tile field version");
        require_with_context(row.expected >= domain.minimum && row.expected <= domain.maximum
                && row.desired >= domain.minimum && row.desired <= domain.maximum,
            "Tile assignment is outside the profile field domain");
        failure = AdmissionFailure::conflict;
        require_with_context(row.version == captured.fields[i].version && row.expected == captured.fields[i].expected,
            "Tile assignment source or version changed");
        guards_.push_back({resolved[i], row.version});
        assignments.push_back({resolved[i], row.expected, row.desired});
        if (row.expected == row.desired) { continue; }
        failure = AdmissionFailure::capacity;
        require_with_context(row.version < INT64_MAX, "Tile field version exhausted");
        const auto found = std::ranges::lower_bound(versions.tile_rows(), resolved[i], {}, &TileSlotVersion::target);
        if (found != versions.tile_rows().end() && found->target == resolved[i]) {
            updates_.push_back({size_t(found - versions.tile_rows().begin()), row.version + 1});
        } else {
            inserted_.push_back({resolved[i], row.version + 1});
        }
        effects_.fields.push_back({row.target, row.version, row.version + 1, row.expected, row.desired});
    }
    for (const auto& grid : input.grids) {
        if (std::ranges::any_of(effects_.fields, [&](const auto& row) { return row.target.owner == grid.owner; })) {
            effects_.grids.push_back(grid);
        }
    }
    std::ranges::sort(assignments, {}, &AreaTileFieldAssignment::target);
    std::ranges::sort(inserted_, {}, &TileSlotVersion::target);
    failure = AdmissionFailure::unavailable;
    FieldEditFailure native_failure = FieldEditFailure::unavailable;
    const bool prepared = prepare_area_tile_fields(assignments, kernel::services().generation(), native_, error, &native_failure);
    failure = classify_field_edit_failure(native_failure);
    require_with_context(prepared, error);
    auto policy = smalls::ProfileValidationStatus::unavailable;
    const bool valid = runtime.profile_validate_tile_rows(native_.rows(), error, &policy, removed_objects);
    switch (policy) {
    case smalls::ProfileValidationStatus::accepted:
        failure = AdmissionFailure::none;
        break;
    case smalls::ProfileValidationStatus::rejected:
        failure = AdmissionFailure::rejected;
        break;
    case smalls::ProfileValidationStatus::conflict:
        failure = AdmissionFailure::conflict;
        break;
    case smalls::ProfileValidationStatus::unavailable:
        failure = AdmissionFailure::unavailable;
        break;
    }
    require_with_context(valid, error);
    failure = AdmissionFailure::capacity;
    require_with_context(versions.size() <= object_field_versions_limit
            && inserted_.size() <= object_field_versions_limit - versions.size(),
        "Object field version table exceeds 100000 selectors");
    failure = AdmissionFailure::unavailable;
    versions.tile_rows_.reserve(versions.tile_rows_.size() + inserted_.size());
    previous_size_ = versions.tile_rows_.size();
    previous_total_ = versions.size();
    runtime_generation_ = runtime.propset_generation();
    runtime_ = &runtime;
    versions_ = &versions;
}

bool PreparedTileAssignments::publish(smalls::Runtime& runtime, ObjectFieldVersions& versions) noexcept
{
    if (!ready() || runtime_ != &runtime || versions_ != &versions
        || runtime_generation_ != runtime.propset_generation() || runtime_generation_ != versions.runtime_generation()
        || effects_.world != versions.world() || effects_.generation != versions.generation()
        || previous_size_ != versions.tile_rows_.size() || previous_total_ != versions.size()
        || previous_size_ + inserted_.size() > versions.tile_rows_.capacity()) { return false; }
    for (const auto& guard : guards_) {
        const auto found = std::ranges::lower_bound(versions.tile_rows(), guard.target, {}, &TileSlotVersion::target);
        const auto current = found != versions.tile_rows().end() && found->target == guard.target ? found->version : 1;
        if (current != guard.version) { return false; }
    }
    if (!publish_area_tile_fields(std::move(native_))) { return false; }
    for (const auto& update : updates_) {
        versions.tile_rows_[update.index].version = update.version;
    }
    versions.tile_rows_.resize(previous_size_ + inserted_.size());
    size_t old = previous_size_, added = inserted_.size(), destination = versions.tile_rows_.size();
    while (added) {
        if (old && inserted_[added - 1].target < versions.tile_rows_[old - 1].target) {
            versions.tile_rows_[--destination] = versions.tile_rows_[--old];
        } else {
            versions.tile_rows_[--destination] = inserted_[--added];
        }
    }
    return true;
}

bool prepare_tile_assignments(smalls::Runtime& runtime, const TileBindings& bindings,
    ObjectFieldVersions& versions, std::span<const TileFieldTarget> grants,
    const TileAssignmentBatch& input, PreparedTileAssignments& output, std::string& error, AdmissionFailure* failure, std::span<const ObjectHandle> removed_objects)
{
    ERRARE("[server/tile-assignments] prepare fields={} grids={}", input.fields.size(), input.grids.size());
    auto reason = AdmissionFailure::unavailable;
    try {
        PreparedTileAssignments staged;
        staged.prepare(runtime, bindings, versions, grants, input, error, reason, removed_objects);
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = AdmissionFailure::none; }
        return true;
    } catch (const std::bad_alloc& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = AdmissionFailure::unavailable; }
        return false;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = reason; }
        return false;
    }
}

bool publish_tile_assignments(smalls::Runtime& runtime, ObjectFieldVersions& versions,
    PreparedTileAssignments&& prepared, TileAssignmentEffects& output) noexcept
{
    if (!prepared.publish(runtime, versions)) { return false; }
    output = std::move(prepared.effects_);
    return true;
}

namespace {
bool pack_tile_assignments(const TileBindings& bindings, const TileAssignmentEffects& input,
    bool reverse, TileAssignmentBatch& output, std::string& error)
{
    ERRARE("[server/tile-assignments] pack effects={} reverse={}", input.fields.size(), reverse);
    try {
        require_with_context(bindings.world() && bindings.generation() && input.world == bindings.world()
                && input.generation == bindings.generation(),
            "Tile effect binding epoch changed");
        require_with_context(input.fields.size() <= tile_assignment_fields_limit && input.grids.size() <= area_tile_field_owners_limit,
            "Tile effects exceed field or grid limits");
        std::array<bool, area_tile_field_owners_limit> used{};
        for (size_t i = 0; i < input.grids.size(); ++i) {
            const auto& grid = input.grids[i];
            require_with_context(grid.owner.type == ObjectType::area && grid.owner.id != object_invalid
                    && grid.owner.version != ObjectHandle::max_version && grid.width > 0 && grid.height > 0
                    && uint64_t(grid.width) * uint64_t(grid.height) <= view_cells_limit
                    && (!i || input.grids[i - 1].owner < grid.owner),
                "Invalid tile effect grid");
        }
        TileAssignmentBatch staged{input.world, input.generation, input.grids, {}};
        staged.fields.reserve(input.fields.size());
        for (size_t i = 0; i < input.fields.size(); ++i) {
            const auto& row = input.fields[i];
            require_with_context(row.target.field && row.target.field <= bindings.fields().size()
                    && (!i || input.fields[i - 1].target < row.target),
                "Invalid or repeated tile effect field");
            const auto grid = std::ranges::lower_bound(input.grids, row.target.owner, {}, &TileGridIdentity::owner);
            require_with_context(grid != input.grids.end() && grid->owner == row.target.owner
                    && row.target.tile < uint64_t(grid->width) * uint64_t(grid->height),
                "Tile effect is outside its grid");
            used[size_t(grid - input.grids.begin())] = true;
            const auto domain = bindings.fields()[row.target.field - 1].domain;
            require_with_context(row.expected >= domain.minimum && row.expected <= domain.maximum
                    && row.desired >= domain.minimum && row.desired <= domain.maximum && row.expected != row.desired,
                "Tile effect requires changed in-domain values");
            require_with_context(row.before_version && row.before_version < INT64_MAX && row.after_version == row.before_version + 1,
                "Tile effect requires consecutive versions");
            staged.fields.push_back({row.target, reverse ? row.after_version : row.before_version,
                reverse ? row.desired : row.expected, reverse ? row.expected : row.desired});
        }
        for (size_t i = 0; i < input.grids.size(); ++i) {
            require_with_context(used[i], "Unused tile effect grid");
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
}
bool forward_tile_assignments(const TileBindings& bindings, const TileAssignmentEffects& input,
    TileAssignmentBatch& output, std::string& error)
{
    return pack_tile_assignments(bindings, input, false, output, error);
}
bool reverse_tile_assignments(const TileBindings& bindings, const TileAssignmentEffects& input,
    TileAssignmentBatch& output, std::string& error)
{
    return pack_tile_assignments(bindings, input, true, output, error);
}
} // namespace nw::server
