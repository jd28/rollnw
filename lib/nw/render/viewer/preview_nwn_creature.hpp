#pragma once

#include <nw/formats/Plt.hpp>
#include <nw/objects/Equips.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectDisplay.hpp>
#include <nw/resources/assets.hpp>
#include <nw/rules/attributes.hpp>
#include <nw/rules/items.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace nw {
struct Creature;
struct Item;
}

namespace nw::model {
class Mdl;
}

namespace nw::render::nwn {
struct ModelInstance;
}

namespace nw::render::viewer {

enum class NwnWingAttachmentVisualPolicyReason : uint8_t {
    default_visible,
    strip_non_render_meshes,
};

struct NwnWingAttachmentVisualPolicy {
    bool strip_non_render_meshes = false;
    NwnWingAttachmentVisualPolicyReason reason = NwnWingAttachmentVisualPolicyReason::default_visible;
};

constexpr std::array<nw::EquipIndex, 3> kPreviewAttachedEquipmentSlots{
    nw::EquipIndex::righthand,
    nw::EquipIndex::lefthand,
    nw::EquipIndex::head,
};

nw::Item* equipped_item(const nw::Equips& equips, nw::EquipIndex slot);
nw::Appearance visual_appearance(const nw::ObjectVisualState* visual) noexcept;
uint8_t visual_body_variant(const nw::ObjectVisualState* visual) noexcept;
nw::PltColors visual_base_plt_colors(const nw::ObjectVisualState* visual) noexcept;
bool visual_row_matches_slot(const nw::ObjectVisualModel& row, nw::EquipIndex slot, int32_t kind) noexcept;
nw::PltColors visual_row_plt_colors(const nw::ObjectVisualModel& row, nw::PltColors colors = {}) noexcept;
bool visual_row_is_humanoid_body_part(const nw::ObjectVisualModel& row) noexcept;
bool visual_row_requests_model_part(const nw::ObjectVisualModel& row) noexcept;
std::string visual_row_body_part_name(const nw::ObjectVisualModel& row);
bool visual_row_is_creature_attachment(const nw::ObjectVisualModel& row) noexcept;
bool visual_row_is_creature_wing_attachment(const nw::ObjectVisualModel& row) noexcept;
std::string_view visual_creature_attachment_name(const nw::ObjectVisualModel& row) noexcept;

std::string anchor_name_for_equipped_item(nw::EquipIndex slot);

// Local synchronous adapter. Network callers pass pre-acquired bindings to the
// scene builder instead. Both paths consume the same selected-profile recipe.
bool prepare_creature_models(std::span<const CreatureModelSelection> input,
    std::span<CreatureModelBinding> output, std::string& error);

NwnWingAttachmentVisualPolicy resolve_nwn_wing_attachment_visual_policy(
    nw::Appearance appearance_id,
    uint32_t wing_row);

size_t count_nwn_wing_attachment_visual_policy_stripped_meshes(const nw::model::Mdl& mdl, NwnWingAttachmentVisualPolicy policy);

} // namespace nw::render::viewer
