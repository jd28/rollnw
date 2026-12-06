#include "body_part_catalog.hpp"

#include "../../resources/ResourceManager.hpp"
#include "../../rules/attributes.hpp"
#include "../../rules/creature_body_parts.hpp"

#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <string_view>

#include <fmt/format.h>

namespace nwn1 {
namespace {

struct PartDescriptor {
    int32_t part_id;
    int32_t mirror_part_id;
    std::string_view token;
    std::string_view anchor;
    std::string_view label;
    uint32_t flags;
};

constexpr int32_t part_belt = 0;
constexpr int32_t part_bicep_left = 1;
constexpr int32_t part_bicep_right = 2;
constexpr int32_t part_foot_left = 3;
constexpr int32_t part_foot_right = 4;
constexpr int32_t part_forearm_left = 5;
constexpr int32_t part_forearm_right = 6;
constexpr int32_t part_hand_left = 7;
constexpr int32_t part_hand_right = 8;
constexpr int32_t part_head = 9;
constexpr int32_t part_neck = 10;
constexpr int32_t part_pelvis = 11;
constexpr int32_t part_shin_left = 12;
constexpr int32_t part_shin_right = 13;
constexpr int32_t part_shoulder_left = 14;
constexpr int32_t part_shoulder_right = 15;
constexpr int32_t part_thigh_left = 16;
constexpr int32_t part_thigh_right = 17;
constexpr int32_t part_torso = 18;
constexpr int32_t part_robe = 19;

constexpr uint32_t visible = nw::creature_body_part_info_flag_editor_visible;
constexpr std::array part_descriptors{
    PartDescriptor{part_head, -1, "head", "head_g", "Head", visible},
    PartDescriptor{part_neck, -1, "neck", "neck_g", "Neck", visible},
    PartDescriptor{part_torso, -1, "chest", "torso_g", "Torso", visible},
    PartDescriptor{part_pelvis, -1, "pelvis", "pelvis_g", "Pelvis", visible},
    PartDescriptor{part_bicep_left, part_bicep_right, "bicepl", "lbicep_g", "Bicep, Left", visible},
    PartDescriptor{part_bicep_right, part_bicep_left, "bicepr", "rbicep_g", "Bicep, Right", visible},
    PartDescriptor{part_forearm_left, part_forearm_right, "forel", "lforearm_g", "Forearm, Left", visible},
    PartDescriptor{part_forearm_right, part_forearm_left, "forer", "rforearm_g", "Forearm, Right", visible},
    PartDescriptor{part_hand_left, part_hand_right, "handl", "lhand_g", "Hand, Left", visible},
    PartDescriptor{part_hand_right, part_hand_left, "handr", "rhand_g", "Hand, Right", visible},
    PartDescriptor{part_thigh_left, part_thigh_right, "legl", "lthigh_g", "Thigh, Left", visible},
    PartDescriptor{part_thigh_right, part_thigh_left, "legr", "rthigh_g", "Thigh, Right", visible},
    PartDescriptor{part_shin_left, part_shin_right, "shinl", "lshin_g", "Shin, Left", visible},
    PartDescriptor{part_shin_right, part_shin_left, "shinr", "rshin_g", "Shin, Right", visible},
    PartDescriptor{part_foot_left, part_foot_right, "footl", "lfoot_g", "Foot, Left", visible},
    PartDescriptor{part_foot_right, part_foot_left, "footr", "rfoot_g", "Foot, Right", visible},
    PartDescriptor{part_belt, -1, "belt", "belt_g", "Belt", visible},
    PartDescriptor{part_shoulder_left, part_shoulder_right, "shol", "lshoulder_g", "Shoulder, Left", visible},
    PartDescriptor{part_shoulder_right, part_shoulder_left, "shor", "rshoulder_g", "Shoulder, Right", visible},
    PartDescriptor{part_robe, -1, "robe", "", "Robe", nw::creature_body_part_info_flag_robe},
};

struct AssemblyDescriptor {
    int32_t appearance = -1;
    int32_t gender = 0;
    int32_t phenotype = 0;
    int32_t fallback_phenotype = 0;
    int32_t assembly_id = -1;
    nw::String prefix;
    nw::String fallback_prefix;
};

struct AssemblyLookup {
    int32_t appearance = -1;
    int32_t gender = 0;
    int32_t phenotype = 0;
    int32_t fallback_phenotype = 0;
    int32_t assembly_id = -1;
};

struct PrefixModels {
    std::array<nw::Vector<std::pair<int32_t, nw::Resref>>, part_descriptors.size()> by_part;
};

using ModelBatch = absl::flat_hash_map<nw::String, PrefixModels>;

nw::Vector<AssemblyLookup> assembly_lookup;

int32_t find_part_index(std::string_view token) noexcept
{
    for (size_t i = 0; i < part_descriptors.size(); ++i) {
        if (part_descriptors[i].token == token) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

bool decode_model_resource(
    nw::Resource resource,
    ModelBatch& models)
{
    if (resource.type != nw::ResourceType::mdl) { return false; }
    const auto name = resource.resref.view();
    if (name.size() < 6 || name[0] != 'p' || (name[1] != 'm' && name[1] != 'f')) {
        return false;
    }
    const auto separator = name.find('_');
    if (separator == nw::StringView::npos || separator + 4 >= name.size()) {
        return false;
    }

    const auto prefix = name.substr(0, separator + 1);
    auto prefix_it = models.find(prefix);
    if (prefix_it == models.end()) {
        prefix_it = models.emplace(nw::String{prefix}, PrefixModels{}).first;
    }

    const auto suffix = name.substr(name.size() - 3);
    int32_t option_id = -1;
    const auto parsed = std::from_chars(
        suffix.data(), suffix.data() + suffix.size(), option_id);
    if (parsed.ec != std::errc{} || parsed.ptr != suffix.data() + suffix.size()
        || option_id <= 0 || option_id >= 255) {
        return false;
    }

    const auto token = name.substr(separator + 1, name.size() - separator - 4);
    const int32_t part_index = find_part_index(token);
    if (part_index < 0) {
        return false;
    }
    auto& entries = prefix_it->second.by_part[static_cast<size_t>(part_index)];
    for (auto& [existing_id, existing_ref] : entries) {
        if (existing_id == option_id) {
            existing_ref = resource.resref;
            return true;
        }
    }
    entries.emplace_back(option_id, resource.resref);
    return true;
}

} // namespace

bool build_body_part_catalog(
    const nw::AppearanceArray& appearances,
    std::span<const int32_t> phenotype_fallbacks,
    const nw::ResourceManager& resources,
    nw::CreatureBodyPartCatalog& output,
    nw::String& diagnostic)
{
    diagnostic.clear();
    if (phenotype_fallbacks.empty()) {
        diagnostic = "Creature body-part catalog requires phenotype fallbacks";
        return false;
    }
    for (const auto fallback : phenotype_fallbacks) {
        if (fallback < 0
            || static_cast<size_t>(fallback) >= phenotype_fallbacks.size()) {
            diagnostic = "Creature body-part catalog received an out-of-range phenotype fallback";
            return false;
        }
    }

    nw::Vector<AssemblyDescriptor> assemblies;
    absl::flat_hash_set<uint64_t> seen_assemblies;
    ModelBatch models;
    const auto assembly_key = [](size_t appearance, int32_t gender, int32_t phenotype) noexcept -> uint64_t {
        return (static_cast<uint64_t>(appearance) << 33)
            | (static_cast<uint64_t>(gender & 1) << 32)
            | static_cast<uint32_t>(phenotype);
    };
    const auto append_assembly = [&](size_t appearance,
                                     int32_t gender,
                                     int32_t phenotype,
                                     int32_t fallback) {
        if (!seen_assemblies.insert(assembly_key(appearance, gender, phenotype)).second) {
            return;
        }

        const auto& info = appearances.entries[appearance];
        const char sex = gender == 1 ? 'f' : 'm';
        AssemblyDescriptor assembly;
        assembly.appearance = static_cast<int32_t>(appearance);
        assembly.gender = gender;
        assembly.phenotype = phenotype;
        assembly.fallback_phenotype = fallback;
        assembly.assembly_id = static_cast<int32_t>(assemblies.size());
        assembly.prefix = fmt::format(
            "p{}{}{}_", sex, info.model.view(), phenotype);
        assembly.fallback_prefix = fmt::format(
            "p{}{}{}_", sex, info.model.view(), fallback);
        assemblies.push_back(std::move(assembly));
    };

    for (size_t appearance = 0; appearance < appearances.entries.size(); ++appearance) {
        const auto& info = appearances.entries[appearance];
        if (!info.valid()
            || info.model_type != nw::AppearanceModelType::parts
            || info.model.empty()) {
            continue;
        }
        for (int32_t gender = 0; gender <= 1; ++gender) {
            for (size_t phenotype = 0; phenotype < phenotype_fallbacks.size(); ++phenotype) {
                append_assembly(appearance, gender,
                    static_cast<int32_t>(phenotype),
                    phenotype_fallbacks[phenotype]);
            }
        }
    }

    resources.visit([&](nw::Resource resource) {
        (void)decode_model_resource(resource, models);
    });

    // Persisted phenotypes and hak resources are not constrained to the rows
    // declared by phenotype.2da. Add every assembly prefix observed in the
    // resolved model registry, using the table only to select its fallback.
    nw::Vector<nw::StringView> observed_prefixes;
    observed_prefixes.reserve(models.size());
    for (const auto& [prefix, _] : models) {
        observed_prefixes.push_back(prefix);
    }
    std::ranges::sort(observed_prefixes);

    for (size_t appearance = 0; appearance < appearances.entries.size(); ++appearance) {
        const auto& info = appearances.entries[appearance];
        if (!info.valid()
            || info.model_type != nw::AppearanceModelType::parts
            || info.model.empty()) {
            continue;
        }
        for (int32_t gender = 0; gender <= 1; ++gender) {
            const char sex = gender == 1 ? 'f' : 'm';
            const nw::String base = fmt::format("p{}{}", sex, info.model.view());
            for (const nw::StringView name : observed_prefixes) {
                if (!name.starts_with(base) || name.back() != '_') {
                    continue;
                }
                const auto digits = name.substr(
                    base.size(), name.size() - base.size() - 1);
                int32_t phenotype = -1;
                const auto parsed = std::from_chars(
                    digits.data(), digits.data() + digits.size(), phenotype);
                if (digits.empty() || parsed.ec != std::errc{}
                    || parsed.ptr != digits.data() + digits.size()
                    || phenotype < 0) {
                    continue;
                }
                const int32_t fallback = static_cast<size_t>(phenotype)
                        < phenotype_fallbacks.size()
                    ? phenotype_fallbacks[static_cast<size_t>(phenotype)]
                    : 0;
                append_assembly(appearance, gender, phenotype, fallback);
            }
        }
    }

    nw::Vector<nw::CreatureBodyPartSet> sets;
    nw::Vector<nw::CreatureBodyPartInfo> parts;
    nw::Vector<nw::CreatureBodyPartOption> options;
    nw::Vector<AssemblyLookup> lookup;
    sets.reserve(assemblies.size());
    lookup.reserve(assemblies.size());

    for (const auto& assembly : assemblies) {
        nw::CreatureBodyPartSet set;
        set.assembly_id = assembly.assembly_id;
        set.part_offset = static_cast<uint32_t>(parts.size());

        const auto primary_it = models.find(assembly.prefix);
        const PrefixModels* primary = primary_it != models.end() ? &primary_it->second : nullptr;
        const PrefixModels* fallback = nullptr;
        if (assembly.fallback_prefix != assembly.prefix) {
            const auto fallback_it = models.find(assembly.fallback_prefix);
            if (fallback_it != models.end()) { fallback = &fallback_it->second; }
        }

        for (size_t part_index = 0; part_index < part_descriptors.size(); ++part_index) {
            const auto& descriptor = part_descriptors[part_index];
            const bool has_primary = primary && !primary->by_part[part_index].empty();
            const bool has_fallback = fallback && !fallback->by_part[part_index].empty();
            // Robe selections are pure NWN1 policy values: 0 inherits the
            // equipped armor robe and 255 suppresses it. They remain valid
            // even when the assembly has no standalone robe model resource.
            if (!has_primary && !has_fallback && descriptor.part_id != part_robe) {
                continue;
            }

            nw::CreatureBodyPartInfo part;
            part.part_id = descriptor.part_id;
            part.mirror_part_id = descriptor.mirror_part_id;
            part.option_offset = static_cast<uint32_t>(options.size());
            part.flags = descriptor.flags;
            part.anchor = nw::Resref{descriptor.anchor};
            part.label = descriptor.label;

            options.push_back({
                .part_id = descriptor.part_id,
                .option_id = 0,
                .flags = descriptor.part_id == part_robe
                    ? nw::creature_body_part_option_flag_armor
                    : nw::creature_body_part_option_flag_empty,
            });
            if (has_primary || has_fallback) {
                std::array<nw::Resref, 255> resolved;
                if (has_fallback) {
                    for (const auto& [opt_id, resref] : fallback->by_part[part_index]) {
                        resolved[static_cast<size_t>(opt_id)] = resref;
                    }
                }
                if (has_primary) {
                    for (const auto& [opt_id, resref] : primary->by_part[part_index]) {
                        resolved[static_cast<size_t>(opt_id)] = resref;
                    }
                }
                for (int32_t option_id = 1; option_id < 255; ++option_id) {
                    auto& model = resolved[static_cast<size_t>(option_id)];
                    if (model.empty()) { continue; }
                    options.push_back({
                        .part_id = descriptor.part_id,
                        .option_id = option_id,
                        .model = model,
                    });
                }
            }
            if (descriptor.mirror_part_id >= 0 || descriptor.part_id == part_robe) {
                options.push_back({
                    .part_id = descriptor.part_id,
                    .option_id = 255,
                    .flags = descriptor.part_id == part_robe
                        ? nw::creature_body_part_option_flag_empty
                        : nw::creature_body_part_option_flag_mirror,
                });
            }
            part.option_count = static_cast<uint32_t>(options.size())
                - part.option_offset;
            parts.push_back(std::move(part));
        }

        set.part_count = static_cast<uint32_t>(parts.size()) - set.part_offset;
        sets.push_back(set);
        lookup.push_back({
            .appearance = assembly.appearance,
            .gender = assembly.gender,
            .phenotype = assembly.phenotype,
            .fallback_phenotype = assembly.fallback_phenotype,
            .assembly_id = assembly.assembly_id,
        });
    }

    if (!output.publish(sets, parts, options, diagnostic)) {
        return false;
    }
    assembly_lookup = std::move(lookup);
    return true;
}

int32_t body_part_assembly_id(
    int32_t appearance,
    int32_t gender,
    int32_t phenotype,
    int32_t fallback_phenotype) noexcept
{
    const int32_t normalized_gender = gender == 1 ? 1 : 0;
    const auto exact = std::ranges::find_if(assembly_lookup, [&](const auto& row) {
        return row.appearance == appearance
            && row.gender == normalized_gender
            && row.phenotype == phenotype;
    });
    if (exact != assembly_lookup.end()) { return exact->assembly_id; }

    const auto fallback = std::ranges::find_if(assembly_lookup, [&](const auto& row) {
        return row.appearance == appearance
            && row.gender == normalized_gender
            && row.phenotype == fallback_phenotype;
    });
    return fallback == assembly_lookup.end() ? -1 : fallback->assembly_id;
}

} // namespace nwn1
