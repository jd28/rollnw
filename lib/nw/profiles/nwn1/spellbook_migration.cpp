#include "spellbook_migration.hpp"

#include "../../util/error_context.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <tuple>
#include <vector>

namespace nwn1 {
bool migrate_legacy_spellbook_rows(std::span<const nlohmann::json> input,
    std::span<nlohmann::json> output, std::string& error)
{
    ERRARE("[nwn1/spellbook-migration] batches={}", input.size());
    error.clear();
    try {
        nw::require_with_context(input.size() <= 16 && input.size() == output.size(), "Invalid spellbook migration batch");
        size_t total = 0;
        for (const auto& source : input) {
            nw::require_with_context(source.is_array() && source.size() <= 65536 - total, "Spellbook migration exceeds 65536 rows or is not an array");
            total += source.size();
        }
        std::vector<nlohmann::json> staged;
        staged.reserve(input.size());
        constexpr std::array names{"source", "tier", "slot", "ability", "modifier", "flags"};
        constexpr std::array destinations{"class_id", "spell_level", "slot", "spell_id", "metamagic", "flags"};
        for (size_t batch = 0; batch < input.size(); ++batch) {
            ERRARE("[nwn1/spellbook-migration] batch={}", batch);
            const auto& source = input[batch];
            std::vector<std::array<int32_t, 6>> rows;
            rows.reserve(source.size());
            for (size_t index = 0; index < source.size(); ++index) {
                ERRARE("[nwn1/spellbook-migration] batch={} row={}", batch, index);
                const auto& value = source[index];
                nw::require_with_context(value.is_object() && value.size() == names.size(), "Legacy spellbook row has missing or unknown fields");
                std::array<int32_t, 6> row{};
                for (size_t column = 0; column < names.size(); ++column) {
                    ERRARE("[nwn1/spellbook-migration] field='{}'", names[column]);
                    const auto& number = value.at(names[column]);
                    nw::require_with_context(number.is_number_integer(), "Legacy spellbook field is not an integer");
                    const int64_t minimum = column == 5 ? 0 : INT32_MIN;
                    const int64_t maximum = column == 5 ? int64_t{UINT32_MAX} : INT32_MAX;
                    if (number.is_number_unsigned()) {
                        nw::require_with_context(number.get<uint64_t>() <= uint64_t(maximum), "Legacy spellbook field exceeds its integer range");
                    }
                    const auto integer = number.get<int64_t>();
                    nw::require_with_context(integer >= minimum && integer <= maximum, "Legacy spellbook field exceeds its integer range");
                    row[column] = column == 5 ? std::bit_cast<int32_t>(uint32_t(integer)) : int32_t(integer);
                }
                nw::require_with_context(row[0] >= 0 && row[1] >= 0 && row[2] >= -1 && row[3] >= -1 && row[4] >= 0,
                    "Legacy spellbook row has invalid source/tier/slot/ability/modifier");
                rows.push_back(row);
            }
            // Only the final flags column is unsigned in the legacy ordering.
            std::ranges::sort(rows, {}, [](const auto& row) {
                return std::tuple{row[0], row[1], row[2], row[3], row[4], std::bit_cast<uint32_t>(row[5])};
            });
            for (size_t i = 1; i < rows.size(); ++i) {
                ERRARE("[nwn1/spellbook-migration] sorted rows={} and {}", i - 1, i);
                const auto& a = rows[i - 1];
                const auto& b = rows[i];
                nw::require_with_context(a[0] != b[0] || a[1] != b[1] || a[2] != b[2]
                        || (b[2] == -1 && a[3] != b[3]),
                    "Legacy spellbook contains duplicate known spells or prepared slots");
            }
            auto converted = nlohmann::json::array();
            converted.get_ref<nlohmann::json::array_t&>().reserve(rows.size());
            for (const auto& row : rows) {
                auto value = nlohmann::json::object();
                for (size_t i = 0; i < row.size(); ++i) {
                    value[destinations[i]] = row[i];
                }
                converted.push_back(std::move(value));
            }
            staged.push_back(std::move(converted));
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i].swap(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = nw::error_with_context(ex.what());
        return false;
    }
}
bool migrate_creature_spellbook_archives(std::span<const nlohmann::json> input,
    std::span<nlohmann::json> output, std::string& error)
{
    ERRARE("[nwn1/spellbook-migration] object envelopes={}", input.size());
    error.clear();
    try {
        nw::require_with_context(input.size() <= 16 && input.size() == output.size(), "Invalid spellbook archive batch");
        constexpr auto schema = "nwn1.propsets.CreatureSpellbook";
        std::vector<size_t> selected;
        std::vector<size_t> empty_creatures;
        std::vector<nlohmann::json> sources;
        size_t total = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[nwn1/spellbook-migration] object envelope={}", i);
            const auto& archive = input[i];
            nw::require_with_context(archive.is_object(), "Spellbook archive is not an object envelope");
            const auto components = archive.find("components");
            if (components == archive.end()) { continue; }
            nw::require_with_context(components->is_object(), "Spellbook archive components must be an object");
            const auto legacy = components->find("ability_loadout");
            if (legacy == components->end()) {
                // Native creature envelopes declare this persistent profile
                // schema even when they have never had any spells. There is no
                // object-type discriminator in the object base JSON section.
                // Do not repair an existing but malformed new spellbook section;
                // ordinary typed deserialization must reject it.
                if (archive.contains("nwn1.propsets.CreatureDescriptor") && !archive.contains(schema)) {
                    empty_creatures.push_back(i);
                }
                continue;
            }
            const auto destination = archive.find(schema);
            if (destination != archive.end()) {
                nw::require_with_context(destination->is_object(), "Spellbook propset section must be an object");
                nw::require_with_context(!destination->contains("entries"), "Archive contains both legacy and profile spellbooks");
            }
            nw::require_with_context(legacy->is_array() && legacy->size() <= 65536 - total,
                "Spellbook archive migration exceeds 65536 rows or is not an array");
            total += legacy->size();
            selected.push_back(i);
        }
        // Check aggregate bounds before copying any selected collection.
        sources.reserve(selected.size());
        for (auto i : selected) {
            sources.push_back(input[i].at("components").at("ability_loadout"));
        }
        std::vector<nlohmann::json> converted(sources.size());
        if (!migrate_legacy_spellbook_rows(sources, converted, error)) { return false; }
        std::vector<nlohmann::json> staged(input.size());
        for (auto index : empty_creatures) {
            staged[index] = input[index];
            staged[index][schema]["entries"] = nlohmann::json::array();
        }
        for (size_t i = 0; i < selected.size(); ++i) {
            auto& replacement = staged[selected[i]];
            replacement = input[selected[i]];
            replacement["components"].erase("ability_loadout");
            replacement[schema]["entries"] = std::move(converted[i]);
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i].swap(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = nw::error_with_context(ex.what());
        return false;
    }
}

} // namespace nwn1
