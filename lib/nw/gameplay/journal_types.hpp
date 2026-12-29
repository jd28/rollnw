#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace nw::gameplay {

enum class JournalScope : uint8_t {
    actor = 0,
    party = 1,
    world = 2,
};

enum class JournalOutcome : uint8_t {
    active = 0,
    completed = 1,
    failed = 2,
    abandoned = 3,
};

inline constexpr size_t journal_objective_limit = 128;

// An empty name is reserved for a legacy actor stage. Party identifiers are
// assigned by the host. World rows belong to the current simulation.
struct JournalObjective {
    std::string name;
    JournalScope scope = JournalScope::actor;
    JournalOutcome outcome = JournalOutcome::active;
    uint64_t party = 0;
    uint32_t progress = 0;
    uint32_t target = 0;
    bool optional = false;

    bool operator==(const JournalObjective&) const = default;

    bool valid() const noexcept
    {
        if (name.empty()) { return *this == JournalObjective{}; }
        return name.size() <= journal_objective_limit && scope <= JournalScope::world
            && outcome <= JournalOutcome::abandoned && (scope == JournalScope::party) == (party != 0)
            && target > 0 && target <= INT32_MAX && progress <= target
            && (outcome == JournalOutcome::completed) == (progress == target);
    }
};

} // namespace nw::gameplay
