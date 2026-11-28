#include "smalls_creature_spells.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
constexpr size_t rows_limit = 65536;
constexpr size_t bytes_limit = 16 * 1024 * 1024;
unsigned char fold_ascii(unsigned char value) noexcept
{
    if (value >= 'A' && value <= 'Z') {
        return static_cast<unsigned char>(value + ('a' - 'A'));
    }
    return value;
}

bool contains_casefold_ascii(std::string_view haystack, std::string_view needle)
{
    if (needle.empty()) {
        return true;
    }
    return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
               [](unsigned char lhs, unsigned char rhs) {
                   return fold_ascii(lhs) == fold_ascii(rhs);
               })
        != haystack.end();
}

int compare_casefold_ascii(std::string_view lhs, std::string_view rhs) noexcept
{
    const size_t count = std::min(lhs.size(), rhs.size());
    for (size_t index = 0; index < count; ++index) {
        const auto left = fold_ascii(static_cast<unsigned char>(lhs[index]));
        const auto right = fold_ascii(static_cast<unsigned char>(rhs[index]));
        if (left != right) {
            return left < right ? -1 : 1;
        }
    }
    if (lhs.size() == rhs.size()) {
        return 0;
    }
    return lhs.size() < rhs.size() ? -1 : 1;
}

size_t row_bytes(const CreatureSpellViewSnapshot& rows)
{
    return (rows.classes.capacity() + rows.metamagic.capacity()) * sizeof(CreatureSpellChoice)
        + rows.rows.capacity() * sizeof(CreatureSpellRow);
}
void retained(const CreatureSpellViewSnapshot& rows)
{
    const auto bytes = row_bytes(rows);
    require_with_context(bytes <= bytes_limit && rows.text.capacity() <= bytes_limit - bytes,
        "Spell presentation retained storage budget exceeded");
}
CreatureSpellTextSlice append_name(int32_t strref, std::string_view fallback, int32_t id, CreatureSpellViewSnapshot& output)
{
    std::string name;
    if (strref >= 0) { name = kernel::strings().get(static_cast<uint32_t>(strref)); }
    if (name.empty() || name.starts_with("Bad Strref")) { name = std::string{fallback} + " " + std::to_string(id); }
    const auto bytes = row_bytes(output);
    ERRARE("[client/spells] key {} string reference {} row bytes {} text {} name {} limit {}", id, strref, bytes, output.text.size(), name.size(), bytes_limit);
    require_with_context(bytes <= bytes_limit && output.text.size() <= bytes_limit - bytes
            && name.size() <= bytes_limit - bytes - output.text.size(),
        "Spell presentation text budget exceeded");
    const auto offset = static_cast<uint32_t>(output.text.size());
    output.text += name;
    retained(output);
    return {offset, static_cast<uint32_t>(name.size())};
}
void choices(std::span<const CreatureSpellChoiceData> input, bool classes, CreatureSpellViewSnapshot& output)
{
    auto& rows = classes ? output.classes : output.metamagic;
    rows.reserve(input.size());
    std::vector<int32_t> keys;
    keys.reserve(input.size());
    for (const auto& value : input) {
        ERRARE("[client/spells] choice {} class {} name {}", value.value, classes, value.name_strref);
        require_with_context(value.value >= 0 && (classes || !value.memorizes), "Invalid spell choice value");
        keys.push_back(value.value);
        rows.push_back({value.value, append_name(value.name_strref, classes ? "Class" : "Metamagic", value.value, output), value.memorizes});
    }
    std::ranges::sort(keys);
    require_with_context(std::ranges::adjacent_find(keys) == keys.end(), "Repeated spell choice value");
}
const CreatureSpellChoice& selected(std::span<const CreatureSpellChoice> rows, int32_t value)
{
    require_with_context(!rows.empty(), "Spell presentation has no offered choices");
    const auto found = value < 0 ? rows.begin() : std::ranges::find(rows, value, &CreatureSpellChoice::value);
    require_with_context(found != rows.end(), "Selected spell choice is not offered");
    return *found;
}
} // namespace

std::string_view CreatureSpellViewSnapshot::text_view(CreatureSpellTextSlice slice) const noexcept
{
    if (slice.offset > text.size() || slice.length > text.size() - slice.offset) {
        return {};
    }
    return std::string_view{text}.substr(slice.offset, slice.length);
}

bool build_creature_spell_choices(std::span<const CreatureSpellChoiceData> classes,
    std::span<const CreatureSpellChoiceData> modifiers, ObjectHandle object,
    int32_t selected_class, int32_t selected_modifier, bool read_only,
    CreatureSpellViewSnapshot& output, std::string& error)
{
    ERRARE("[client/spells] choices owner {} classes {} modifiers {} selected {} {}", object.to_ull(), classes.size(), modifiers.size(), selected_class, selected_modifier);
    try {
        require_with_context(object.type == ObjectType::creature && object.id != object_invalid
                && object.version != ObjectHandle::max_version,
            "Invalid Spells presentation owner");
        require_with_context(classes.size() <= rows_limit && modifiers.size() <= rows_limit, "Spell choice row budget exceeded");
        CreatureSpellViewSnapshot staged;
        staged.object = object;
        staged.read_only = read_only;
        choices(classes, true, staged);
        choices(modifiers, false, staged);
        if (classes.empty()) {
            require_with_context(selected_class < 0, "Creature has no offered casting class");
            staged.status = CreatureSpellViewStatus::ready;
            staged.diagnostic = "Creature has no spellcasting classes";
        } else {
            const auto& choice = selected(staged.classes, selected_class);
            staged.selected_class = choice.value;
            staged.memorizes = choice.memorizes;
            staged.selected_metamagic = selected(staged.metamagic, selected_modifier).value;
            staged.diagnostic = "Loading spells...";
        }
        retained(staged);
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_creature_spell_rows(std::span<const CreatureSpellRowData> rows,
    const CreatureSpellViewSnapshot& choices, CreatureSpellViewSnapshot& output, std::string& error)
{
    ERRARE("[client/spells] rows owner {} rows {} class {} modifier {}", choices.object.to_ull(), rows.size(), choices.selected_class, choices.selected_metamagic);
    try {
        require_with_context(rows.size() <= rows_limit && choices.classes.size() <= rows_limit
                && choices.metamagic.size() <= rows_limit && choices.rows.empty(),
            "Spell row budget or choice state is invalid");
        require_with_context(choices.object.type == ObjectType::creature && choices.object.id != object_invalid
                && choices.object.version != ObjectHandle::max_version,
            "Invalid Spells presentation owner");
        retained(choices);
        require_with_context(choices.status == CreatureSpellViewStatus::empty && !choices.classes.empty()
                && choices.selected_class >= 0 && choices.selected_metamagic >= 0,
            "Spell rows require completed offered choices");
        require_with_context(selected(choices.classes, choices.selected_class).memorizes == choices.memorizes,
            "Spell memorization mode differs from selected class");
        (void)selected(choices.metamagic, choices.selected_metamagic);
        for (const auto& batch : {std::span{choices.classes}, std::span{choices.metamagic}}) {
            for (const auto& row : batch) {
                require_with_context(row.name.offset <= choices.text.size()
                        && row.name.length <= choices.text.size() - row.name.offset,
                    "Spell choice label is outside its owned text");
            }
        }
        auto staged = choices;
        staged.rows.reserve(rows.size());
        for (const auto& row : rows) {
            ERRARE("[client/spells] key {} level {} uses {}", row.spell_id, row.level, row.uses);
            require_with_context(row.spell_id >= 0 && row.level >= 0 && row.level <= 9 && row.uses >= 0,
                "Spell value is outside the widget's supported range");
            staged.rows.push_back({row.spell_id, row.level, row.uses,
                append_name(row.name_strref, "Spell", row.spell_id, staged), row.known});
        }
        std::ranges::sort(staged.rows, {}, &CreatureSpellRow::spell_id);
        require_with_context(std::ranges::adjacent_find(staged.rows, {}, &CreatureSpellRow::spell_id) == staged.rows.end(), "Repeated spell row key");
        std::sort(staged.rows.begin(), staged.rows.end(), [&staged](const auto& left, const auto& right) {
            const auto order = compare_casefold_ascii(staged.text_view(left.name), staged.text_view(right.name));
            return order == 0 ? left.spell_id < right.spell_id : order < 0;
        });
        retained(staged);
        staged.status = CreatureSpellViewStatus::ready;
        staged.diagnostic.clear();
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void filter_creature_spell_rows(const CreatureSpellViewSnapshot& snapshot,
    std::string_view query,
    int32_t spell_level,
    std::vector<uint32_t>& output)
{
    output.clear();
    if (snapshot.status != CreatureSpellViewStatus::ready
        || spell_level < -1 || spell_level > 9) {
        return;
    }

    output.reserve(snapshot.rows.size());
    for (size_t index = 0; index < snapshot.rows.size(); ++index) {
        const auto& row = snapshot.rows[index];
        if ((spell_level < 0 || row.level == spell_level)
            && contains_casefold_ascii(snapshot.text_view(row.name), query)) {
            output.push_back(static_cast<uint32_t>(index));
        }
    }
}

} // namespace nw::toolset
