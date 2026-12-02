#include "AreaMembership.hpp"
#include "../util/error_context.hpp"
#include "Area.hpp"
#include "Creature.hpp"
#include "Door.hpp"
#include "Encounter.hpp"
#include "Item.hpp"
#include "ObjectManager.hpp"
#include "Placeable.hpp"
#include "Sound.hpp"
#include "Store.hpp"
#include "Trigger.hpp"
#include "Waypoint.hpp"
#include <algorithm>
#include <cassert>
#include <tuple>
#include <type_traits>
#include <utility>

namespace nw {
namespace {
template <typename F>
bool visit_members(Area& area, ObjectType type, F&& function)
{
    switch (type) {
    case ObjectType::creature:
        return function(area.creatures);
    case ObjectType::door:
        return function(area.doors);
    case ObjectType::encounter:
        return function(area.encounters);
    case ObjectType::item:
        return function(area.items);
    case ObjectType::placeable:
        return function(area.placeables);
    case ObjectType::sound:
        return function(area.sounds);
    case ObjectType::store:
        return function(area.stores);
    case ObjectType::trigger:
        return function(area.triggers);
    case ObjectType::waypoint:
        return function(area.waypoints);
    default:
        return false;
    }
}
}
PreparedAreaMemberships::PreparedAreaMemberships(PreparedAreaMemberships&& other) noexcept
{ *this = std::move(other); }
PreparedAreaMemberships& PreparedAreaMemberships::operator=(PreparedAreaMemberships&& other) noexcept
{
    if (this != &other) {
        area_ = std::exchange(other.area_, nullptr);
        objects_ = std::exchange(other.objects_, nullptr);
        removals_ = std::move(other.removals_);
        insertions_ = std::move(other.insertions_);
        changed_collections_ = std::exchange(other.changed_collections_, 0);
    }
    return *this;
}

bool prepare_area_memberships(ObjectManager& objects, Area& area,
    std::span<const AreaMembershipRow> rows, bool attach,
    PreparedAreaMemberships& output, std::string& error, FieldEditFailure* failure)
{
    return prepare_area_memberships(objects, area, attach ? std::span<const AreaMembershipRow>{} : rows,
        attach ? rows : std::span<const AreaMembershipRow>{}, output, error, failure);
}

bool prepare_area_memberships(ObjectManager& objects, Area& area,
    std::span<const AreaMembershipRow> removals, std::span<const AreaMembershipRow> insertions,
    PreparedAreaMemberships& output, std::string& error, FieldEditFailure* failure)
{
    ERRARE("[objects/membership] area={} removals={} insertions={}", area.handle().to_ull(), removals.size(), insertions.size());
    error.clear();
    auto reason = FieldEditFailure::target_changed;
    try {
        require_with_context((!removals.empty() || !insertions.empty()) && objects.get<Area>(area.handle()) == &area,
            "Membership batch requires a live Area and nonempty rows");
        PreparedAreaMemberships staged;
        std::vector<ObjectHandle> handles;
        reason = FieldEditFailure::capacity;
        require_with_context(removals.size() <= handles.max_size()
                && insertions.size() <= handles.max_size() - removals.size(),
            "Membership batch exceeds handle capacity");
        handles.reserve(removals.size() + insertions.size());
        const auto validate_rows = [&](std::span<const AreaMembershipRow> rows) {
            for (size_t i = 0; i < rows.size(); ++i) {
                const auto& row = rows[i];
                ERRARE("[objects/membership] child={} index={}", row.object.to_ull(), row.index);
                reason = FieldEditFailure::target_changed;
                require_with_context(objects.valid(row.object), "Membership child is invalid or stale");
                const auto collection = area_membership_index(row.object.type);
                require_with_context(collection < area_membership_types.size(), "Unsupported membership type");
                reason = FieldEditFailure::capacity;
                require_with_context(area.membership_revisions[collection] < UINT64_MAX,
                    "Area membership revision exhausted");
                staged.changed_collections_ |= static_cast<uint16_t>(1u << collection);
                reason = FieldEditFailure::target_changed;
                if (i) {
                    const auto& prior = rows[i - 1];
                    require_with_context(std::tuple{prior.object.type, prior.index} < std::tuple{row.object.type, row.index},
                        "Membership rows must be sorted and unique");
                }
                handles.push_back(row.object);
            }
        };
        validate_rows(removals);
        validate_rows(insertions);
        std::sort(handles.begin(), handles.end());
        require_with_context(std::adjacent_find(handles.begin(), handles.end()) == handles.end(), "Duplicate membership child");
        for (const auto& row : removals) {
            reason = FieldEditFailure::value_changed;
            const bool valid = visit_members(area, row.object.type, [&](const auto& members) {
                return row.index < members.size() && members[row.index] && members[row.index]->handle() == row.object;
            });
            require_with_context(valid, "Membership removal index or expected attachment is invalid");
        }
        for (size_t first = 0; first < insertions.size();) {
            size_t last = first + 1;
            const auto type = insertions[first].object.type;
            while (last < insertions.size() && insertions[last].object.type == type) {
                ++last;
            }
            const auto removed_first = std::lower_bound(removals.begin(), removals.end(), type,
                [](const AreaMembershipRow& row, ObjectType value) { return row.object.type < value; });
            const auto removed_last = std::upper_bound(removed_first, removals.end(), type,
                [](ObjectType value, const AreaMembershipRow& row) { return value < row.object.type; });
            const auto removed_count = static_cast<size_t>(removed_last - removed_first);
            reason = FieldEditFailure::value_changed;
            const bool valid = visit_members(area, type, [&](auto& members) {
                const auto retained = members.size() - removed_count; // Validated distinct original indices above.
                const auto added = last - first;
                reason = FieldEditFailure::capacity;
                require_with_context(added <= members.max_size() - retained, "Membership exceeds collection capacity");
                reason = FieldEditFailure::value_changed;
                for (size_t i = first; i < last; ++i) {
                    const auto& row = insertions[i];
                    require_with_context(row.index <= retained + (i - first)
                            && std::ranges::none_of(members, [&](const auto* member) { return member && member->handle() == row.object; }),
                        "Membership insertion index or expected attachment is invalid");
                }
                reason = FieldEditFailure::capacity;
                members.reserve(retained + added);
                return true;
            });
            require_with_context(valid, "Unsupported membership insertion type");
            first = last;
        }
        reason = FieldEditFailure::unavailable;
        staged.removals_.assign(removals.begin(), removals.end());
        staged.insertions_.assign(insertions.begin(), insertions.end());
        staged.area_ = &area;
        staged.objects_ = &objects;
        output = std::move(staged);
        if (failure) { *failure = FieldEditFailure::none; }
        return true;
    } catch (const std::bad_alloc& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = FieldEditFailure::unavailable; }
        return false;
    } catch (const std::length_error& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = FieldEditFailure::capacity; }
        return false;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = reason; }
        return false;
    }
}

void publish_area_memberships(PreparedAreaMemberships&& prepared) noexcept
{
    assert(prepared.ready());
    auto* area = std::exchange(prepared.area_, nullptr);
    auto* objects = std::exchange(prepared.objects_, nullptr);
    for (size_t i = prepared.removals_.size(); i > 0; --i) {
        const auto& row = prepared.removals_[i - 1];
        const bool published = visit_members(*area, row.object.type, [&](auto& members) {
            assert(row.index < members.size() && members[row.index]->handle() == row.object);
            members.erase(members.begin() + row.index);
            return true;
        });
        (void)published;
        assert(published);
        // Components are optional; update existing spatial state without an
        // allocation in this already-prepared publication.
        if (auto* spatial = objects->components().find_spatial(row.object)) { spatial->area = object_invalid; }
    }
    for (const auto& row : prepared.insertions_) {
        const bool published = visit_members(*area, row.object.type, [&](auto& members) {
            using T = std::remove_pointer_t<typename std::remove_reference_t<decltype(members)>::value_type>;
            auto* object = objects->get<T>(row.object);
            assert(object && members.size() < members.capacity() && row.index <= members.size());
            members.insert(members.begin() + row.index, object);
            return true;
        });
        (void)published;
        assert(published);
        if (auto* spatial = objects->components().find_spatial(row.object)) { spatial->area = area->handle().id; }
    }
    for (size_t i = 0; i < area_membership_types.size(); ++i) {
        if (prepared.changed_collections_ & (1u << i)) { ++area->membership_revisions[i]; }
    }
    if (prepared.changed_collections_ != 0) {
        objects->components().spatial_index().notify_membership_changed(area->handle().id);
    }
    prepared.changed_collections_ = 0;
}
} // namespace nw
