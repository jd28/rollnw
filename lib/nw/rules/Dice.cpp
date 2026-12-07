#include "Dice.hpp"

#include <bit>
#include <tuple>

namespace nw {

namespace {

constexpr uint64_t default_dice_seed = 0x524f4c4c4e573031ULL; // "ROLLNW01"

uint64_t splitmix64_next(uint64_t& x) noexcept
{
    uint64_t z = (x += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

thread_local DiceRng default_prng = DiceRng::from_seed(default_dice_seed);
thread_local DiceRng* bound_prng = nullptr;

} // namespace

DiceRng DiceRng::from_seed(uint64_t seed) noexcept
{
    DiceRng rng;
    uint64_t state_seed = seed;
    for (auto& word : rng.state) {
        word = splitmix64_next(state_seed);
    }
    // xoshiro256** forbids the all-zero state; ensure nonzero state deterministically.
    if ((rng.state[0] | rng.state[1] | rng.state[2] | rng.state[3]) == 0) {
        rng.state[0] = 0x9e3779b97f4a7c15ULL;
    }
    return rng;
}

bool DiceRng::from_state(const std::array<uint64_t, 4>& words, DiceRng& out) noexcept
{
    if ((words[0] | words[1] | words[2] | words[3]) == 0) {
        return false;
    }
    out.state = words;
    return true;
}

uint64_t DiceRng::next_u64() noexcept
{
    const uint64_t result = std::rotl(state[1] * 5ULL, 7) * 9ULL;
    const uint64_t t = state[1] << 17;

    state[2] ^= state[0];
    state[3] ^= state[1];
    state[1] ^= state[2];
    state[0] ^= state[3];
    state[2] ^= t;
    state[3] = std::rotl(state[3], 45);

    return result;
}

uint32_t DiceRng::next_bounded(uint32_t bound) noexcept
{
    if (bound <= 1u) { return 0u; }
    // Lemire's nearly divisionless unbiased reduction over 32-bit values.
    uint32_t x = static_cast<uint32_t>(next_u64() >> 32);
    uint64_t m = static_cast<uint64_t>(x) * static_cast<uint64_t>(bound);
    uint32_t l = static_cast<uint32_t>(m);
    if (l < bound) {
        const uint32_t t = (0u - bound) % bound;
        while (l < t) {
            x = static_cast<uint32_t>(next_u64() >> 32);
            m = static_cast<uint64_t>(x) * static_cast<uint64_t>(bound);
            l = static_cast<uint32_t>(m);
        }
    }
    return static_cast<uint32_t>(m >> 32);
}

bool operator==(const DiceRoll& lhs, const DiceRoll& rhs)
{
    return std::tie(lhs.dice, lhs.sides, lhs.bonus) == std::tie(rhs.dice, rhs.sides, rhs.bonus);
}

bool operator<(const DiceRoll& lhs, const DiceRoll& rhs)
{
    return std::tie(lhs.dice, lhs.sides, lhs.bonus) < std::tie(rhs.dice, rhs.sides, rhs.bonus);
}

void seed_default_dice_rng(uint64_t seed) noexcept
{
    default_prng = DiceRng::from_seed(seed);
}

DiceRng* bind_active_dice_rng(DiceRng* rng) noexcept
{
    DiceRng* previous = bound_prng;
    bound_prng = rng;
    return previous;
}

DiceRng& active_dice_rng() noexcept
{
    return bound_prng ? *bound_prng : default_prng;
}

int roll_dice(DiceRng& rng, DiceRoll roll, int multiplier) noexcept
{
    if (!roll) { return 0; }
    if (multiplier <= 0) { multiplier = 1; }
    int result = 0;
    for (int i = 0; i < multiplier; ++i) {
        result += roll.bonus;
        if (roll.sides > 0 && roll.dice > 0) {
            const uint32_t sides = static_cast<uint32_t>(roll.sides);
            for (int j = 0; j < roll.dice; ++j) {
                result += static_cast<int>(rng.next_bounded(sides)) + 1;
            }
        }
    }
    return result;
}

bool roll_dice_batch(DiceRng& rng, std::span<const DiceRoll> rolls,
    std::span<const int> multipliers, std::span<int> results) noexcept
{
    if (rolls.size() != results.size()
        || (!multipliers.empty() && multipliers.size() != rolls.size())) {
        return false;
    }
    for (size_t i = 0; i < rolls.size(); ++i) {
        const int mult = multipliers.empty() ? 1 : multipliers[i];
        results[i] = roll_dice(rng, rolls[i], mult);
    }
    return true;
}

int roll_dice_explode(DiceRng& rng, DiceRoll dice, int on, int limit) noexcept
{
    int result = dice.bonus;
    const int explode_on = on == 0 ? dice.sides : on;
    const int stop_at = limit <= 0 ? 20 : limit;
    if (dice.sides > 0 && dice.dice > 0) {
        const uint32_t sides = static_cast<uint32_t>(dice.sides);
        for (int i = 0; i < dice.dice; ++i) {
            int roll = 0;
            int j = 0;
            do {
                roll = static_cast<int>(rng.next_bounded(sides)) + 1;
                result += roll;
                ++j;
            } while (roll >= explode_on && j <= stop_at); // <= cause first run is 1
        }
    }

    return result;
}

int roll_dice(DiceRoll roll, int multiplier)
{
    return roll_dice(active_dice_rng(), roll, multiplier);
}

int roll_dice_explode(DiceRoll dice, int on, int limit)
{
    return roll_dice_explode(active_dice_rng(), dice, on, limit);
}

} // namespace nw
