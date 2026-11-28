#include "preview_nwn_creature.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/ModelCache.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/model/Mdl.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/render/nwn/model_loader.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/string.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <fmt/format.h>
#include <limits>

namespace nw::render::viewer {

nw::Item* equipped_item(const nw::Equips& equips, nw::EquipIndex slot)
{
    auto idx = static_cast<size_t>(slot);
    if (idx >= equips.equips.size()) {
        return nullptr;
    }
    const auto& equip = equips.equips[idx];
    return nw::equip_item_ptr(equip);
}

nw::Appearance visual_appearance(const nw::ObjectVisualState* visual) noexcept
{
    if (!visual || visual->appearance < 0) {
        return nw::Appearance::invalid();
    }
    return nw::Appearance::make(visual->appearance);
}

uint8_t visual_body_variant(const nw::ObjectVisualState* visual) noexcept
{
    return visual && visual->body_variant == 1 ? uint8_t{1} : uint8_t{0};
}

nw::PltColors visual_base_plt_colors(const nw::ObjectVisualState* visual) noexcept
{
    nw::PltColors colors{};
    if (!visual) {
        return colors;
    }

    for (size_t layer = 0; layer < colors.data.size(); ++layer) {
        const uint32_t layer_mask = uint32_t{1} << layer;
        if ((visual->base_plt_color_mask & layer_mask) != 0) {
            colors.data[layer] = visual->base_plt_colors.data[layer];
        }
    }
    return colors;
}

bool visual_row_matches_slot(const nw::ObjectVisualModel& row, nw::EquipIndex slot, int32_t kind) noexcept
{
    return row.slot == static_cast<int32_t>(slot) && row.kind == kind;
}

nw::PltColors visual_row_plt_colors(const nw::ObjectVisualModel& row, nw::PltColors colors) noexcept
{
    for (size_t layer = 0; layer < colors.data.size(); ++layer) {
        const uint32_t layer_mask = uint32_t{1} << layer;
        if ((row.plt_color_mask & layer_mask) != 0) {
            colors.data[layer] = row.plt_colors.data[layer];
        }
    }
    return colors;
}

bool visual_row_is_humanoid_body_part(const nw::ObjectVisualModel& row) noexcept
{
    return row.kind == nw::ObjectVisualModelKind::creature_model_part
        && (row.slot == -1
            || row.slot == static_cast<int32_t>(nw::EquipIndex::chest));
}

bool visual_row_requests_model_part(const nw::ObjectVisualModel& row) noexcept
{
    return row.model_part > 0 && row.model_part != 255;
}

std::string visual_row_body_part_name(const nw::ObjectVisualModel& row)
{
    if (row.part == static_cast<int32_t>(nw::ItemModelParts::armor_robe)) {
        return "robe";
    }
    if (!row.attach_to.empty()) {
        return row.attach_to.string();
    }
    return fmt::format("part {}", row.part);
}

bool visual_row_is_creature_attachment(const nw::ObjectVisualModel& row) noexcept
{
    return row.kind == nw::ObjectVisualModelKind::creature_attachment
        && (row.part == nw::ObjectVisualCreatureAttachmentPart::wing
            || row.part == nw::ObjectVisualCreatureAttachmentPart::tail);
}

bool visual_row_is_creature_wing_attachment(const nw::ObjectVisualModel& row) noexcept
{
    return row.kind == nw::ObjectVisualModelKind::creature_attachment
        && row.part == nw::ObjectVisualCreatureAttachmentPart::wing;
}

std::string_view visual_creature_attachment_name(const nw::ObjectVisualModel& row) noexcept
{
    if (row.part == nw::ObjectVisualCreatureAttachmentPart::wing) {
        return "wing";
    }
    if (row.part == nw::ObjectVisualCreatureAttachmentPart::tail) {
        return "tail";
    }
    return "attachment";
}

std::string anchor_name_for_equipped_item(nw::EquipIndex slot)
{
    switch (slot) {
    case nw::EquipIndex::head:
        return "head_g";
    case nw::EquipIndex::righthand:
        return "rhand";
    case nw::EquipIndex::lefthand:
        return "lhand";
    default:
        return {};
    }
}

bool prepare_creature_models(std::span<const CreatureModelSelection> input,
    std::span<CreatureModelBinding> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size() || input.size() > 4096) {
        error = "Creature model batch capacity mismatch or limit exceeded";
        return false;
    }
    try {
        std::vector<CreatureModelDisplay> displays(input.size());
        if (!kernel::runtime().profile_creature_models(input, displays, error)) { return false; }
        std::vector<CreatureModelBinding> staged(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            auto& binding = staged[i];
            binding.selection = input[i];
            binding.display = std::move(displays[i]);
            if (!binding.display.valid()) {
                error = binding.display.error;
                return false;
            }
            for (const auto& candidate : binding.display.models) {
                if (kernel::resman().contains({Resref{candidate}, ResourceType::mdl})) {
                    binding.model = candidate;
                    break;
                }
            }
            if (binding.model.empty()) {
                error = fmt::format("No creature root model available for appearance {}", input[i].appearance);
                return false;
            }
        }
        std::move(staged.begin(), staged.end(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

NwnWingAttachmentVisualPolicy resolve_nwn_wing_attachment_visual_policy(
    nw::Appearance appearance_id,
    uint32_t wing_row)
{
    constexpr uint32_t any_appearance_row = std::numeric_limits<uint32_t>::max();
    struct PolicyRow {
        uint32_t appearance_row;
        uint32_t wing_row;
        NwnWingAttachmentVisualPolicyReason reason;
    };

    constexpr std::array policy_rows = {
        PolicyRow{
            .appearance_row = any_appearance_row,
            .wing_row = 1u,
            .reason = NwnWingAttachmentVisualPolicyReason::strip_non_render_meshes,
        },
    };

    if (wing_row == 0) {
        return {};
    }

    const uint32_t appearance_row = appearance_id == nw::Appearance::invalid()
        ? any_appearance_row
        : static_cast<uint32_t>(appearance_id.idx());
    for (const auto& row : policy_rows) {
        if (row.wing_row != wing_row) {
            continue;
        }
        if (row.appearance_row != any_appearance_row && row.appearance_row != appearance_row) {
            continue;
        }
        return {
            .strip_non_render_meshes = row.reason == NwnWingAttachmentVisualPolicyReason::strip_non_render_meshes,
            .reason = row.reason,
        };
    }
    return {};
}

size_t count_nwn_wing_attachment_visual_policy_stripped_meshes(
    const nw::model::Mdl& mdl,
    NwnWingAttachmentVisualPolicy policy)
{
    if (!policy.strip_non_render_meshes) {
        return 0;
    }

    size_t stripped_mesh_count = 0;
    for (const auto& node : mdl.model.nodes) {
        if (!node || !(node->type & nw::model::NodeFlags::mesh) || (node->type & nw::model::NodeFlags::skin)) {
            continue;
        }
        const auto* source_mesh = dynamic_cast<const nw::model::TrimeshNode*>(node.get());
        if (source_mesh && !source_mesh->render) {
            ++stripped_mesh_count;
        }
    }
    return stripped_mesh_count;
}

} // namespace nw::render::viewer
