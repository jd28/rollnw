#pragma once

#include <nw/objects/ObjectHandle.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::smalls {
struct Runtime;
}

namespace nw::toolset {

struct CreatureSpellTextSlice {
    uint32_t offset = 0;
    uint32_t length = 0;
};

struct CreatureSpellChoice {
    int32_t value = -1;
    CreatureSpellTextSlice name;
    bool memorizes = false;
};

struct CreatureSpellRow {
    int32_t spell_id = -1;
    int32_t level = -1;
    int32_t uses = 0;
    CreatureSpellTextSlice name;
    bool known = false;
};

enum class CreatureSpellViewStatus : uint8_t {
    empty,
    ready,
    invalid_object,
    invalid_data,
};

struct CreatureSpellViewSnapshot {
    ObjectHandle object{};
    CreatureSpellViewStatus status = CreatureSpellViewStatus::empty;
    std::vector<CreatureSpellChoice> classes;
    std::vector<CreatureSpellChoice> metamagic;
    std::vector<CreatureSpellRow> rows;
    std::string text;
    std::string diagnostic;
    int32_t selected_class = -1;
    int32_t selected_metamagic = 0;
    bool memorizes = false;
    bool read_only = false;
    bool known_editable = false;
    bool prepared_editable = false;

    [[nodiscard]] std::string_view text_view(CreatureSpellTextSlice slice) const noexcept;
};

struct CreatureSpellChoiceData {
    int32_t value = -1, name_strref = -1;
    bool memorizes = false;
};
struct CreatureSpellRowData {
    int32_t spell_id = -1, name_strref = -1, level = -1, uses = 0;
    bool known = false;
};

// Owned presentation only, no native/Runtime lookup. <=65536 rows per batch and
// <=16 MiB retained row/text storage. Names use the installed string service.
// Negative selections choose the first offered value; unavailable explicit values
// reject. Nonempty class choices remain loading until complete state is built.
// Empty classes produce a ready empty presentation. Failure preserves output.
bool build_creature_spell_choices(std::span<const CreatureSpellChoiceData> classes,
    std::span<const CreatureSpellChoiceData> modifiers, ObjectHandle object,
    int32_t selected_class, int32_t selected_modifier, bool read_only,
    CreatureSpellViewSnapshot& output, std::string& error);
bool build_creature_spell_rows(std::span<const CreatureSpellRowData> rows,
    const CreatureSpellViewSnapshot& choices, CreatureSpellViewSnapshot& output, std::string& error);

// Builds one presentation snapshot from Smalls-owned spell editor row batches.
// Negative selections choose the first available class and metamagic option.
void build_creature_spell_rows(smalls::Runtime& runtime,
    ObjectHandle active_object,
    int32_t selected_class,
    int32_t selected_metamagic,
    CreatureSpellViewSnapshot& output);

// Replaces output with stable indices into snapshot.rows. Spell levels outside
// [-1, 9] reject the filter and produce no rows; -1 includes every tier.
void filter_creature_spell_rows(const CreatureSpellViewSnapshot& snapshot,
    std::string_view query,
    int32_t spell_level,
    std::vector<uint32_t>& output);

} // namespace nw::toolset
