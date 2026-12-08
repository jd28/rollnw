#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace nw {

/// Deterministic 256-bit PRNG (xoshiro256** seeded via SplitMix64).
/// Flat, trivially copyable, zero heap allocation, and identical across
/// platforms and standard-library implementations for replay determinism.
struct DiceRng {
    std::array<uint64_t, 4> state{
        0x9e3779b97f4a7c15ULL,
        0xbf58476d1ce4e5b9ULL,
        0x94d049bb133111ebULL,
        0x2545f4914f6cdd1dULL,
    };

    static DiceRng from_seed(uint64_t seed) noexcept;
    static bool from_state(const std::array<uint64_t, 4>& words, DiceRng& out) noexcept;
    [[nodiscard]] const std::array<uint64_t, 4>& state_words() const noexcept { return state; }

    uint64_t next_u64() noexcept;

    /// Unbiased integer in [0, bound). Returns 0 when bound <= 1.
    uint32_t next_bounded(uint32_t bound) noexcept;

    bool operator==(const DiceRng&) const = default;
};

static_assert(sizeof(DiceRng) == 32, "DiceRng must remain a compact 32-byte value");

/// A dice roll
struct DiceRoll {
    operator bool() const noexcept { return (dice > 0 && sides > 0) || bonus > 0; }
    int dice = 0;  ///< Number of dice to roll
    int sides = 0; ///< Number of sides on the dice
    int bonus = 0; ///< Additional bonus
};

bool operator==(const DiceRoll& lhs, const DiceRoll& rhs);
bool operator<(const DiceRoll& lhs, const DiceRoll& rhs);

/// Seeds the fallback dice PRNG used when no world/simulation RNG is bound.
void seed_default_dice_rng(uint64_t seed) noexcept;

/// Binds an owner-thread deterministic DiceRng for legacy/script roll_dice calls.
/// Pass nullptr to restore the fallback PRNG. Returns the previously bound RNG.
DiceRng* bind_active_dice_rng(DiceRng* rng) noexcept;

/// Returns the currently bound DiceRng, or the fallback PRNG if none is bound.
DiceRng& active_dice_rng() noexcept;

/// Rolls a set of dice using an explicit deterministic RNG.
int roll_dice(DiceRng& rng, DiceRoll roll, int multiplier = 1) noexcept;

/// Rolls a batch of dice using an explicit deterministic RNG.
/// multipliers may be empty (defaults every row to 1) or match rolls.size().
/// Mismatched sizes return false without mutating rng or results.
bool roll_dice_batch(DiceRng& rng, std::span<const DiceRoll> rolls,
    std::span<const int> multipliers, std::span<int> results) noexcept;

/// Rolls a set of exploding dice using an explicit deterministic RNG.
int roll_dice_explode(DiceRng& rng, DiceRoll dice, int on = 0, int limit = 0) noexcept;

/// Rolls a set of dice against active_dice_rng().
/// @param roll Dice to roll
/// @param multiplier Roll dice n times
int roll_dice(DiceRoll roll, int multiplier = 1);

/// Rolls a set of exploding dice against active_dice_rng().
/// @param dice Dice to roll
/// @param on Value to explode on, default is the sides of the dice
/// @param limit Limit of the number of explosions, default limit is 20
int roll_dice_explode(DiceRoll dice, int on = 0, int limit = 0);

} // namespace nw
