#include "creature_ability_loadout.hpp"

#include "../../kernel/Rules.hpp"
#include "../../log.hpp"
#include "../../objects/Creature.hpp"
#include "../../objects/ObjectComponentSystem.hpp"
#include "../../objects/ObjectManager.hpp"
#include "../../objects/ObjectText.hpp"
#include "../../serialization/Gff.hpp"
#include "../../smalls/Array.hpp"
#include "../../smalls/propset_json.hpp"
#include "../../smalls/propset_records.hpp"
#include "../../smalls/runtime.hpp"
#include "../../util/error_context.hpp"
#include "legacy_spellbook_gff.hpp"
#include "spellbook_migration.hpp"
#include <bit>

#include <algorithm>
#include <array>
#include <vector>

#include <fmt/format.h>
#include <nlohmann/json.hpp>

namespace nwn1 {

namespace {

constexpr size_t creature_class_slot_count = 8;

// Keep decoded compatibility rows detached from live object storage. The legacy
// component spelling is only the input format for the shared profile converter.
using SpellRow = std::array<int64_t, 6>;

bool read_legacy_rows(std::span<const nw::GffStruct> input,
    std::vector<nlohmann::json>& output, std::string& error)
{
    ERRARE("[nwn1/gff-spellbooks] creatures={}", input.size());
    error.clear();
    try {
        nw::require_with_context(input.size() <= 16, "Legacy spellbook batch exceeds 16 creatures");
        const size_t levels = nw::kernel::rules().maximum_spell_levels();
        size_t total = 0;
        // Bound allocations before the legacy decoder creates its vectors.
        for (size_t batch = 0; batch < input.size(); ++batch) {
            ERRARE("[nwn1/gff-spellbooks] creature={}", batch);
            nw::require_with_context(input[batch].valid(), "Invalid creature GFF struct");
            const auto classes = input[batch]["ClassList"];
            nw::require_with_context(classes.size() <= creature_class_slot_count, "Creature exceeds 8 legacy class slots");
            for (size_t index = 0; index < classes.size(); ++index) {
                for (size_t tier = 0; tier < levels; ++tier) {
                    for (const char* prefix : {"KnownList", "MemorizedList"}) {
                        const auto count = classes[index][fmt::format("{}{}", prefix, tier)].size();
                        ERRARE("[nwn1/gff-spellbooks] class={} tier={} list={} count={}", index, tier, prefix, count);
                        nw::require_with_context(count <= 65536 - total, "Legacy spellbook batch exceeds 65536 source rows");
                        total += count;
                    }
                }
            }
        }
        std::vector<nlohmann::json> staged;
        staged.reserve(input.size());
        for (size_t batch = 0; batch < input.size(); ++batch) {
            ERRARE("[nwn1/gff-spellbooks] creature={}", batch);
            std::vector<SpellRow> rows;
            const auto classes = input[batch]["ClassList"];
            for (size_t index = 0; index < classes.size(); ++index) {
                int32_t source = -1;
                classes[index].get_to("Class", source);
                if (source < 0) { continue; }
                LegacySpellBook book;
                nw::require_with_context(deserialize_legacy_spellbook(book, classes[index]), "Failed to decode legacy class spellbook");
                for (size_t tier = 0; tier < levels; ++tier) {
                    for (auto spell : book.known[tier]) {
                        if (*spell < 0) { continue; }
                        const SpellRow row{source, int64_t(tier), -1, *spell, 0, 0};
                        if (std::ranges::find(rows, row) == rows.end()) { rows.push_back(row); }
                    }
                    const auto& prepared = book.memorized[tier];
                    if (prepared.empty()) { continue; }
                    std::erase_if(rows, [&](const auto& row) {
                        return row[0] == source && row[1] == int64_t(tier)
                            && row[2] >= int64_t(prepared.size());
                    });
                    for (size_t slot = 0; slot < prepared.size(); ++slot) {
                        auto found = std::ranges::find_if(rows, [&](const auto& row) {
                            return row[0] == source && row[1] == int64_t(tier) && row[2] == int64_t(slot);
                        });
                        const auto& entry = prepared[slot];
                        SpellRow row{source, int64_t(tier), int64_t(slot), -1, 0, 0};
                        if (*entry.spell >= 0 && *entry.meta >= 0) {
                            row[3] = *entry.spell;
                            row[4] = *entry.meta;
                            row[5] = static_cast<uint32_t>(entry.flags);
                            if (found != rows.end()) { *found = row; }
                        }
                        // Duplicate classes keep prior populated slots when the
                        // later slot has no spell, matching legacy setter behavior.
                        if (found == rows.end()) { rows.push_back(row); }
                    }
                }
            }
            std::ranges::sort(rows);
            auto result = nlohmann::json::array();
            for (const auto& row : rows) {
                result.push_back({{"source", row[0]}, {"tier", row[1]}, {"slot", row[2]},
                    {"ability", row[3]}, {"modifier", row[4]}, {"flags", row[5]}});
            }
            staged.push_back(std::move(result));
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace

bool read_legacy_creature_spellbooks(std::span<const nw::GffStruct> input,
    std::span<nlohmann::json> output, std::string& error)
{
    if (input.size() != output.size()) {
        error = "Legacy spellbook input/output count mismatch";
        return false;
    }
    std::vector<nlohmann::json> legacy;
    return read_legacy_rows(input, legacy, error)
        && migrate_legacy_spellbook_rows(legacy, output, error);
}

bool import_creature_ability_loadout_from_gff(
    nw::Creature& creature,
    const nw::GffStruct& archive)
{
    nlohmann::json entries;
    std::string error;
    if (!read_legacy_creature_spellbooks({&archive, 1}, {&entries, 1}, error)) {
        LOG_F(ERROR, "{}", error);
        return false;
    }
    auto& runtime = nw::kernel::runtime();
    const auto type = runtime.type_id("nwn1.propsets.CreatureSpellbook", false);
    const auto* definition = runtime.get_struct_def(type);
    if (!definition) { return false; }
    const auto ref = runtime.get_or_create_propset_ref(type, creature.handle());
    nw::smalls::JsonSerializer serializer{&runtime};
    return serializer.deserialize(nlohmann::json{{"entries", std::move(entries)}}, ref, definition);
}

bool capture_creature_spellbooks(std::span<const nw::ObjectHandle> owners,
    std::span<nw::ObjectAbilityAssignment> output, std::string& error)
{
    error.clear();
    try {
        nw::require_with_context(owners.size() <= 16 && owners.size() == output.size(), "Invalid spellbook capture batch");
        auto& runtime = nw::kernel::runtime();
        const auto type = runtime.type_id("nwn1.propsets.CreatureSpellbook", false);
        const auto* definition = runtime.get_struct_def(type);
        nw::require_with_context(definition, "NWN spellbook schema is unavailable");
        nw::smalls::JsonSerializer serializer{&runtime};
        std::vector<nw::ObjectAbilityAssignment> staged;
        size_t count = 0;
        for (auto owner : owners) {
            ERRARE("[nwn1/spellbooks] owner={}", owner.to_ull());
            nw::require_with_context(nw::kernel::objects().valid(owner)
                    && (owner.type == nw::ObjectType::creature || owner.type == nw::ObjectType::player),
                "Invalid spellbook capture owner");
            const auto ref = runtime.get_or_create_propset_ref(type, owner);
            const auto& field = definition->fields[definition->field_index("entries")];
            const auto values = runtime.read_value_field_at_offset(ref, field.offset, field.type_id);
            const auto* array = runtime.resolve_array(values);
            nw::require_with_context(array && array->size() <= 65536 - count,
                "Spellbook capture exceeds 65536 rows or has invalid storage");
            const auto archive = serializer.serialize(ref, definition);
            const auto& entries = archive.at("entries");
            nw::require_with_context(entries.is_array() && entries.size() <= 65536 - count, "Spellbook capture exceeds 65536 rows");
            count += entries.size();
            nw::ObjectAbilityAssignment row;
            row.owner = owner;
            row.expected.reserve(entries.size());
            for (const auto& entry : entries) {
                row.expected.push_back({entry.at("class_id").get<int32_t>(), entry.at("spell_level").get<int32_t>(),
                    entry.at("slot").get<int32_t>(), entry.at("spell_id").get<int32_t>(),
                    entry.at("metamagic").get<int32_t>(), std::bit_cast<uint32_t>(entry.at("flags").get<int32_t>())});
            }
            staged.push_back(std::move(row));
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = nw::error_with_context(ex.what());
        return false;
    }
}

bool prepare_creature_spellbooks(std::span<const nw::ObjectAbilityAssignment> input,
    const nw::smalls::PropsetFieldBindings& fields,
    const nw::smalls::PropsetSnapshot& expected, const nw::smalls::PropsetSnapshot& desired,
    nw::PreparedObjectFields& output, std::string& error)
{
    error.clear();
    try {
        nw::require_with_context(input.size() <= 16, "Invalid spellbook assignment batch");
        auto& runtime = nw::kernel::runtime();
        const auto type = runtime.type_id("nwn1.propsets.CreatureSpellbook", false);
        const auto* definition = runtime.get_struct_def(type);
        nw::require_with_context(definition, "NWN spellbook schema is unavailable");
        const nw::smalls::PropsetFieldRequest field{type, definition->field_index("entries")};
        nw::smalls::PropsetRecordBindings bindings;
        if (!runtime.describe_propset_records({&field, 1}, bindings, error)) { return false; }
        const auto& layout = bindings.fields().front().layout;
        constexpr std::array names{"class_id", "spell_level", "slot", "spell_id", "metamagic", "flags"};
        nw::require_with_context(layout.columns.size() == names.size(), "NWN spellbook record layout changed");
        for (size_t i = 0; i < names.size(); ++i) {
            const auto& column = layout.columns[i];
            nw::require_with_context(column.name == names[i] && column.type == nw::smalls::DataValueType::integer
                    && column.extent == 1 && !column.fixed_array,
                "NWN spellbook record column changed");
        }
        size_t cells = 0;
        for (const auto& source : input) {
            for (auto count : {source.expected.size(), source.desired.size()}) {
                nw::require_with_context(count <= (nw::smalls::propset_edit_elements_limit - cells) / names.size(),
                    "Local spellbook edit exceeds combined record cell limit");
                cells += count * names.size();
            }
        }
        std::vector<nw::smalls::PropsetRecordAssignment> rows;
        for (const auto& source : input) {
            nw::smalls::PropsetRecordAssignment row;
            row.owner = source.owner;
            auto pack = [&](const auto& values, auto& page) {
                nw::require_with_context(values.size() <= nw::object_ability_rows_limit, "Local spellbook edit exceeds 1024 rows");
                const bool valid = nw::validate_object_ability_rows(values, error);
                nw::require_with_context(valid, error);
                page = bindings.fields().front().layout;
                page.count = page.total = uint32_t(values.size());
                page.integers.resize(values.size() * 6);
                for (size_t c = 0; c < 6; ++c) {
                    page.columns[c].offset = uint32_t(c * values.size());
                }
                for (size_t i = 0; i < values.size(); ++i) {
                    const auto& entry = values[i];
                    const std::array row_cells{entry.source, entry.tier, entry.slot, entry.ability, entry.modifier, std::bit_cast<int32_t>(entry.flags)};
                    for (size_t c = 0; c < 6; ++c) {
                        page.integers[c * values.size() + i] = row_cells[c];
                    }
                }
            };
            pack(source.expected, row.expected);
            pack(source.desired, row.desired);
            rows.push_back(std::move(row));
        }
        return nw::prepare_object_fields(runtime, nw::kernel::strings(), nw::kernel::services().generation(),
            fields, expected, desired, {}, {}, {}, {}, {}, output, error, nullptr,
            {}, {}, {}, {}, {}, &bindings, rows);
    } catch (const std::exception& ex) {
        error = nw::error_with_context(ex.what());
        return false;
    }
}

} // namespace nwn1
