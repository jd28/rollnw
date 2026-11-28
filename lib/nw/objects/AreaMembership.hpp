#pragma once

#include "../util/field_edit_failure.hpp"
#include "ObjectHandle.hpp"
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace nw {
struct Area;
struct ObjectManager;
inline constexpr std::array area_membership_types{ObjectType::creature, ObjectType::door,
    ObjectType::encounter, ObjectType::item, ObjectType::placeable, ObjectType::sound,
    ObjectType::store, ObjectType::trigger, ObjectType::waypoint};
constexpr size_t area_membership_index(ObjectType type) noexcept
{
    for (size_t i = 0; i < area_membership_types.size(); ++i) {
        if (area_membership_types[i] == type) { return i; }
    }
    return area_membership_types.size();
}
struct AreaMembershipRow {
    ObjectHandle object{};
    size_t index = 0;
};

// One Area is the collection owner; rows are a batch sorted by (type,index).
// Borrows last only across exclusive prepare/publish: no membership, object
// lifetime, service or event-loop changes may intervene. Retention and access
// policy belong to the caller. Discarding the token never destroys objects.
class PreparedAreaMemberships {
public:
    PreparedAreaMemberships() = default;
    PreparedAreaMemberships(const PreparedAreaMemberships&) = delete;
    PreparedAreaMemberships& operator=(const PreparedAreaMemberships&) = delete;
    PreparedAreaMemberships(PreparedAreaMemberships&&) noexcept;
    PreparedAreaMemberships& operator=(PreparedAreaMemberships&&) noexcept;
    bool ready() const noexcept { return area_ != nullptr; }

private:
    friend bool prepare_area_memberships(ObjectManager&, Area&, std::span<const AreaMembershipRow>, std::span<const AreaMembershipRow>, PreparedAreaMemberships&, std::string&, FieldEditFailure*);
    friend void publish_area_memberships(PreparedAreaMemberships&&) noexcept;
    Area* area_ = nullptr;
    ObjectManager* objects_ = nullptr;
    std::vector<AreaMembershipRow> removals_, insertions_;
    uint16_t changed_collections_ = 0;
};

// attach=true inserts absent members at their final indices; false removes
// exact existing members. Empty, stale, duplicate and invalid rows reject.
// Failure preserves prior output and membership values (capacity may grow).
// Failure classification follows native field preparation; allocation failures
// are unavailable, never value conflicts. All allocation occurs here. These are storage operations, not admission.
bool prepare_area_memberships(ObjectManager&, Area&, std::span<const AreaMembershipRow>,
    bool attach, PreparedAreaMemberships&, std::string& error, FieldEditFailure* failure = nullptr);
// Combined transaction: original removal indices, final insertion indices.
// Each batch is sorted by (type,index); handles are disjoint across both.
// At least one is nonempty. Same borrow/failure contract as the direction wrapper.
bool prepare_area_memberships(ObjectManager&, Area&, std::span<const AreaMembershipRow> removals,
    std::span<const AreaMembershipRow> insertions, PreparedAreaMemberships&, std::string& error,
    FieldEditFailure* failure = nullptr);
// Consumes a ready token. No allocation; must obey the exclusive borrow contract.
void publish_area_memberships(PreparedAreaMemberships&&) noexcept;
} // namespace nw
