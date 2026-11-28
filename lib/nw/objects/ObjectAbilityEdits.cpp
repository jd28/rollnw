#include "ObjectAbilityEdits.hpp"

#include "../util/error_context.hpp"

#include <tuple>

namespace nw {
namespace {
auto key(const ObjectAbilityLoadoutEntry& row) noexcept
{
    return std::tie(row.source, row.tier, row.slot, row.ability, row.modifier, row.flags);
}
void validate(std::span<const ObjectAbilityLoadoutEntry> rows)
{
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        ERRARE("[objects/abilities] row {} source {} tier {} slot {} ability {}", i, row.source, row.tier, row.slot, row.ability);
        require_with_context(row.source >= 0 && row.tier >= 0 && row.slot >= -1 && row.ability >= -1 && row.modifier >= 0,
            "Invalid ability loadout row");
        if (!i) { continue; }
        const auto& prior = rows[i - 1];
        require_with_context(key(prior) < key(row), "Ability rows are not in canonical order");
        require_with_context(prior.source != row.source || prior.tier != row.tier || prior.slot != row.slot
                || (row.slot == -1 && prior.ability != row.ability),
            "Duplicate ability loadout slot");
    }
}
} // namespace

bool validate_object_ability_rows(std::span<const ObjectAbilityLoadoutEntry> rows, std::string& error)
{
    try {
        require_with_context(rows.size() <= object_ability_rows_limit, "Ability rows exceed 1024 entries");
        validate(rows);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw
