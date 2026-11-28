#pragma once

#include "ObjectComponentSystem.hpp"

#include <span>
#include <string>
#include <vector>

namespace nw {
constexpr size_t object_ability_owners_limit = 16;
constexpr size_t object_ability_rows_limit = 1024; // Combined before/after rows.

struct ObjectAbilityAssignment {
    ObjectHandle owner{};
    Vector<ObjectAbilityLoadoutEntry> expected, desired;
};

// Metadata-only validation; no live owner lookup or mutation. Rejects invalid
// domains, noncanonical ordering, duplicate slots and oversized row batches.
bool validate_object_ability_rows(std::span<const ObjectAbilityLoadoutEntry> rows, std::string& error);

} // namespace nw
