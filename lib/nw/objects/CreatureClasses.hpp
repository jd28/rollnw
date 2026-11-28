#pragma once

#include "ObjectHandle.hpp"

#include <span>
#include <string>
#include <vector>

namespace nw {

constexpr size_t creature_classes_batch_limit = 16;
constexpr size_t creature_classes_rows_limit = 128;
constexpr size_t creature_class_rules_limit = creature_classes_batch_limit * creature_classes_rows_limit;
constexpr size_t creature_class_text_limit = 16 * 1024;
constexpr size_t creature_class_bytes_limit = 1024 * 1024;

// In-process schema 1. Numeric character state; rule IDs have profile-defined
// meaning. Limits bound the projection, not the game's class/level rules.
struct CreatureClassLevel {
    int32_t slot = -1, class_id = -1, level = 0;
    bool operator==(const CreatureClassLevel&) const = default;
};
struct CreatureClassState {
    ObjectHandle owner{};
    std::vector<CreatureClassLevel> rows;
    bool operator==(const CreatureClassState&) const = default;
};

// Locally resolved selected-profile presentation; never part of class state.
struct CreatureClassRule {
    std::string label;
    int32_t minimum_level = 0, maximum_level = 0;
    bool operator==(const CreatureClassRule&) const = default;
};

// Owned data outlives native objects/VM services. Syntax validation only; caller
// correlates world/source sequence and profile/resource generation. Class states
// have unique full Creature handles and strictly increasing nonnegative slots;
// IDs >=0 and levels >0. Empty rows are valid. No rule/native lookups or mutation.
bool validate_creature_classes(std::span<const CreatureClassState> input, std::string& error);
bool validate_creature_class_rules(std::span<const CreatureClassRule> input, std::string& error);

} // namespace nw
