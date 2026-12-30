#include "preview_scene.hpp"
#include "preview_scene_internal.hpp"

#include "preview_model_animation.hpp"
#include "preview_nwn_creature.hpp"
#include "preview_object.hpp"
#include "scene_debug.hpp"
#include "scene_lights.hpp"
#include "tile_light.hpp"

#include <nw/model/Mdl.hpp>
#include <nw/render/model_instance_animation.hpp>
#include <nw/render/model_instance_attachment.hpp>
#include <nw/render/particle_json.hpp>

#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/ModelCache.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/kernel/TilesetRegistry.hpp>
#include <nw/kernel/TwoDACache.hpp>
#include <nw/log.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaTransforms.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectDisplay.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/resources/assets.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/BatchWorkerPool.hpp>
#include <nw/util/error_context.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/string.hpp>

#include <absl/container/flat_hash_map.h>

#include <algorithm>
#include <cctype>
#include <fmt/format.h>

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>
#include <iterator>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>

namespace nw::render::viewer {

namespace {

constexpr std::string_view k_sound_area_marker_model = "gi_sound_area";
constexpr std::string_view k_sound_position_marker_model = "gi_sound_pos";
constexpr std::string_view k_sound_random_position_marker_model = "gi_sound_rndm";
constexpr std::string_view k_store_toolset_marker_model = "gi_store";

std::string_view sound_toolset_marker_model(
    const nw::ObjectSoundDisplay& visual) noexcept
{
    if (!visual.positional) {
        return k_sound_area_marker_model;
    }
    return visual.random_position
        ? k_sound_random_position_marker_model
        : k_sound_position_marker_model;
}

} // namespace

namespace {

using namespace std::string_view_literals;

struct RenderModelPreviewLoad {
    std::unique_ptr<nw::render::RenderModel> model;
    std::vector<PreviewLoadEvent> events;
    uint32_t static_deformer_count = 0;
};

RenderModelPreviewLoad load_nwn_render_model_preview(
    PreviewRenderResources& resources, std::string_view source);
RenderModelPreviewLoad load_nwn_resource_model_preview(
    PreviewRenderResources& resources, std::string_view resref);

} // namespace

static void resolve_preview_equipment(nw::Creature& creature, const std::filesystem::path& path)
{
    const auto path_text = path.string();
    ERRARE("[viewer] resolving dynamic creature equipment for '{}'", std::string_view{path_text});

    std::array<nw::Resref, 18> requested{};
    for (size_t i = 0; i < creature.equipment.equips.size(); ++i) {
        const auto& equip = creature.equipment.equips[i];
        if (equip.is<nw::Resref>() && equip.as<nw::Resref>().length()) {
            requested[i] = equip.as<nw::Resref>();
        }
    }

    if (!creature.equipment.instantiate()) {
        LOG_F(WARNING, "Dynamic creature preview '{}': failed to instantiate equipment", path.string());
        log_preview_warning_context();
    }

    for (size_t i = 0; i < requested.size(); ++i) {
        if (!requested[i].length()) {
            continue;
        }
        const auto slot = static_cast<nw::EquipIndex>(i);
        if (!equipped_item(creature.equipment, slot)) {
            ERRARE("[viewer] resolving equipment slot '{}' requested '{}.uti'",
                nw::equip_index_to_string(slot),
                requested[i].view());
            LOG_F(WARNING, "Dynamic creature preview '{}': missing equipped item '{}.uti' for slot '{}'",
                path.string(),
                requested[i],
                nw::equip_index_to_string(slot));
            log_preview_warning_context();
        }
    }
}

struct PreviewObjectDeleter {
    void operator()(nw::ObjectBase* object) const noexcept
    {
        if (object) {
            nw::kernel::objects().destroy(object->handle());
        }
    }
};

template <typename T>
using PreviewObjectPtr = std::unique_ptr<T, PreviewObjectDeleter>;

using PreviewCreatureObject = PreviewObjectPtr<nw::Creature>;

template <typename T, typename Load>
static PreviewObjectPtr<T> load_managed_preview_object(const std::filesystem::path& path, Load load)
{
    PreviewObjectPtr<T> result{nw::kernel::objects().make<T>()};
    if (!result || !load(path, *result)) {
        return {};
    }
    return result;
}

static glm::uvec4 render_model_plt_color_row(const nw::PltColors& colors, size_t begin) noexcept
{
    return glm::uvec4{
        begin + 0u < colors.data.size() ? colors.data[begin + 0u] : 0u,
        begin + 1u < colors.data.size() ? colors.data[begin + 1u] : 0u,
        begin + 2u < colors.data.size() ? colors.data[begin + 2u] : 0u,
        begin + 3u < colors.data.size() ? colors.data[begin + 3u] : 0u,
    };
}

static void set_render_model_material_plt_colors(nw::render::Material& material, const nw::PltColors& colors) noexcept
{
    material.plt_enabled = true;
    material.plt_colors0 = render_model_plt_color_row(colors, 0u);
    material.plt_colors1 = render_model_plt_color_row(colors, 4u);
    material.plt_colors2 = glm::uvec2{render_model_plt_color_row(colors, 8u)};
}

// Load-time source indices survive skipped rows and repeated model resources.
// References below borrow existing visual arrays only while building the recipe.
static uint32_t palette_visual_row_index(const nw::ObjectVisualState& visual,
    const nw::ObjectVisualModel& row)
{
    const auto index = static_cast<size_t>(&row - visual.models.data());
    return index < PreviewScene::palette_row_base
        ? static_cast<uint32_t>(index)
        : PreviewScene::palette_row_unavailable;
}

static void record_model_palette_row(PreviewScene& scene, uint32_t model_index, uint32_t visual_index)
{
    if (model_index >= scene.static_models.size()) { return; }
    scene.model_palette_rows.resize(scene.static_models.size(), PreviewScene::palette_row_unavailable);
    scene.model_palette_rows[model_index] = visual_index;
}

void capture_object_palettes(PreviewScene& scene)
{
    scene.palette_resource_generation = 0;
    if (scene.is_area || scene.model_palette_rows.size() != scene.static_models.size()
        || (scene.root_object.type != nw::ObjectType::item && scene.root_object.type != nw::ObjectType::creature)) {
        return;
    }
    if (const auto* visual = nw::kernel::objects().components().find_visual(scene.root_object)) {
        scene.palette_visual = *visual;
        scene.palette_resource_generation = nw::kernel::resman().generation();
    }
}

static bool apply_render_model_plt_material_overrides(PreviewScene& scene, uint32_t model_index,
    const nw::PltColors& colors)
{
    if (model_index >= scene.static_models.size()
        || model_index >= scene.static_model_instance_handles.size()
        || !scene.static_models[model_index]) {
        return false;
    }

    auto* instance = scene.model_instances.get(scene.static_model_instance_handles[model_index]);
    if (!instance) {
        return false;
    }

    const auto& model = *scene.static_models[model_index];
    instance->material_override_handles.resize(model.materials.size());

    bool applied = false;
    for (size_t material_index = 0; material_index < model.materials.size(); ++material_index) {
        const auto& material = model.materials[material_index];
        if (!material.albedo_uses_plt
            || material.material_uses_fallback
            || !nw::gfx::bindless_texture_index_valid(material.albedo_index)) {
            continue;
        }

        auto override_material = material;
        set_render_model_material_plt_colors(override_material, colors);
        auto& handle = instance->material_override_handles[material_index];
        if (scene.material_overrides.valid(handle)) {
            scene.material_overrides.destroy(handle);
        }
        handle = scene.material_overrides.create(nw::render::ModelMaterialOverride{
            .material = std::move(override_material),
        });
        applied = true;
    }

    return applied;
}

static bool same_visual_model_geometry(const nw::ObjectVisualModel& a, const nw::ObjectVisualModel& b)
{
    return a.model == b.model && a.plt_texture == b.plt_texture
        && a.attach_to == b.attach_to && a.attach_from == b.attach_from
        && a.kind == b.kind && a.slot == b.slot && a.part == b.part
        && a.source_part == b.source_part && a.model_part == b.model_part && a.flags == b.flags;
}

bool refresh_object_palettes(PreviewScene& scene, const nw::ObjectVisualState& visual,
    uint64_t resource_generation)
{
    const auto& previous = scene.palette_visual;
    if (scene.is_area || (visual.owner.type != nw::ObjectType::creature && visual.owner.type != nw::ObjectType::item)
        || scene.palette_resource_generation == 0
        || scene.palette_resource_generation != resource_generation
        || scene.root_object != visual.owner || previous.owner != visual.owner
        || previous.appearance != visual.appearance || previous.body_variant != visual.body_variant
        || previous.hold_animation != visual.hold_animation
        || visual.models.size() >= PreviewScene::palette_row_base
        || previous.models.size() != visual.models.size() || previous.lights.size() != visual.lights.size()
        || scene.static_models.size() != scene.model_palette_rows.size()
        || scene.static_models.size() != scene.static_model_instance_handles.size()
        || !nw::object_visual_plt_color_mask_valid(visual.base_plt_color_mask)) {
        return false;
    }
    for (size_t index = 0; index < visual.models.size(); ++index) {
        if (!same_visual_model_geometry(previous.models[index], visual.models[index])
            || !nw::object_visual_plt_color_mask_valid(visual.models[index].plt_color_mask)) { return false; }
    }
    for (size_t index = 0; index < visual.lights.size(); ++index) {
        if (previous.lights[index].light_offset != visual.lights[index].light_offset
            || previous.lights[index].light_color != visual.lights[index].light_color) { return false; }
    }

    // Validate every destination before publishing any colors. A missing model
    // row or stale override requests reconstruction; the batch is never partial.
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        const auto row = scene.model_palette_rows[model_index];
        const auto* instance = scene.static_model_instance(model_index);
        const auto& model = scene.static_models[model_index];
        if (!instance || !model || (row != PreviewScene::palette_row_base && row >= visual.models.size())) {
            return false;
        }
        for (size_t material_index = 0; material_index < model->materials.size(); ++material_index) {
            const auto& material = model->materials[material_index];
            if (!material.albedo_uses_plt || material.material_uses_fallback
                || !nw::gfx::bindless_texture_index_valid(material.albedo_index)) { continue; }
            if (material_index >= instance->material_override_handles.size()
                || !scene.material_overrides.valid(instance->material_override_handles[material_index])) { return false; }
        }
    }

    const auto base_colors = visual_base_plt_colors(&visual);
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        const auto row = scene.model_palette_rows[model_index];
        const auto colors = row == PreviewScene::palette_row_base
            ? base_colors
            : visual_row_plt_colors(visual.models[row], base_colors);
        auto* instance = scene.static_model_instance(model_index);
        CHECK_F(instance != nullptr, "Palette instance invalidated during synchronous update");
        const auto& model = *scene.static_models[model_index];
        for (size_t material_index = 0; material_index < model.materials.size(); ++material_index) {
            const auto& material = model.materials[material_index];
            if (!material.albedo_uses_plt || material.material_uses_fallback
                || !nw::gfx::bindless_texture_index_valid(material.albedo_index)) { continue; }
            auto* override = scene.material_overrides.get(instance->material_override_handles[material_index]);
            CHECK_F(override != nullptr, "Palette override invalidated during synchronous update");
            set_render_model_material_plt_colors(override->material, colors);
        }
    }
    return true;
}

static bool add_render_model_humanoid_body_rows(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    const nw::ObjectVisualState* visual,
    const nw::PltColors& creature_colors,
    nw::ObjectVisualRenderMode render_mode,
    std::string_view origin,
    std::vector<PreviewLoadEvent>* load_events)
{
    auto warn = [&](std::string message) {
        LOG_F(WARNING, "{}", message);
        log_preview_warning_context();
        if (load_events) {
            add_preview_load_event(*load_events,
                PreviewLoadEventSeverity::warning,
                "nwn_render_model_humanoid_body",
                std::move(message));
        }
    };

    if (!visual || scene.static_models.empty() || !scene.static_models.front()) {
        warn(fmt::format("{}: humanoid body rows have no RenderModel base rig", origin));
        return false;
    }

    bool found_row = false;
    bool loaded_any = false;
    for (const auto& row : visual->models) {
        if (!visual_row_visible_for_mode(row, render_mode)
            || !visual_row_is_humanoid_body_part(row)) {
            continue;
        }
        found_row = true;

        const auto part_name = visual_row_body_part_name(row);
        if (row.model.empty()) {
            if (visual_row_requests_model_part(row)) {
                warn(fmt::format(
                    "{}: humanoid body part '{}' model part {} was not found",
                    origin,
                    part_name,
                    row.model_part));
            }
            continue;
        }

        const bool attached = !row.attach_to.empty();
        if (attached
            && scene.static_models.front()->socket_index(row.attach_to.view())
                == nw::render::kInvalidModelNodeIndex) {
            warn(fmt::format(
                "{}: humanoid body part '{}' model '{}' missing base-rig socket '{}'",
                origin,
                part_name,
                row.model,
                row.attach_to));
            continue;
        }

        ERRARE("[viewer] resolving RenderModel creature body part '{}' model '{}'",
            std::string_view{part_name},
            row.model.view());
        auto load = load_nwn_resource_model_preview(resources, row.model.view());
        if (load_events) {
            append_preview_load_events(*load_events, load.events);
        }
        if (!load.model) {
            warn(fmt::format(
                "{}: humanoid body part '{}' model '{}' failed to load through RenderModel",
                origin,
                part_name,
                row.model));
            continue;
        }

        if (scene.static_models.size() >= nw::render::kInvalidModelInstanceIndex) {
            warn(fmt::format(
                "{}: humanoid body part '{}' exceeded the RenderModel instance limit",
                origin,
                part_name));
            continue;
        }
        const uint32_t model_index = static_cast<uint32_t>(scene.static_models.size());
        if (attached) {
            if (scene.model_attachments.size() >= kInvalidSceneModelAttachmentBindingIndex) {
                warn(fmt::format(
                    "{}: humanoid body part '{}' exceeded the attachment record limit",
                    origin,
                    part_name));
                continue;
            }
            scene.add_attached(std::move(load.model), 0u, row.attach_to.view());
            if (auto* instance = scene.static_model_instance(model_index)) {
                instance->scene_animation_enabled = false;
                instance->animation.enabled = false;
            }
        } else {
            scene.add(std::move(load.model));
        }
        if (model_index >= scene.static_models.size()) {
            warn(fmt::format(
                "{}: humanoid body part '{}' could not allocate a RenderModel instance",
                origin,
                part_name));
            continue;
        }

        apply_render_model_plt_material_overrides(
            scene, model_index, visual_row_plt_colors(row, creature_colors));
        record_model_palette_row(scene, model_index, palette_visual_row_index(*visual, row));
        loaded_any = true;
    }

    if (!found_row) {
        warn(fmt::format("{}: humanoid produced no body visual rows", origin));
    }
    return loaded_any;
}

static bool add_render_model_equipped_visual_models(PreviewScene& scene,
    PreviewRenderResources& resources,
    const nw::ObjectVisualState* visual,
    std::string_view origin,
    nw::EquipIndex slot,
    uint32_t owner_model_index,
    float local_scale,
    nw::ObjectVisualRenderMode render_mode,
    std::vector<PreviewLoadEvent>* load_events, const nw::PltColors* creature_colors = nullptr)
{
    const auto slot_name = nw::equip_index_to_string(slot);
    ERRARE("[viewer] loading RenderModel equipped visual rows for '{}' in slot '{}'",
        origin,
        slot_name);

    auto skip_with_warning = [&](std::string message) {
        LOG_F(WARNING, "{}", message);
        log_preview_warning_context();
        if (load_events) {
            add_preview_load_event(*load_events,
                PreviewLoadEventSeverity::warning,
                "nwn_render_model_creature_items",
                std::move(message));
        }
        return false;
    };

    const auto anchor = anchor_name_for_equipped_item(slot);
    if (!visual
        || anchor.empty()
        || owner_model_index >= scene.static_models.size()
        || owner_model_index >= scene.static_model_instance_handles.size()) {
        return skip_with_warning(fmt::format(
            "RenderModel creature '{}' slot '{}' has no attachment anchor/context",
            origin,
            slot_name));
    }

    auto owner_model = [&]() -> const nw::render::RenderModel* {
        if (owner_model_index >= scene.static_models.size()) {
            return nullptr;
        }
        return scene.static_models[owner_model_index].get();
    };

    const auto* initial_owner = owner_model();
    if (!initial_owner || initial_owner->socket_index(anchor) == nw::render::kInvalidModelNodeIndex) {
        return skip_with_warning(fmt::format(
            "RenderModel creature '{}' slot '{}' missing owner socket '{}'",
            origin,
            slot_name,
            anchor));
    }

    bool resolved_part = false;
    bool added = false;
    for (const auto& row : visual->models) {
        if (!visual_row_visible_for_mode(row, render_mode)
            || !visual_row_matches_slot(row, slot, nw::ObjectVisualModelKind::item_model)
            || row.model.empty()) {
            continue;
        }
        resolved_part = true;
        const auto model_resref = row.model;
        const std::string attachment_anchor = row.attach_to.empty() ? anchor : row.attach_to.string();
        const std::string attachment_source = row.attach_from.empty() ? std::string{} : row.attach_from.string();

        ERRARE("[viewer] resolving RenderModel equipped item model '{}'", model_resref);
        if (!nw::kernel::resman().contains({model_resref, nw::ResourceType::mdl})) {
            skip_with_warning(fmt::format(
                "RenderModel creature equipped model '{}' was not found for slot '{}' in '{}'",
                model_resref,
                slot_name,
                origin));
            continue;
        }
        const auto* owner = owner_model();
        if (!owner || owner->socket_index(attachment_anchor) == nw::render::kInvalidModelNodeIndex) {
            skip_with_warning(fmt::format(
                "RenderModel creature '{}' slot '{}' missing owner socket '{}'",
                origin,
                slot_name,
                attachment_anchor));
            continue;
        }

        auto load = load_nwn_resource_model_preview(resources, model_resref.view());
        if (load_events) {
            append_preview_load_events(*load_events, load.events);
        }
        if (!load.model) {
            skip_with_warning(fmt::format(
                "RenderModel creature equipped model '{}' failed to load for slot '{}' in '{}'",
                model_resref,
                slot_name,
                origin));
            continue;
        }
        if (!attachment_source.empty()
            && load.model->socket_index(attachment_source) == nw::render::kInvalidModelNodeIndex) {
            skip_with_warning(fmt::format(
                "RenderModel creature equipped model '{}' in slot '{}' missing child socket '{}'",
                model_resref,
                slot_name,
                attachment_source));
            continue;
        }

        LOG_F(INFO, "dynamic RenderModel creature equipped {} -> {}",
            nw::equip_index_to_string(slot), model_resref);
        const uint32_t child_model_index = static_cast<uint32_t>(scene.static_models.size());
        scene.add_attached(std::move(load.model), owner_model_index, attachment_anchor, attachment_source, local_scale);
        if (child_model_index < scene.static_models.size()) {
            if (auto* instance = scene.static_model_instance(child_model_index)) {
                instance->scene_animation_enabled = false;
                instance->animation.enabled = false;
            }
            auto item_plt = creature_colors ? visual_row_plt_colors(row, *creature_colors) : visual_row_plt_colors(row);
            apply_render_model_plt_material_overrides(scene, child_model_index, item_plt);
            record_model_palette_row(scene, child_model_index, palette_visual_row_index(*visual, row));
            if (slot == EquipIndex::righthand) {
                scene.static_area_model_info[owner_model_index].main_hand_occupied = true;
                scene.static_area_model_info[child_model_index].main_hand_item = true;
            } else if (slot == EquipIndex::lefthand) {
                scene.static_area_model_info[child_model_index].off_hand_item = true;
            }
        }
        added = true;
    }

    if (!added && !resolved_part) {
        return skip_with_warning(fmt::format(
            "RenderModel creature '{}' slot '{}' produced no attachable models",
            origin,
            slot_name));
    }

    return added;
}

static bool add_render_model_cloak_visual_model(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    const nw::ObjectVisualState* visual,
    const nw::PltColors& creature_colors,
    nw::ObjectVisualRenderMode render_mode,
    std::string_view origin,
    std::vector<PreviewLoadEvent>* load_events)
{
    auto warn = [&](std::string message) {
        LOG_F(WARNING, "{}", message);
        log_preview_warning_context();
        if (load_events) {
            add_preview_load_event(*load_events,
                PreviewLoadEventSeverity::warning,
                "nwn_render_model_creature_cloak",
                std::move(message));
        }
        return false;
    };

    if (!visual) {
        return warn(fmt::format(
            "{}: cloak has no creature visual rows", origin));
    }

    for (const auto& row : visual->models) {
        if (!visual_row_visible_for_mode(row, render_mode)
            || !visual_row_matches_slot(
                row, nw::EquipIndex::cloak, nw::ObjectVisualModelKind::creature_model_part)) {
            continue;
        }
        if (row.model.empty()) {
            return warn(fmt::format(
                "{}: cloak model part {} has no resolved model",
                origin,
                row.source_part));
        }

        ERRARE("[viewer] resolving RenderModel creature cloak model '{}'", row.model.view());
        auto load = load_nwn_resource_model_preview(resources, row.model.view());
        if (load_events) {
            append_preview_load_events(*load_events, load.events);
        }
        if (!load.model) {
            return warn(fmt::format(
                "{}: cloak model '{}' failed to load through RenderModel",
                origin,
                row.model));
        }

        if (scene.static_models.size() >= nw::render::kInvalidModelInstanceIndex) {
            return warn(fmt::format(
                "{}: cloak exceeded the RenderModel instance limit", origin));
        }
        const uint32_t model_index = static_cast<uint32_t>(scene.static_models.size());
        scene.add(std::move(load.model));
        if (model_index >= scene.static_models.size()) {
            return warn(fmt::format(
                "{}: cloak could not allocate a RenderModel instance", origin));
        }
        apply_render_model_plt_material_overrides(
            scene, model_index, visual_row_plt_colors(row, creature_colors));
        record_model_palette_row(scene, model_index, palette_visual_row_index(*visual, row));
        return true;
    }

    return warn(fmt::format(
        "{}: cloak produced no visible cloak model rows", origin));
}

static bool add_render_model_creature_attachment(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    const nw::ObjectVisualModel& row,
    float local_scale,
    const nw::PltColors& plt_colors,
    std::string_view origin,
    std::vector<PreviewLoadEvent>* load_events)
{
    const auto attachment_name = visual_creature_attachment_name(row);
    auto skip_with_warning = [&](std::string message) {
        LOG_F(WARNING, "{}", message);
        log_preview_warning_context();
        if (load_events) {
            add_preview_load_event(*load_events,
                PreviewLoadEventSeverity::warning,
                "nwn_render_model_creature_addons",
                std::move(message));
        }
        return false;
    };

    if (row.model.empty()) {
        return skip_with_warning(fmt::format(
            "{}: attachment '{}' row {} did not resolve to a model",
            origin,
            attachment_name,
            row.source_part));
    }
    if (scene.static_models.empty() || !scene.static_models.front()) {
        return skip_with_warning(fmt::format(
            "{}: attachment '{}' row {} has no RenderModel owner", origin, attachment_name, row.source_part));
    }

    const std::string owner_socket = row.attach_to.empty() ? std::string{} : row.attach_to.string();
    std::string source_socket = row.attach_from.empty() ? std::string{} : row.attach_from.string();
    if (owner_socket.empty()
        || scene.static_models.front()->socket_index(owner_socket) == nw::render::kInvalidModelNodeIndex) {
        return skip_with_warning(fmt::format(
            "{}: attachment '{}' row {} model '{}' missing owner socket '{}'",
            origin,
            attachment_name,
            row.source_part,
            row.model,
            owner_socket));
    }

    ERRARE("[viewer] resolving RenderModel creature attachment model '{}'", row.model.view());
    auto load = load_nwn_resource_model_preview(resources, row.model.view());
    if (load_events) {
        append_preview_load_events(*load_events, load.events);
    }
    if (!load.model) {
        return skip_with_warning(fmt::format(
            "{}: attachment '{}' row {} model '{}' failed to load through RenderModel",
            origin,
            attachment_name,
            row.source_part,
            row.model));
    }
    if (!source_socket.empty()
        && load.model->socket_index(source_socket) == nw::render::kInvalidModelNodeIndex) {
        if (load_events) {
            add_preview_load_event(*load_events,
                PreviewLoadEventSeverity::info,
                "nwn_render_model_creature_attachment_root",
                fmt::format(
                    "{}: attachment '{}' row {} model '{}' has no child socket '{}'; using model root",
                    origin,
                    attachment_name,
                    row.source_part,
                    row.model,
                    source_socket));
        }
        source_socket.clear();
    }

    LOG_F(INFO, "dynamic RenderModel creature attachment {} row {} -> {}", attachment_name, row.source_part, row.model);
    const uint32_t child_model_index = static_cast<uint32_t>(scene.static_models.size());
    scene.add_attached(std::move(load.model), 0u, owner_socket, source_socket, local_scale);
    if (child_model_index < scene.static_models.size()) {
        apply_render_model_plt_material_overrides(scene, child_model_index, plt_colors);
        record_model_palette_row(scene, child_model_index, PreviewScene::palette_row_base);
    }
    return true;
}

static bool preview_equipped_slot_visible(
    nw::EquipIndex slot,
    const CreatureModelDisplay& hand_item_policy) noexcept
{
    return (slot != nw::EquipIndex::righthand && slot != nw::EquipIndex::lefthand)
        || hand_item_policy.hand_item_visible;
}

static float preview_equipped_slot_scale(
    nw::EquipIndex slot,
    const CreatureModelDisplay& hand_item_policy,
    float helmet_scale) noexcept
{
    if (slot == nw::EquipIndex::head) {
        return helmet_scale;
    }
    if (slot == nw::EquipIndex::righthand || slot == nw::EquipIndex::lefthand) {
        return hand_item_policy.hand_item_scale;
    }
    return 1.0f;
}

bool add_dynamic_creature_scene_models(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    const nw::ObjectVisualState* visual,
    std::string_view origin,
    PreviewSceneLoadOptions options,
    std::vector<PreviewLoadEvent>* load_events,
    const CreatureModelBinding* prepared)
{
    const nw::PltColors plt_colors = visual_base_plt_colors(visual);
    const nw::Appearance appearance_id = visual_appearance(visual);
    CreatureModelBinding local;
    if (!prepared) {
        const CreatureModelSelection selection{*appearance_id, visual ? visual->body_variant : 0};
        std::string error;
        if (!prepare_creature_models(std::span{&selection, 1}, std::span{&local, 1}, error)) {
            LOG_F(WARNING, "Creature appearance {} did not resolve: {}", appearance_id.idx(), error);
            if (load_events) {
                add_preview_load_event(*load_events, PreviewLoadEventSeverity::warning, "creature", error);
            }
            return false;
        }
        prepared = &local;
    }
    const auto& model_ref = prepared->display;
    const float wing_tail_scale = model_ref.wing_tail_scale;
    const float helmet_scale = model_ref.helmet_scale;
    const auto& hand_item_policy = model_ref;

    if (model_ref.humanoid) {
        const auto& base_rig_resref = prepared->model;
        ERRARE("[viewer] resolving dynamic creature base rig '{}'", std::string_view{base_rig_resref});
        auto load = load_nwn_resource_model_preview(resources, base_rig_resref);
        if (load_events) {
            append_preview_load_events(*load_events, load.events);
        }
        if (!load.model) {
            const auto message = fmt::format(
                "{}: humanoid base rig '{}' failed to load through RenderModel",
                origin,
                base_rig_resref);
            LOG_F(WARNING, "{}", message);
            log_preview_warning_context();
            if (load_events) {
                add_preview_load_event(*load_events,
                    PreviewLoadEventSeverity::warning,
                    "nwn_render_model_humanoid_body",
                    message);
            }
            return false;
        }

        scene.add(std::move(load.model));
        auto* base_rig_instance = scene.static_model_instance(0);
        if (!base_rig_instance) {
            LOG_F(ERROR, "{}: humanoid base rig '{}' did not allocate a RenderModel instance", origin, base_rig_resref);
            log_preview_error_context();
            return false;
        }
        if (scene.static_models.front()->primitives.empty()) {
            base_rig_instance->visible = false;
            base_rig_instance->shadow = {};
        } else {
            apply_render_model_plt_material_overrides(scene, 0u, plt_colors);
        }

        record_model_palette_row(scene, 0u, PreviewScene::palette_row_base);
        if (!add_render_model_humanoid_body_rows(
                scene,
                resources,
                visual,
                plt_colors,
                options.visual_render_mode,
                origin,
                load_events)) {
            return false;
        }
    } else {
        ERRARE("[viewer] resolving creature model '{}'", std::string_view{prepared->model});
        auto load = load_nwn_resource_model_preview(resources, prepared->model);
        if (load_events) {
            append_preview_load_events(*load_events, load.events);
        }
        const uint32_t body_model_index = static_cast<uint32_t>(scene.static_models.size());
        scene.add(std::move(load.model));
        if (body_model_index < scene.static_models.size()) {
            apply_render_model_plt_material_overrides(scene, body_model_index, plt_colors);
            record_model_palette_row(scene, body_model_index, PreviewScene::palette_row_base);
        }
    }

    bool loaded_attachments = visual != nullptr;
    if (visual) {
        for (const auto& row : visual->models) {
            if (!visual_row_visible_for_mode(row, options.visual_render_mode)
                || !visual_row_is_creature_attachment(row)) {
                continue;
            }
            loaded_attachments = add_render_model_creature_attachment(
                                     scene, resources, row, wing_tail_scale, plt_colors, origin, load_events)
                && loaded_attachments;
        }
    }
    const auto has_visible_slot = [&](nw::EquipIndex slot, int32_t kind) {
        return visual && std::ranges::any_of(visual->models, [&](const auto& row) {
            return visual_row_visible_for_mode(row, options.visual_render_mode)
                && visual_row_matches_slot(row, slot, kind);
        });
    };
    bool loaded_equipped_models = true;
    for (const auto slot : kPreviewAttachedEquipmentSlots) {
        if (!has_visible_slot(slot, nw::ObjectVisualModelKind::item_model)
            || !preview_equipped_slot_visible(slot, hand_item_policy)) {
            continue;
        }
        loaded_equipped_models = add_render_model_equipped_visual_models(
                                     scene,
                                     resources,
                                     visual,
                                     origin,
                                     slot,
                                     0u,
                                     preview_equipped_slot_scale(slot, hand_item_policy, helmet_scale),
                                     options.visual_render_mode,
                                     load_events,
                                     &plt_colors)
            && loaded_equipped_models;
    }
    bool loaded_cloak_model = true;
    if (has_visible_slot(nw::EquipIndex::cloak, nw::ObjectVisualModelKind::creature_model_part)) {
        loaded_cloak_model = add_render_model_cloak_visual_model(
            scene,
            resources,
            visual,
            plt_colors,
            options.visual_render_mode,
            origin,
            load_events);
    }
    if (!loaded_attachments || !loaded_equipped_models || !loaded_cloak_model) {
        const auto message = fmt::format(
            "{}: RenderModel creature path skipped or failed some optional attachment or equipment rows",
            origin);
        LOG_F(WARNING, "{}", message);
        log_preview_warning_context();
        if (load_events) {
            add_preview_load_event(*load_events,
                PreviewLoadEventSeverity::warning,
                "nwn_render_model_creature_addons",
                message);
        }
    }
    if (scene.static_models.empty()) {
        LOG_F(ERROR, "Dynamic creature preview '{}' produced no renderable models", origin);
        log_preview_error_context();
        return false;
    }
    scene.static_area_model_info.front().body_variant = visual_body_variant(visual);
    return true;
}

static std::unique_ptr<PreviewScene> load_dynamic_creature_scene(
    PreviewRenderResources& resources, const std::filesystem::path& path, PreviewSceneLoadOptions options)
{
    const auto path_text = path.string();
    ERRARE("[viewer] loading dynamic creature preview '{}'", std::string_view{path_text});

    auto scene = std::make_unique<PreviewScene>();
    std::vector<PreviewLoadEvent> load_events;
    PreviewCreatureObject preview_creature;

    const nw::Resource resource = nw::Resource::from_path(path, false);
    if (resource.type == nw::ResourceType::bic) {
        auto* player = nw::kernel::objects().make<nw::Player>();
        preview_creature.reset(player);
        if (!player || !load_player_from_file(path, *player)) {
            return {};
        }
    } else {
        auto* creature = nw::kernel::objects().make<nw::Creature>();
        preview_creature.reset(creature);
        if (!creature || !load_creature_from_file(path, *creature)) {
            return {};
        }
    }

    resolve_preview_equipment(*preview_creature, path);
    if (!preview_creature->instantiate()) {
        LOG_F(ERROR, "Dynamic creature preview '{}' failed to instantiate", path.string());
        log_preview_error_context();
        return {};
    }

    if (!add_dynamic_creature_scene_models(*scene,
            resources,
            object_visual_state(*preview_creature),
            path_text,
            options,
            &load_events)) {
        return {};
    }
    append_scene_authored_model_lights(*scene);
    scene->rebuild_load_report(path_text, "dynamic_creature");
    append_scene_load_events(*scene, load_events);
    scene->root_object = preview_creature->handle();
    scene->active_object = scene->root_object;
    preview_creature.release();
    return scene;
}

bool add_item_visual_models(
    PreviewScene& scene, PreviewRenderResources& resources,
    const nw::ObjectVisualState* visual, std::string_view origin,
    ObjectVisualRenderMode render_mode)
{
    if (!visual) {
        LOG_F(ERROR, "Item preview '{}' has no visual state", origin);
        log_preview_error_context();
        return false;
    }

    const auto base_colors = visual_base_plt_colors(visual);
    for (const auto& row : visual->models) {
        if (!visual_row_visible_for_mode(row, render_mode)
            || row.kind != nw::ObjectVisualModelKind::item_model) {
            continue;
        }

        const auto resref = row.model.view();
        if (resref.empty()) {
            continue;
        }
        ERRARE("[viewer] resolving item preview model '{}'", resref);
        if (!nw::kernel::resman().contains({nw::Resref{resref}, nw::ResourceType::mdl})) {
            LOG_F(WARNING, "Item preview '{}' model '{}' was not found",
                origin,
                resref);
            log_preview_warning_context();
            continue;
        }
        auto load = load_nwn_resource_model_preview(resources, resref);
        append_preview_load_events(scene.source_load_events, load.events);
        if (!load.model) {
            LOG_F(WARNING, "Item preview '{}' model '{}' failed to load",
                origin,
                resref);
            log_preview_warning_context();
            continue;
        }
        const uint32_t model_index = static_cast<uint32_t>(scene.static_models.size());
        scene.add(std::move(load.model));
        if (model_index < scene.static_models.size()) {
            apply_render_model_plt_material_overrides(scene, model_index, visual_row_plt_colors(row, base_colors));
            record_model_palette_row(scene, model_index, palette_visual_row_index(*visual, row));
        }
    }

    return true;
}

static bool add_item_scene_models(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    nw::Item& item,
    std::string_view origin,
    bool use_default_fallback)
{
    if (!update_standalone_item_visual(item, use_default_fallback, origin)) {
        LOG_F(ERROR, "Item preview '{}' failed to produce visual rows", origin);
        log_preview_error_context();
        return false;
    }

    return add_item_visual_models(scene, resources, object_visual_state(item), origin);
}

static std::unique_ptr<PreviewScene> load_item_scene(PreviewRenderResources& resources, const std::filesystem::path& path)
{
    const auto path_text = path.string();
    ERRARE("[viewer] loading item preview '{}'", std::string_view{path_text});

    auto item = load_managed_preview_object<nw::Item>(path, load_item_from_file);
    if (!item) {
        return {};
    }

    if (!item->instantiate()) {
        LOG_F(ERROR, "Item preview '{}' failed to instantiate", path.string());
        log_preview_error_context();
        return {};
    }

    auto scene = std::make_unique<PreviewScene>();
    if (!add_item_scene_models(*scene, resources, *item, path_text, true)) {
        return {};
    }
    const bool has_renderable_model = !scene->static_models.empty();
    if (!has_renderable_model) {
        LOG_F(WARNING, "Item preview '{}' produced no renderable models", path.string());
        log_preview_warning_context();
    }
    append_scene_authored_model_lights(*scene);
    scene->rebuild_load_report(path_text, "item");
    if (!has_renderable_model) {
        scene->load_report.events.push_back({
            .severity = PreviewLoadEventSeverity::warning,
            .category = "item_model",
            .message = "The live Item has no renderable preview model",
        });
    }
    scene->root_object = item->handle();
    scene->active_object = scene->root_object;
    item.release();
    capture_object_palettes(*scene);
    return scene;
}

std::unique_ptr<PreviewScene> load_blueprint_model_scene(PreviewRenderResources& resources,
    std::string_view origin,
    std::string_view preview_type,
    std::string_view lookup_context,
    std::string_view model_resref,
    bool include_authored_lights)
{
    ERRARE("[viewer] loading {} preview '{}' {}",
        preview_type,
        origin,
        lookup_context);

    if (model_resref.empty()) {
        LOG_F(ERROR, "{} preview '{}' {} has no model",
            preview_type, origin, lookup_context);
        log_preview_error_context();
        return {};
    }

    if (!nw::kernel::resman().contains({nw::Resref{model_resref}, nw::ResourceType::mdl})) {
        LOG_F(ERROR, "{} preview '{}' model '{}' for {} was not found",
            preview_type, origin, model_resref, lookup_context);
        log_preview_error_context();
        return {};
    }

    auto scene = std::make_unique<PreviewScene>();
    ERRARE("[viewer] resolving {} preview model '{}'", preview_type, model_resref);
    auto load = load_nwn_resource_model_preview(resources, model_resref);
    append_preview_load_events(scene->source_load_events, load.events);
    scene->add(std::move(load.model));
    if (scene->static_models.empty()) {
        LOG_F(ERROR, "{} preview '{}' failed to load model '{}' for {}",
            preview_type, origin, model_resref, lookup_context);
        log_preview_error_context();
        return {};
    }
    if (include_authored_lights) {
        append_scene_authored_model_lights(*scene);
    }
    scene->rebuild_load_report(origin, preview_type);
    return scene;
}

static std::unique_ptr<nw::render::RenderModel> load_area_object_model(
    PreviewRenderResources& resources,
    std::string_view model_resref,
    std::string_view origin)
{
    if (model_resref.empty()) {
        return {};
    }

    auto load = load_nwn_resource_model_preview(resources, model_resref);
    if (!load.model) {
        LOG_F(WARNING, "Failed to load area object model '{}' for {}", model_resref, origin);
        return {};
    }
    return std::move(load.model);
}

std::shared_ptr<nw::render::RenderModel> load_area_static_model(
    AreaStaticModelCache& cache,
    PreviewRenderResources& resources,
    std::string_view model_resref,
    std::string_view origin)
{
    if (model_resref.empty()) {
        return {};
    }

    const nw::Resref key{model_resref};
    const auto cached = cache.models.find(key);
    if (cached != cache.models.end()) {
        ++cache.local_hit_count;
        return cached->second;
    }

    ++cache.request_count;
    auto shared_model = resources.find_area_static_model(key);
    if (shared_model) {
        ++cache.retained_hit_count;
    } else {
        ++cache.import_count;
        auto model = load_area_object_model(resources, model_resref, origin);
        shared_model = std::shared_ptr<nw::render::RenderModel>{std::move(model)};
        resources.store_area_static_model(key, shared_model);
    }
    if (!shared_model) {
        ++cache.failure_count;
    }
    cache.models.emplace(key, shared_model);
    return shared_model;
}

uint32_t add_placed_render_model(
    PreviewScene& scene,
    std::shared_ptr<nw::render::RenderModel> model,
    const glm::mat4& placement)
{
    if (!model || scene.static_models.size() >= nw::render::kInvalidModelInstanceIndex) {
        return nw::render::kInvalidModelInstanceIndex;
    }

    const uint32_t model_index = static_cast<uint32_t>(scene.static_models.size());
    scene.add(std::move(model));
    auto* instance = scene.static_model_instance(model_index);
    if (!instance || model_index >= scene.static_models.size() || !scene.static_models[model_index]) {
        return nw::render::kInvalidModelInstanceIndex;
    }

    instance->root_transform = placement;
    nw::render::publish_render_model_static_node_world_transforms(
        *instance, *scene.static_models[model_index]);
    instance->current_bounds = transform_bounds(scene.static_models[model_index]->bounds, placement);
    instance->shadow = render_model_shadow_summary(
        *scene.static_models[model_index], instance->current_bounds);
    return model_index;
}

uint32_t add_placed_render_model(
    PreviewScene& scene,
    std::unique_ptr<nw::render::RenderModel> model,
    const glm::mat4& placement)
{
    return add_placed_render_model(
        scene,
        std::shared_ptr<nw::render::RenderModel>{std::move(model)},
        placement);
}

void set_render_scene_root_placement(PreviewScene& scene, const glm::mat4& placement)
{
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        auto* instance = scene.static_model_instance(model_index);
        if (!instance) {
            continue;
        }
        instance->root_transform = placement;
        const auto& info = scene.static_area_model_info[model_index];
        if (info.item_ground_rotation != 0 || info.item_ground_offset != 0.0f) {
            instance->root_transform *= item_ground_transform(info);
        }
    }
    sync_model_instance_runtime_state(scene);
}

void move_render_model_runtime_state(
    PreviewScene& target,
    PreviewScene& source,
    uint32_t source_model_index,
    uint32_t target_model_index)
{
    auto* source_instance = source.static_model_instance(source_model_index);
    auto* target_instance = target.static_model_instance(target_model_index);
    if (!source_instance || !target_instance) {
        return;
    }

    target_instance->visible = source_instance->visible;
    target_instance->scene_animation_enabled = source_instance->scene_animation_enabled;
    target_instance->root_transform = source_instance->root_transform;
    target_instance->current_bounds = source_instance->current_bounds;
    target_instance->shadow = source_instance->shadow;
    target_instance->attachment_node_world_transforms = std::move(source_instance->attachment_node_world_transforms);
    target_instance->attachment_node_transform_valid = std::move(source_instance->attachment_node_transform_valid);
    target_instance->animation = std::move(source_instance->animation);
    target_instance->animation.published_inputs.valid = false;
    target_instance->render_model_index = target_model_index;

    // Material override handles are scene-owned stable handles, so the target
    // scene must clone the override rows instead of copying stale source handles.
    target_instance->material_override_handles.clear();
    target_instance->material_override_handles.resize(source_instance->material_override_handles.size());
    for (size_t material_index = 0; material_index < source_instance->material_override_handles.size(); ++material_index) {
        const auto* source_override = source.material_overrides.get(
            source_instance->material_override_handles[material_index]);
        if (!source_override) {
            continue;
        }
        target_instance->material_override_handles[material_index] = target.material_overrides.create(*source_override);
    }
}

void append_render_model_attachment_bindings(
    PreviewScene& target,
    const PreviewScene& source,
    std::span<const uint32_t> model_index_map)
{
    for (const auto& binding : source.model_attachments) {
        const auto* source_child = source.model_instances.get(binding.child_instance_handle);
        const auto* source_owner = source.model_instances.get(binding.owner_instance_handle);
        if (!source_child || !source_owner
            || source_child->render_model_index >= model_index_map.size()
            || source_owner->render_model_index >= model_index_map.size()) {
            continue;
        }

        const uint32_t target_child_index = model_index_map[source_child->render_model_index];
        const uint32_t target_owner_index = model_index_map[source_owner->render_model_index];
        if (target_child_index == nw::render::kInvalidModelInstanceIndex
            || target_owner_index == nw::render::kInvalidModelInstanceIndex
            || target_child_index >= target.static_model_instance_handles.size()
            || target_owner_index >= target.static_model_instance_handles.size()) {
            continue;
        }
        if (target.model_attachments.size() >= kInvalidSceneModelAttachmentBindingIndex) {
            return;
        }

        const uint32_t binding_index = static_cast<uint32_t>(target.model_attachments.size());
        target.model_attachments.push_back(nw::render::ModelInstanceAttachmentBinding{
            .child_instance_handle = target.static_model_instance_handles[target_child_index],
            .owner_instance_handle = target.static_model_instance_handles[target_owner_index],
            .owner_socket_index = binding.owner_socket_index,
            .child_source_socket_index = binding.child_source_socket_index,
            .child_local_transform = binding.child_local_transform,
            .child_root_bind_translation = binding.child_root_bind_translation,
            .child_local_scale = binding.child_local_scale,
            .orientation = binding.orientation,
            .source_offset = binding.source_offset,
        });
        target.static_model_attachment_binding_indices[target_child_index] = binding_index;
    }
}

size_t append_render_models(
    PreviewScene& target,
    PreviewScene& source,
    AreaRenderSourceInfo area_info,
    bool include_authored_lights)
{
    std::vector<uint32_t> static_model_index_map(
        source.static_models.size(), nw::render::kInvalidModelInstanceIndex);
    size_t render_model_count = 0;
    for (size_t source_model_index = 0; source_model_index < source.static_models.size(); ++source_model_index) {
        auto& model = source.static_models[source_model_index];
        if (!model || source_model_index > std::numeric_limits<uint32_t>::max()) {
            continue;
        }
        const uint32_t target_model_index = static_cast<uint32_t>(
            std::min<size_t>(target.static_models.size(), std::numeric_limits<uint32_t>::max()));
        target.add(std::move(model));
        if (target_model_index < target.static_models.size()) {
            static_model_index_map[source_model_index] = target_model_index;
            if (target_model_index < target.static_area_model_info.size()) {
                target.static_area_model_info[target_model_index] = area_info;
                const auto& source_info = source.static_area_model_info[source_model_index];
                target.static_area_model_info[target_model_index].body_variant = source_info.body_variant;
                target.static_area_model_info[target_model_index].main_hand_occupied = source_info.main_hand_occupied;
                target.static_area_model_info[target_model_index].main_hand_item = source_info.main_hand_item;
                target.static_area_model_info[target_model_index].off_hand_item = source_info.off_hand_item;
                target.static_area_model_info[target_model_index].item_ground_rotation
                    = source_info.item_ground_rotation;
                target.static_area_model_info[target_model_index].item_ground_offset
                    = source_info.item_ground_offset;
            }
            move_render_model_runtime_state(
                target,
                source,
                static_cast<uint32_t>(source_model_index),
                target_model_index);
            if (include_authored_lights) {
                append_render_model_authored_lights(target, target_model_index);
            }
            ++render_model_count;
        }
    }
    append_render_model_attachment_bindings(target, source, static_model_index_map);
    if (render_model_count > 0) {
        sync_model_instance_runtime_state(target);
    }
    source.static_models.clear();
    source.static_model_instance_handles.clear();
    source.static_model_attachment_binding_indices.clear();
    source.static_area_model_info.clear();
    source.material_overrides.clear();
    source.local_lights.clear();
    source.render_local_lights.clear();
    return render_model_count;
}

std::unique_ptr<PreviewScene> load_area_creature_scene(
    PreviewRenderResources& resources,
    nw::Creature& creature,
    std::string_view origin,
    PreviewSceneLoadOptions options)
{
    if (!creature.instantiate()) {
        LOG_F(WARNING, "Area creature '{}' failed to instantiate", origin);
        return {};
    }
    auto scene = std::make_unique<PreviewScene>();
    if (!add_dynamic_creature_scene_models(*scene,
            resources,
            object_visual_state(creature),
            origin,
            options,
            nullptr)) {
        return {};
    }

    set_render_scene_root_placement(*scene, object_spatial_placement(creature));
    return scene;
}

constexpr size_t kMaxEncounterPreviewSpawns = 16;

struct EncounterPreviewSpawnBatch {
    size_t source_count = 0;
    std::vector<nw::Resref> resrefs;
};

std::optional<EncounterPreviewSpawnBatch> encounter_preview_spawn_resrefs(
    const nw::Encounter& encounter)
{
    auto& runtime = nw::kernel::runtime();
    if (!runtime.load_module("nwn1.propsets")) {
        return std::nullopt;
    }

    const auto propset_type = runtime.type_id(
        "nwn1.propsets.EncounterState", false);
    const auto spawn_type = runtime.type_id(
        "nwn1.propsets.EncounterSpawn", false);
    const auto* propset_definition = runtime.get_struct_def(propset_type);
    const auto* spawn_definition = runtime.get_struct_def(spawn_type);
    const uint32_t creatures_field = propset_definition
        ? propset_definition->field_index("creatures")
        : UINT32_MAX;
    const uint32_t resref_field = spawn_definition
        ? spawn_definition->field_index("resref")
        : UINT32_MAX;
    if (!propset_definition || !spawn_definition
        || creatures_field == UINT32_MAX || resref_field == UINT32_MAX) {
        return std::nullopt;
    }

    const auto propset = runtime.find_propset_ref(
        propset_type, encounter.handle());
    if (propset.type_id == nw::smalls::invalid_type_id) {
        return std::nullopt;
    }

    const auto& field = propset_definition->fields[creatures_field];
    const auto array_value = runtime.read_value_field_at_offset(
        propset, field.offset, field.type_id);
    auto* spawns = runtime.resolve_array(array_value);
    if (!spawns || spawns->element_type() != spawn_type) {
        return std::nullopt;
    }

    const size_t count = std::min(
        spawns->size(), kMaxEncounterPreviewSpawns);
    EncounterPreviewSpawnBatch result{
        .source_count = spawns->size(),
    };
    result.resrefs.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        nw::Resref resref;
        if (!runtime.read_struct_data_field(
                spawns->element_data(i), spawn_definition, resref_field, resref)) {
            return std::nullopt;
        }
        result.resrefs.push_back(resref);
    }
    return result;
}

// Shared by native and received galleries; input bounds are already posed.
std::vector<glm::mat4> gallery_placements(std::span<const Bounds> bounds)
{
    float cell_width = 1.0f;
    float cell_depth = 1.0f;
    for (size_t i = 0; i < bounds.size(); ++i) {
        const auto& current = bounds[i];
        ERRARE("[viewer/gallery] bounds row {} min ({}, {}, {}) max ({}, {}, {})", i,
            current.min.x, current.min.y, current.min.z, current.max.x, current.max.y, current.max.z);
        require_with_context(glm::all(glm::lessThanEqual(current.min, current.max))
                && std::isfinite(current.min.x) && std::isfinite(current.min.y) && std::isfinite(current.min.z)
                && std::isfinite(current.max.x) && std::isfinite(current.max.y) && std::isfinite(current.max.z),
            "Gallery child bounds are invalid");
        cell_width = std::max(cell_width, current.max.x - current.min.x);
        cell_depth = std::max(cell_depth, current.max.y - current.min.y);
    }
    constexpr float kCellMargin = 1.5f;
    cell_width += kCellMargin;
    cell_depth += kCellMargin;
    size_t columns = 1;
    while (columns * columns < bounds.size()) {
        ++columns;
    }
    const size_t rows = (bounds.size() + columns - 1) / columns;
    std::vector<glm::mat4> result;
    result.reserve(bounds.size());
    for (size_t i = 0; i < bounds.size(); ++i) {
        const auto center = bounds[i].center();
        ERRARE("[viewer/gallery] placement row {} cell {} x {} center ({}, {}, {})", i,
            cell_width, cell_depth, center.x, center.y, center.z);
        const glm::vec3 translation{
            (static_cast<float>(i % columns) - static_cast<float>(columns - 1) * 0.5f) * cell_width - center.x,
            (static_cast<float>(rows - 1) * 0.5f - static_cast<float>(i / columns)) * cell_depth - center.y,
            -bounds[i].min.z,
        };
        require_with_context(std::isfinite(translation.x) && std::isfinite(translation.y) && std::isfinite(translation.z),
            "Gallery placement exceeds finite coordinates");
        result.push_back(glm::translate(glm::mat4{1.0f}, translation));
    }
    return result;
}

std::unique_ptr<PreviewScene> build_encounter_spawn_scene(
    PreviewRenderResources& resources,
    const nw::Encounter& encounter,
    std::string_view origin,
    PreviewSceneLoadOptions options)
{
    ERRARE("[viewer/gallery] native source '{}' owner {}", origin, encounter.handle().to_ull());
    auto scene = std::make_unique<PreviewScene>();
    const auto spawn_batch = encounter_preview_spawn_resrefs(encounter);
    if (!spawn_batch) {
        const std::string message = "Encounter spawn data could not be read";
        LOG_F(WARNING, "{}: {}", origin, message);
        add_preview_load_event(scene->source_load_events,
            PreviewLoadEventSeverity::warning,
            "encounter_spawn_data",
            message);
        return scene;
    }

    auto& objects = nw::kernel::objects();
    auto& resman = nw::kernel::resman();
    std::vector<std::unique_ptr<PreviewScene>> spawn_scenes;
    spawn_scenes.reserve(spawn_batch->resrefs.size());
    for (size_t i = 0; i < spawn_batch->resrefs.size(); ++i) {
        const auto resref = spawn_batch->resrefs[i];
        if (resref.empty()) {
            add_preview_load_event(scene->source_load_events,
                PreviewLoadEventSeverity::warning,
                "encounter_spawn_blueprint",
                fmt::format("Encounter spawn row {} has no creature resref", i));
            continue;
        }
        if (!resman.contains({resref, nw::ResourceType::utc})) {
            add_preview_load_event(scene->source_load_events,
                PreviewLoadEventSeverity::warning,
                "encounter_spawn_blueprint",
                fmt::format("Encounter spawn row {} creature '{}.utc' is missing", i, resref.view()));
            continue;
        }

        PreviewCreatureObject creature{objects.load<nw::Creature>(resref)};
        if (!creature) {
            add_preview_load_event(scene->source_load_events,
                PreviewLoadEventSeverity::warning,
                "encounter_spawn_blueprint",
                fmt::format("Encounter spawn row {} creature '{}.utc' failed to load", i, resref.view()));
            continue;
        }

        auto spawn_scene = std::make_unique<PreviewScene>();
        const std::string spawn_origin = fmt::format(
            "{} spawn row {} '{}.utc'", origin, i, resref.view());
        if (!add_dynamic_creature_scene_models(*spawn_scene,
                resources,
                object_visual_state(*creature),
                spawn_origin,
                options,
                &scene->source_load_events)) {
            continue;
        }
        prime_scene_hold_animation(*spawn_scene);
        spawn_scenes.push_back(std::move(spawn_scene));
    }

    if (spawn_batch->source_count > kMaxEncounterPreviewSpawns) {
        add_preview_load_event(scene->source_load_events,
            PreviewLoadEventSeverity::warning,
            "encounter_spawn_limit",
            fmt::format(
                "Encounter has {} spawn rows; preview is limited to the first {}",
                spawn_batch->source_count,
                kMaxEncounterPreviewSpawns));
    }

    if (spawn_scenes.empty()) {
        return scene;
    }

    std::vector<Bounds> bounds;
    bounds.reserve(spawn_scenes.size());
    for (const auto& child : spawn_scenes) {
        bounds.push_back(child->current_bounds());
    }
    const auto placements = gallery_placements(bounds);
    for (size_t i = 0; i < spawn_scenes.size(); ++i) {
        set_render_scene_root_placement(*spawn_scenes[i], placements[i]);
        append_render_models(*scene, *spawn_scenes[i], {}, false);
    }
    return scene;
}

static std::unique_ptr<PreviewScene> load_encounter_scene(
    PreviewRenderResources& resources,
    const std::filesystem::path& path,
    PreviewSceneLoadOptions options)
{
    const auto path_text = path.string();
    PreviewObjectPtr<nw::Encounter> encounter{
        nw::kernel::objects().load_file<nw::Encounter>(path)};
    if (!encounter) {
        LOG_F(ERROR, "Encounter preview '{}' failed to load", path_text);
        log_preview_error_context();
        return {};
    }

    auto scene = build_encounter_spawn_scene(
        resources, *encounter, path_text, options);
    append_scene_authored_model_lights(*scene);
    scene->root_object = encounter->handle();
    scene->active_object = scene->root_object;
    scene->rebuild_load_report(path_text, "encounter");
    encounter.release();
    return scene;
}

std::unique_ptr<PreviewScene> load_area_placeable_scene(
    PreviewRenderResources& resources,
    nw::Placeable& placeable,
    std::string_view origin,
    PreviewSceneLoadOptions options)
{
    if (!placeable.instantiate()) {
        LOG_F(WARNING, "Area placeable '{}' failed to instantiate", origin);
        return {};
    }

    const auto* visual = placeable_visual_state(placeable);
    const auto* model_ref = first_valid_visual_model(visual, options.visual_render_mode);
    if (!model_ref) {
        LOG_F(WARNING, "Area placeable '{}': {}", origin, placeable_visual_error(visual));
        return {};
    }

    auto model = load_area_object_model(resources, model_ref->model.view(), origin);
    if (!model) {
        return {};
    }
    auto scene = std::make_unique<PreviewScene>();
    add_placed_render_model(*scene, std::move(model), object_spatial_placement(placeable));
    return scene;
}

void make_area_object_preview_translucent(PreviewScene& scene, float opacity)
{
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        auto& model = scene.static_models[model_index];
        auto* instance = scene.static_model_instance(model_index);
        if (!model || !instance) {
            continue;
        }
        for (auto& material : model->materials) {
            material.albedo.a *= opacity;
            material.alpha_mode = nw::render::MaterialMode::transparent;
        }
        for (auto& primitive : model->primitives) {
            primitive.casts_shadow = false;
        }
        model->shadow = {};
        model->particle_systems.clear();
        for (const auto handle : instance->material_override_handles) {
            if (auto* material_override = scene.material_overrides.get(handle)) {
                material_override->material.albedo.a *= opacity;
                material_override->material.alpha_mode = nw::render::MaterialMode::transparent;
            }
        }
        instance->shadow = {};
    }
    for (auto& vertex : scene.debug_shape_vertices) {
        vertex.color.a *= opacity;
    }
    for (auto& dot : scene.sound_debug_dot_instances) {
        dot.color.a *= opacity;
    }
    scene.particles.clear();
    scene.local_lights.clear();
    scene.render_local_lights.clear();
}

std::unique_ptr<PreviewScene> load_live_item_models(
    PreviewRenderResources& resources,
    nw::Item& item,
    std::string_view origin)
{
    if (!item.instantiate()) {
        LOG_F(WARNING, "Area item '{}' failed to instantiate", origin);
        return {};
    }

    auto scene = std::make_unique<PreviewScene>();
    if (!add_item_scene_models(*scene, resources, item, origin, true)) {
        return {};
    }

    return scene;
}

bool place_item_visual_models(PreviewScene& scene, int32_t rotation,
    const glm::mat4& placement, std::string_view origin)
{
    if (scene.static_models.empty()) { return true; }
    AreaRenderSourceInfo pose{.item_ground_rotation = rotation};
    const auto transform = item_ground_transform(pose);
    float minimum_z = std::numeric_limits<float>::infinity();
    for (const auto& model : scene.static_models) {
        if (!model) { return false; }
        const auto& bounds = model->bounds;
        const auto finite = [](glm::vec3 value) {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        };
        if (!finite(bounds.min) || !finite(bounds.max)
            || glm::any(glm::greaterThan(bounds.min, bounds.max))) {
            LOG_F(WARNING, "Area item '{}' has invalid model bounds", origin);
            return false;
        }
        minimum_z = std::min(minimum_z, transform_bounds(bounds, transform).min.z);
    }
    // Apply one shared offset to preserve the authored alignment of all parts.
    for (auto& info : scene.static_area_model_info) {
        info.item_ground_rotation = rotation;
        info.item_ground_offset = -minimum_z;
    }
    set_render_scene_root_placement(scene, placement);
    return true;
}

std::unique_ptr<PreviewScene> load_area_item_scene(
    PreviewRenderResources& resources,
    nw::Item& item,
    std::string_view origin)
{
    auto scene = load_live_item_models(resources, item, origin);
    if (!scene) { return {}; }
    const auto rotation = item_ground_rotation(item);
    if (!rotation || scene->static_models.empty()) {
        LOG_F(WARNING, "Area item '{}' has no valid ground pose or model", origin);
        return {};
    }

    if (!place_item_visual_models(*scene, *rotation, object_spatial_placement(item), origin)) { return {}; }
    return scene;
}

static nw::ObjectMarkerDisplay resolve_waypoint_model(const nw::Waypoint& waypoint)
{
    std::array<nw::ObjectMarkerDisplay, 1> states;
    (void)nw::read_marker_displays(std::array{waypoint.handle()}, states);
    return std::move(states[0]);
}

std::unique_ptr<PreviewScene> load_live_door_scene(
    PreviewRenderResources& resources,
    nw::Door& door,
    const std::filesystem::path& source,
    bool include_authored_lights)
{
    if (!door.instantiate()) {
        LOG_F(ERROR, "Door preview '{}' failed to instantiate", source.string());
        log_preview_error_context();
        return {};
    }

    auto model_ref = resolve_door_model_for_object(door);
    if (!model_ref.valid) {
        LOG_F(ERROR, "Door preview '{}': {}", source.string(), model_ref.error);
        log_preview_error_context();
        return {};
    }

    return load_blueprint_model_scene(resources, path_to_string(source), "Door",
        door_model_lookup_context(model_ref), model_ref.model.view(),
        include_authored_lights);
}

static std::unique_ptr<PreviewScene> load_door_scene(PreviewRenderResources& resources, const std::filesystem::path& path)
{
    const auto path_text = path.string();
    ERRARE("[viewer] loading door preview '{}'", std::string_view{path_text});

    auto door = load_managed_preview_object<nw::Door>(path, load_door_from_file);
    if (!door) {
        LOG_F(ERROR, "Door preview '{}' failed to load a live Door", path.string());
        log_preview_error_context();
        return {};
    }
    auto scene = load_live_door_scene(resources, *door, path, true);
    if (!scene) {
        return {};
    }
    scene->root_object = door->handle();
    scene->active_object = scene->root_object;
    door.release();
    return scene;
}

static std::unique_ptr<PreviewScene> load_placeable_scene(PreviewRenderResources& resources, const std::filesystem::path& path)
{
    const auto path_text = path.string();
    ERRARE("[viewer] loading placeable preview '{}'", std::string_view{path_text});

    auto placeable = load_managed_preview_object<nw::Placeable>(path, load_placeable_from_file);
    if (!placeable) {
        LOG_F(ERROR, "Placeable preview '{}' failed to load a live Placeable", path.string());
        log_preview_error_context();
        return {};
    }
    if (!placeable->instantiate()) {
        LOG_F(ERROR, "Placeable preview '{}' failed to instantiate", path.string());
        log_preview_error_context();
        return {};
    }

    auto* visual = nw::kernel::objects().components().find_visual(placeable->handle());
    if (visual) {
        // A standalone blueprint preview displays the neutral model pose rather
        // than persisting an in-game activated/deactivated animation state.
        visual->hold_animation = nw::Resref{"default"sv};
    }

    const auto* model = first_valid_visual_model(visual);
    if (!model) {
        LOG_F(ERROR, "Placeable preview '{}': {}", path.string(), placeable_visual_error(visual));
        log_preview_error_context();
        return {};
    }

    const auto lookup_context = fmt::format("visual appearance {}", visual->appearance);
    auto scene = load_blueprint_model_scene(
        resources, path_text, "Placeable", lookup_context, model->model.view(), true);
    if (scene) {
        scene->hold_animation = visual->hold_animation.view();
        append_placeable_table_lights(*scene, nw::Location{}, visual, placeable->handle());
        scene->root_object = placeable->handle();
        scene->active_object = scene->root_object;
        placeable.release();
    }
    return scene;
}

std::unique_ptr<PreviewScene> load_waypoint_visual_scene(
    PreviewRenderResources& resources, const PreparedHelperVisual& input, std::string_view origin,
    bool include_authored_lights)
{
    std::unique_ptr<PreviewScene> scene;
    if (input.available && !input.model.empty()) {
        scene = load_blueprint_model_scene(
            resources,
            origin,
            "waypoint",
            fmt::format("appearance {}", input.appearance),
            input.model,
            include_authored_lights);
    }

    if (!scene) {
        scene = std::make_unique<PreviewScene>();
        const std::string message = input.available && !input.model.empty()
            ? fmt::format("Waypoint model '{}' could not be loaded", input.model)
            : input.diagnostic.empty() ? "Waypoint display state is unavailable"
                                       : std::string{input.diagnostic};
        LOG_F(WARNING, "Waypoint preview '{}': {}", origin, message);
        add_preview_load_event(
            scene->source_load_events,
            PreviewLoadEventSeverity::warning,
            "waypoint_model",
            message);
        scene->rebuild_load_report(origin, "waypoint");
    }
    return scene;
}

std::unique_ptr<PreviewScene> load_live_waypoint_scene(
    PreviewRenderResources& resources, const nw::Waypoint& waypoint, const std::filesystem::path& path,
    bool include_authored_lights)
{
    const auto model = resolve_waypoint_model(waypoint);
    auto scene = load_waypoint_visual_scene(resources,
        {.owner = waypoint.handle(), .model = model.model, .diagnostic = model.error, .appearance = model.appearance, .available = model.valid()},
        path_to_string(path), include_authored_lights);
    scene->root_object = waypoint.handle();
    scene->active_object = scene->root_object;
    scene->owns_root_object = false;
    return scene;
}

std::unique_ptr<PreviewScene> load_marker_visual_scene(
    PreviewRenderResources& resources, const PreparedHelperVisual& input,
    const glm::mat4& placement, bool external, std::string_view origin)
{
    auto scene = std::make_unique<PreviewScene>();
    scene->owns_root_object = false;
    scene->external_object_identities = external;
    bool model_loaded = false;
    if (input.available && !input.model.empty()) {
        auto model = load_area_object_model(resources, input.model, origin);
        const uint32_t model_index = add_placed_render_model(
            *scene, std::move(model), placement);
        if (model_index != nw::render::kInvalidModelInstanceIndex) {
            scene->static_area_model_info[model_index] = AreaRenderSourceInfo{
                .kind = input.owner.type,
                .object = input.owner,
            };
            if (auto* instance = scene->static_model_instance(model_index)) {
                instance->shadow = {};
            }
            model_loaded = true;
        }
    }

    const PreparedObjectOverlay overlay{.object = input.owner, .position = input.position, .sound = input.available && input.owner.type == ObjectType::sound ? std::span{&input.sound, 1} : std::span<const ObjectSoundDisplay>{}, .marker_model_loaded = model_loaded};
    std::string error;
    if (!build_object_overlays({&overlay, 1}, *scene, error)) {
        LOG_F(ERROR, "Helper preview '{}': {}", origin, error);
        return {};
    }
    if (!input.diagnostic.empty()) {
        add_preview_load_event(scene->source_load_events, PreviewLoadEventSeverity::warning,
            "helper_display", std::string{input.diagnostic});
    }
    return scene;
}

std::unique_ptr<PreviewScene> load_live_sound_scene(
    PreviewRenderResources& resources, const nw::Sound& sound, std::string_view origin)
{
    const auto visual = nw::read_sound_display(sound.handle());
    auto scene = load_marker_visual_scene(resources,
        {.owner = sound.handle(), .model = visual ? sound_toolset_marker_model(*visual) : std::string_view{}, .position = object_spatial_location(sound).position, .sound = visual.value_or(ObjectSoundDisplay{}), .available = bool(visual)},
        object_spatial_placement(sound), false, origin);
    if (!scene) { return {}; }
    scene->root_object = sound.handle();
    scene->active_object = scene->root_object;
    scene->owns_root_object = false;
    return scene;
}

std::unique_ptr<PreviewScene> load_live_store_scene(
    PreviewRenderResources& resources,
    const nw::Store& store,
    std::string_view origin)
{
    auto scene = load_marker_visual_scene(resources,
        {.owner = store.handle(), .model = k_store_toolset_marker_model, .position = object_spatial_location(store).position, .available = true},
        object_spatial_placement(store), false, origin);
    if (!scene) { return {}; }

    scene->root_object = store.handle();
    scene->active_object = scene->root_object;
    scene->owns_root_object = false;
    return scene;
}

static std::unique_ptr<PreviewScene> load_waypoint_scene(
    PreviewRenderResources& resources, const std::filesystem::path& path)
{
    PreviewObjectPtr<nw::Waypoint> waypoint{
        nw::kernel::objects().load_file<nw::Waypoint>(path)};
    if (!waypoint) {
        LOG_F(ERROR, "Waypoint preview '{}' failed to load", path.string());
        log_preview_error_context();
        return {};
    }
    auto scene = load_live_waypoint_scene(resources, *waypoint, path);
    scene->owns_root_object = true;
    waypoint.release();
    return scene;
}

static std::unique_ptr<PreviewScene> load_store_scene(
    PreviewRenderResources& resources, const std::filesystem::path& path)
{
    PreviewObjectPtr<nw::Store> store{
        nw::kernel::objects().load_file<nw::Store>(path)};
    if (!store) {
        LOG_F(ERROR, "Store preview '{}' failed to load", path.string());
        log_preview_error_context();
        return {};
    }
    auto scene = load_live_store_scene(resources, *store, path.string());
    if (!scene) {
        return {};
    }
    scene->owns_root_object = true;
    scene->rebuild_load_report(path.string(), "store");
    store.release();
    return scene;
}

template <typename T>
static std::unique_ptr<PreviewScene> load_data_object_scene(
    const std::filesystem::path& path, std::string_view preview_type)
{
    const auto path_text = path.string();
    ERRARE("[viewer] loading {} data preview '{}'", preview_type, std::string_view{path_text});

    PreviewObjectPtr<T> object{nw::kernel::objects().load_file<T>(path)};
    if (!object) {
        LOG_F(ERROR, "{} data preview '{}' failed to load", preview_type, path_text);
        log_preview_error_context();
        return {};
    }

    auto scene = std::make_unique<PreviewScene>();
    scene->root_object = object->handle();
    scene->active_object = scene->root_object;
    scene->rebuild_load_report(path_text, preview_type);
    object.release();
    return scene;
}

namespace {

nw::render::ModelAssetTextureUploadDesc preview_model_asset_texture_upload_desc(PreviewRenderResources& resources)
{
    // The importer permits CPU-only socket/light models. There is no renderer
    // service or texture cache to consult when no graphics context is supplied.
    if (!resources.context()) { return {}; }
    return nw::render::ModelAssetTextureUploadDesc{
        .ctx = resources.context(),
        .fallback_albedo = resources.fallback_albedo_index(),
        .missing_albedo = resources.missing_albedo_index(),
        .fallback_normal = resources.fallback_normal_index(),
        .fallback_surface = resources.fallback_surface_index(),
        .fallback_emissive = resources.fallback_emissive_index(),
        .texture_cache = &resources.model_texture_cache(),
    };
}

ImportGltfDesc preview_import_gltf_desc(PreviewRenderResources& resources)
{
    const auto texture_upload = preview_model_asset_texture_upload_desc(resources);
    return ImportGltfDesc{
        .ctx = texture_upload.ctx,
        .fallback_albedo = texture_upload.fallback_albedo,
        .missing_albedo = texture_upload.missing_albedo,
        .fallback_normal = texture_upload.fallback_normal,
        .fallback_surface = texture_upload.fallback_surface,
        .fallback_emissive = texture_upload.fallback_emissive,
    };
}

void collect_model_asset_upload_events(
    std::vector<PreviewLoadEvent>& events,
    std::string_view source,
    std::string_view category_prefix,
    const nw::render::ModelAssetUploadStats& geometry,
    const nw::render::ModelAssetTextureUploadStats& textures)
{
    if (!geometry.passed()) {
        add_preview_load_event(events,
            PreviewLoadEventSeverity::warning,
            fmt::format("{}_geometry_upload", category_prefix),
            fmt::format(
                "{}: primitives={} uploaded={} invalid={} invalid_asset_rows={} invalid_material_texture_bindings={} missing_context={} buffer_failures={}",
                source,
                geometry.primitive_count,
                geometry.uploaded_primitive_count,
                geometry.invalid_primitive_count,
                geometry.invalid_asset_row_count,
                geometry.invalid_material_texture_binding_count,
                geometry.missing_context_count,
                geometry.buffer_failure_count));
    }

    const bool texture_upload_incomplete = !textures.passed();
    if (texture_upload_incomplete || textures.fallback_material_count != 0) {
        add_preview_load_event(events,
            texture_upload_incomplete ? PreviewLoadEventSeverity::warning : PreviewLoadEventSeverity::info,
            fmt::format("{}_texture_upload", category_prefix),
            fmt::format(
                "{}: materials={} sources={} uploaded={} fallback_materials={} invalid_bindings={} missing_context={} missing_payloads={} decode_failures={} size_mismatches={} create_failures={} upload_failures={} bindless_failures={} context_mismatches={}",
                source,
                textures.material_count,
                textures.texture_source_count,
                textures.uploaded_texture_count,
                textures.fallback_material_count,
                textures.invalid_material_texture_binding_count,
                textures.missing_context_count,
                textures.missing_source_payload_count,
                textures.decode_failure_count,
                textures.surface_size_mismatch_count,
                textures.texture_create_failure_count,
                textures.texture_upload_failure_count,
                textures.bindless_failure_count,
                textures.resource_context_mismatch_count));
    }
}

void collect_nwn_render_model_import_events(
    std::vector<PreviewLoadEvent>& events,
    std::string_view source,
    const nw::render::nwn::NwnRenderModelImportResult& result)
{
    add_preview_load_event(events,
        PreviewLoadEventSeverity::info,
        "nwn_render_model_path",
        fmt::format(
            "{}: imported through ModelAsset -> RenderModel with common materials, animation, deformers, particles, and prepared surfaces",
            source));

    const auto& import = result.import_stats;
    if (!import.complete()) {
        add_preview_load_event(events,
            PreviewLoadEventSeverity::warning,
            "nwn_render_model_import",
            fmt::format(
                "{}: skipped_empty_meshes={} skipped_skin_meshes={} unsupported_specular_textures={} unsupported_plt_textures={} missing_textures={} texture_source_overflows={} deformer_overflows={} primitive_overflows={}",
                source,
                import.skipped_empty_mesh_count,
                import.skipped_skin_mesh_count,
                import.unsupported_specular_texture_count,
                import.unsupported_plt_texture_count,
                import.missing_texture_source_count,
                import.texture_source_overflow_count,
                import.deformer_overflow_count,
                import.primitive_overflow_count));
    }
    if (import.water_name_heuristic_count != 0 || import.foliage_name_heuristic_count != 0) {
        add_preview_load_event(events,
            PreviewLoadEventSeverity::info,
            "nwn_render_model_name_policy",
            fmt::format(
                "{}: name_policy water_heuristics={} foliage_heuristics={}",
                source,
                import.water_name_heuristic_count,
                import.foliage_name_heuristic_count));
    }

    collect_model_asset_upload_events(
        events, source, "nwn_render_model", result.geometry_upload_stats, result.texture_upload_stats);
}

void collect_gltf_model_asset_import_events(
    std::vector<PreviewLoadEvent>& events,
    std::string_view source,
    const nw::render::gltf::GltfRenderModelImportResult& result)
{
    add_preview_load_event(events,
        PreviewLoadEventSeverity::info,
        "gltf_model_asset_path",
        fmt::format("{}: glTF ModelAsset preview path", source));

    if (!result.asset_imported) {
        add_preview_load_event(events,
            PreviewLoadEventSeverity::error,
            "gltf_model_asset_import",
            fmt::format("{}: CPU ModelAsset import failed", source));
        return;
    }

    collect_model_asset_upload_events(
        events, source, "gltf_model_asset", result.geometry_upload_stats, result.texture_upload_stats);
}

void log_model_asset_upload_gaps(
    std::string_view label,
    std::string_view source,
    const nw::render::ModelAssetUploadStats& geometry,
    const nw::render::ModelAssetTextureUploadStats& textures)
{
    if (!geometry.passed()) {
        LOG_F(WARNING,
            "{} geometry upload '{}' incomplete: primitives={} uploaded={} invalid={} "
            "invalid_asset_rows={} invalid_material_texture_bindings={} missing_context={} buffer_failures={}",
            label,
            source,
            geometry.primitive_count,
            geometry.uploaded_primitive_count,
            geometry.invalid_primitive_count,
            geometry.invalid_asset_row_count,
            geometry.invalid_material_texture_binding_count,
            geometry.missing_context_count,
            geometry.buffer_failure_count);
        log_preview_warning_context();
    }

    if (!textures.passed()) {
        LOG_F(WARNING,
            "{} texture upload '{}' incomplete: materials={} sources={} uploaded={} "
            "fallback_materials={} invalid_bindings={} missing_context={} missing_payloads={} "
            "decode_failures={} size_mismatches={} create_failures={} upload_failures={} bindless_failures={} context_mismatches={}",
            label,
            source,
            textures.material_count,
            textures.texture_source_count,
            textures.uploaded_texture_count,
            textures.fallback_material_count,
            textures.invalid_material_texture_binding_count,
            textures.missing_context_count,
            textures.missing_source_payload_count,
            textures.decode_failure_count,
            textures.surface_size_mismatch_count,
            textures.texture_create_failure_count,
            textures.texture_upload_failure_count,
            textures.bindless_failure_count,
            textures.resource_context_mismatch_count);
        log_preview_warning_context();
    }
}

void log_nwn_render_model_import_gaps(
    std::string_view source, const nw::render::nwn::NwnRenderModelImportResult& result)
{
    const auto& import = result.import_stats;
    if (!import.complete()) {
        LOG_F(WARNING,
            "NWN RenderModel import '{}' has gaps: skipped_empty_meshes={} skipped_skin_meshes={} "
            "unsupported_specular_textures={} unsupported_plt_textures={} missing_textures={} "
            "texture_source_overflows={} deformer_overflows={} primitive_overflows={}",
            source,
            import.skipped_empty_mesh_count,
            import.skipped_skin_mesh_count,
            import.unsupported_specular_texture_count,
            import.unsupported_plt_texture_count,
            import.missing_texture_source_count,
            import.texture_source_overflow_count,
            import.deformer_overflow_count,
            import.primitive_overflow_count);
        log_preview_warning_context();
    }
    if (import.water_name_heuristic_count != 0 || import.foliage_name_heuristic_count != 0) {
        LOG_F(INFO,
            "NWN RenderModel import '{}' used name policy: water_heuristics={} foliage_heuristics={}",
            source,
            import.water_name_heuristic_count,
            import.foliage_name_heuristic_count);
    }

    log_model_asset_upload_gaps(
        "NWN RenderModel", source, result.geometry_upload_stats, result.texture_upload_stats);
}

RenderModelPreviewLoad load_gltf_model_asset_preview(PreviewRenderResources& resources, const std::filesystem::path& path)
{
    auto result = nw::render::gltf::import_gltf_render_model_from_asset(path, preview_import_gltf_desc(resources));

    const auto path_text = path.string();
    if (result.asset_imported) {
        log_model_asset_upload_gaps(
            "glTF ModelAsset RenderModel", path_text, result.geometry_upload_stats, result.texture_upload_stats);
    }

    RenderModelPreviewLoad load{};
    collect_gltf_model_asset_import_events(load.events, path_text, result);
    if (!result.model) {
        LOG_F(ERROR, "Failed to import glTF ModelAsset preview '{}'", path_text);
        log_preview_error_context();
        return load;
    }

    load.model = std::move(result.model);
    return load;
}

RenderModelPreviewLoad load_nwn_render_model_preview(
    PreviewRenderResources& resources, const nw::model::Mdl& mdl, std::string_view source)
{
    auto result = nw::render::nwn::import_nwn_render_model(
        mdl, preview_model_asset_texture_upload_desc(resources));
    log_nwn_render_model_import_gaps(source, result);
    RenderModelPreviewLoad load{};
    collect_nwn_render_model_import_events(load.events, source, result);
    load.static_deformer_count = result.import_stats.secondary_motion_deformer_count;
    if (!result.model) {
        LOG_F(ERROR, "Failed to import NWN RenderModel preview '{}'", source);
        log_preview_error_context();
        return load;
    }
    load.model = std::move(result.model);
    return load;
}

RenderModelPreviewLoad load_nwn_resource_model_preview(
    PreviewRenderResources& resources, std::string_view resref)
{
    ERRARE("[viewer] loading NWN model resource '{}'", resref);
    const auto mdl = nw::kernel::models().acquire(resref);
    if (!mdl) {
        LOG_F(ERROR, "Failed to load NWN model resource '{}'", resref);
        log_preview_error_context();
        return {};
    }
    return load_nwn_render_model_preview(resources, *mdl, resref);
}

RenderModelPreviewLoad load_nwn_render_model_preview(
    PreviewRenderResources& resources, std::string_view source)
{
    auto source_path = std::filesystem::path{source};
    nw::String ext = source_path.extension().string();
    nw::string::tolower(&ext);

    if (ext == ".mdl" && std::filesystem::exists(source_path)) {
        const auto path_text = source_path.string();
        ERRARE("[viewer] loading local NWN RenderModel '{}'", std::string_view{path_text});
        nw::model::Mdl mdl{source_path};
        if (!mdl.valid()) {
            LOG_F(ERROR, "Failed to parse local NWN model '{}'", path_text);
            log_preview_error_context();
            return {};
        }
        return load_nwn_render_model_preview(resources, mdl, path_text);
    }

    return load_nwn_resource_model_preview(resources, source);
}

std::vector<PreviewLoadEvent> maybe_add_nwn_preview_model(
    PreviewScene& scene, PreviewRenderResources& resources, std::string_view source)
{
    auto load = load_nwn_render_model_preview(resources, source);
    if (load.static_deformer_count != 0u) {
        add_preview_load_event(load.events,
            PreviewLoadEventSeverity::warning,
            "nwn_render_model_static_deformer",
            fmt::format(
                "{}: rendering {} unsupported secondary-motion primitives as static source geometry",
                source,
                load.static_deformer_count));
    }
    scene.add(std::move(load.model));
    return std::move(load.events);
}

} // namespace

bool scene_has_preview_model(const PreviewScene& scene) noexcept
{
    return !scene.static_models.empty();
}

std::unique_ptr<PreviewScene> load_preview_scene(PreviewRenderResources& resources, std::string_view source)
{
    return load_preview_scene(resources, source, default_preview_scene_load_options());
}

std::unique_ptr<PreviewScene> load_preview_scene(
    PreviewRenderResources& resources, std::string_view source, PreviewSceneLoadOptions options)
{
    ERRARE("[viewer] loading preview source '{}'", source);

    auto path = std::filesystem::path{source};
    nw::String ext = path.extension().string();
    nw::string::tolower(&ext);

    if ((ext == ".gltf" || ext == ".glb") && std::filesystem::exists(path)) {
        auto scene = std::make_unique<PreviewScene>();
        auto load = load_gltf_model_asset_preview(resources, path);
        auto model = std::move(load.model);
        if (!model) {
            LOG_F(ERROR, "Failed to load glTF preview '{}'", path.string());
            log_preview_error_context();
            return {};
        }
        scene->add(std::move(model));
        scene->rebuild_load_report(path.string(), "gltf");
        append_scene_load_events(*scene, load.events);
        return scene;
    }

    if (is_object_preview_path(source)) {
        const nw::Resource resource = nw::Resource::from_path(path, false);
        if (resource.type == nw::ResourceType::bic || resource.type == nw::ResourceType::utc) {
            return load_dynamic_creature_scene(resources, path, options);
        }
        if (resource.type == nw::ResourceType::uti) {
            return load_item_scene(resources, path);
        }
        if (resource.type == nw::ResourceType::utd) {
            return load_door_scene(resources, path);
        }
        if (resource.type == nw::ResourceType::utp) {
            return load_placeable_scene(resources, path);
        }
        if (resource.type == nw::ResourceType::ute) {
            return load_encounter_scene(resources, path, options);
        }
        if (resource.type == nw::ResourceType::uts) {
            return load_data_object_scene<nw::Sound>(path, "sound");
        }
        if (resource.type == nw::ResourceType::utm) {
            return load_store_scene(resources, path);
        }
        if (resource.type == nw::ResourceType::utt) {
            return load_data_object_scene<nw::Trigger>(path, "trigger");
        }
        if (resource.type == nw::ResourceType::utw) {
            return load_waypoint_scene(resources, path);
        }
    }

    if (ext == ".json" && std::filesystem::exists(path)) {
        std::ifstream in{path};
        if (!in) {
            LOG_F(ERROR, "Failed to open particle JSON '{}'", path.string());
            log_preview_error_context();
            return {};
        }

        nw::render::ParticleEffectDef effect;
        std::string parse_error;
        if (!nw::render::try_load_particle_effect_json(in, effect, &parse_error)) {
            LOG_F(ERROR, "Failed to load particle JSON '{}': {}", path.string(), parse_error);
            log_preview_error_context();
            return {};
        }

        auto scene = std::make_unique<PreviewScene>();
        scene->add_particle_effect(std::move(effect));
        scene->rebuild_load_report(path.string(), "particle_json");
        return scene;
    }

    auto scene = std::make_unique<PreviewScene>();
    auto load_events = maybe_add_nwn_preview_model(*scene, resources, source);
    if (!scene_has_preview_model(*scene)) {
        LOG_F(ERROR, "Preview source '{}' produced no renderable models", source);
        log_preview_error_context();
        return {};
    }
    append_scene_authored_model_lights(*scene);
    scene->rebuild_particles();
    scene->rebuild_load_report(source, "model");
    append_scene_load_events(*scene, load_events);
    return scene;
}

std::unique_ptr<PreviewScene> load_preview_scene(PreviewRenderResources& resources, std::span<const std::string> sources)
{
    ERRARE("[viewer] loading multi-source preview ({} sources)", sources.size());

    auto scene = std::make_unique<PreviewScene>();
    std::vector<PreviewLoadEvent> load_events;
    for (const auto& source : sources) {
        ERRARE("[viewer] loading preview source '{}'", std::string_view{source});
        auto source_events = maybe_add_nwn_preview_model(*scene, resources, source);
        load_events.insert(load_events.end(),
            std::make_move_iterator(source_events.begin()),
            std::make_move_iterator(source_events.end()));
    }
    if (!scene_has_preview_model(*scene)) {
        LOG_F(ERROR, "Multi-source preview produced no renderable models");
        log_preview_error_context();
        return {};
    }
    append_scene_authored_model_lights(*scene);
    scene->rebuild_particles();
    scene->rebuild_load_report("<multi-source>", "multi_source");
    append_scene_load_events(*scene, load_events);
    return scene;
}

std::vector<nw::ObjectHandle> area_object_handles(const nw::Area& area)
{
    std::vector<nw::ObjectHandle> result;
    const auto append = [&result](const auto& objects) {
        for (const auto* object : objects) {
            if (object) { result.push_back(object->handle()); }
        }
    };
    append(area.creatures);
    append(area.doors);
    append(area.encounters);
    append(area.items);
    append(area.placeables);
    append(area.sounds);
    append(area.stores);
    append(area.triggers);
    append(area.waypoints);
    std::sort(result.begin(), result.end());
    return result;
}

std::unique_ptr<PreviewScene> load_area_scene(PreviewRenderResources& resources, std::string_view area_resref)
{
    return load_area_scene(resources, area_resref, default_preview_scene_load_options());
}

namespace {

std::unique_ptr<PreviewScene> build_area_scene_impl(
    PreviewRenderResources& resources,
    std::string_view area_resref,
    PreviewSceneLoadOptions options,
    nw::Area* loaded_area)
{
    const bool owns_loaded_area = loaded_area == nullptr;
    nw::ObjectManager::AreaLoadProfile profile{};
    if (owns_loaded_area) {
        const nw::Resref area{area_resref};
        const auto format = nw::kernel::resman().module_format();
        const auto area_type = format == nw::ModuleResourceFormat::native_json
            ? nw::ResourceType::caf
            : nw::ResourceType::are;
        if (format == nw::ModuleResourceFormat::invalid
            || !nw::kernel::resman().contains({area, area_type})) {
            LOG_F(ERROR, "Area does not exist: {}", area_resref);
            return {};
        }

        loaded_area = nw::kernel::objects().make_area(area, &profile);
        if (!loaded_area) {
            LOG_F(ERROR, "Failed to load area: {}", area_resref);
            return {};
        }
    } else {
        profile.creatures = static_cast<uint32_t>(loaded_area->creatures.size());
        profile.doors = static_cast<uint32_t>(loaded_area->doors.size());
        profile.encounters = static_cast<uint32_t>(loaded_area->encounters.size());
        profile.items = static_cast<uint32_t>(loaded_area->items.size());
        profile.placeables = static_cast<uint32_t>(loaded_area->placeables.size());
        profile.sounds = static_cast<uint32_t>(loaded_area->sounds.size());
        profile.stores = static_cast<uint32_t>(loaded_area->stores.size());
        profile.triggers = static_cast<uint32_t>(loaded_area->triggers.size());
        profile.waypoints = static_cast<uint32_t>(loaded_area->waypoints.size());
    }

    if (loaded_area->tileset_resref.empty()) {
        LOG_F(ERROR, "Area is missing a valid tileset: {}", area_resref);
        if (owns_loaded_area) {
            loaded_area->clear();
            nw::kernel::objects().destroy(loaded_area->handle());
        }
        return {};
    }

    if (owns_loaded_area || !loaded_area->tileset) {
        try {
            if (!loaded_area->instantiate() || !loaded_area->tileset) {
                LOG_F(ERROR, "Failed to instantiate area or tileset: {}", area_resref);
                if (owns_loaded_area) {
                    loaded_area->clear();
                    nw::kernel::objects().destroy(loaded_area->handle());
                }
                return {};
            }
        } catch (const std::exception& ex) {
            LOG_F(ERROR, "Failed to instantiate area {}: {}", area_resref, ex.what());
            if (owns_loaded_area) {
                loaded_area->clear();
                nw::kernel::objects().destroy(loaded_area->handle());
            }
            return {};
        }
    }

    auto scene = std::make_unique<PreviewScene>();
    scene->root_object = loaded_area->handle();
    scene->owns_root_object = owns_loaded_area;
    scene->is_area = true;
    scene->area_width = loaded_area->width;
    scene->area_height = loaded_area->height;
    scene->area_tile_model_indices.assign(
        loaded_area->tiles.size(), nw::render::kInvalidModelInstanceIndex);
    scene->area_tiles.assign(loaded_area->tiles.begin(), loaded_area->tiles.end());
    scene->area_objects = area_object_handles(*loaded_area);
    scene->area_flags = loaded_area->flags;
    scene->area_weather = loaded_area->weather;
    scene->weather_track = loaded_area->weather_track;
    const float height_step = loaded_area->tileset->tile_height;
    float min_x = std::numeric_limits<float>::max();
    float max_x = std::numeric_limits<float>::lowest();
    float min_y = std::numeric_limits<float>::max();
    float max_y = std::numeric_limits<float>::lowest();
    float max_tile_z = std::numeric_limits<float>::lowest();
    absl::flat_hash_map<std::string, int> tile_model_counts;
    absl::flat_hash_map<std::array<uint8_t, 4>, int> tile_light_slot_counts;
    resources.prepare_area_static_models(nw::kernel::resman().generation());
    AreaStaticModelCache static_model_cache;
    size_t loaded_creature_models = 0;
    size_t loaded_door_models = 0;
    size_t loaded_encounter_debug_shapes = 0;
    size_t loaded_item_models = 0;
    size_t loaded_placeable_models = 0;
    size_t loaded_waypoint_models = 0;
    size_t loaded_area_object_model_lights = 0;
    size_t loaded_tile_model_lights = 0;
    size_t tiles_with_light_slots = 0;
    size_t loaded_trigger_debug_shapes = 0;

    for (int y = 0; y < loaded_area->height; ++y) {
        for (int x = 0; x < loaded_area->width; ++x) {
            const size_t index = static_cast<size_t>(y * loaded_area->width + x);
            if (index >= loaded_area->tiles.size()) {
                continue;
            }

            const auto& tile = loaded_area->tiles[index];
            if (tile.id < 0 || static_cast<size_t>(tile.id) >= loaded_area->tileset->tiles.size()) {
                continue;
            }

            const auto& tile_def = loaded_area->tileset->tiles[static_cast<size_t>(tile.id)];
            if (tile_def.model.empty()) {
                continue;
            }
            ++tile_model_counts[tile_def.model];

            auto model = load_area_static_model(
                static_model_cache,
                resources,
                tile_def.model,
                area_resref);
            if (!model) {
                continue;
            }

            const float world_x = static_cast<float>(x) * 10.0f + 5.0f;
            const float world_y = static_cast<float>(y) * 10.0f + 5.0f;
            const float world_z = static_cast<float>(tile.height) * height_step;
            min_x = std::min(min_x, world_x);
            max_x = std::max(max_x, world_x);
            min_y = std::min(min_y, world_y);
            max_y = std::max(max_y, world_y);
            max_tile_z = std::max(max_tile_z, world_z);
            glm::mat4 placement{1.0f};
            if (!nw::build_area_tile_world_transform(
                    height_step,
                    nw::AreaTileTransformInput{x, y, tile.height, tile.orientation},
                    placement)) {
                continue;
            }

            const auto light_slots = scene_tile_light_slots(tile);
            if (has_tile_light_slots(light_slots)) {
                ++tiles_with_light_slots;
                ++tile_light_slot_counts[{
                    light_slots.main1,
                    light_slots.main2,
                    light_slots.source1,
                    light_slots.source2,
                }];
            }
            const uint32_t model_index = add_placed_render_model(*scene, std::move(model), placement);
            if (model_index != nw::render::kInvalidModelInstanceIndex) {
                scene->area_tile_model_indices[index] = model_index;
                if (tile.liquid) { apply_tile_liquid(*scene, model_index, tile.liquid); }
                if (auto* instance = scene->static_model_instance(model_index)) {
                    instance->scene_animation_enabled = false;
                    instance->animation.enabled = false;
                }
                loaded_tile_model_lights += append_tile_render_model_lights(
                    *scene, model_index, tile, x, y);
                scene->static_area_model_info[model_index] = AreaRenderSourceInfo{
                    .kind = nw::ObjectType::tile,
                    .tile_x = static_cast<int16_t>(x),
                    .tile_y = static_cast<int16_t>(y),
                    .tile_orientation = static_cast<uint8_t>(tile.orientation),
                    .static_candidate = true,
                };
            }
        }
    }

    for (size_t i = 0; i < loaded_area->creatures.size(); ++i) {
        auto* creature = loaded_area->creatures[i];
        if (!creature) {
            continue;
        }

        const auto origin = area_object_origin(area_resref, "creature", i, *creature);
        auto creature_scene = load_area_creature_scene(resources, *creature, origin, options);
        if (creature_scene) {
            const size_t light_count_before = scene->local_lights.size();
            loaded_creature_models += append_render_models(*scene, *creature_scene, AreaRenderSourceInfo{
                                                                                        .kind = nw::ObjectType::creature,
                                                                                        .object = creature->handle(),
                                                                                    });
            loaded_area_object_model_lights += scene->local_lights.size() - light_count_before;
        }
    }

    for (size_t i = 0; i < loaded_area->doors.size(); ++i) {
        const auto* door = loaded_area->doors[i];
        if (!door) {
            continue;
        }

        const auto origin = area_object_origin(area_resref, "door", i, *door);
        auto model_ref = resolve_door_model_for_object(*door);
        if (!model_ref.valid) {
            LOG_F(WARNING, "Area door '{}' has no render model: {}", origin, model_ref.error);
            continue;
        }

        auto model = load_area_static_model(
            static_model_cache, resources, model_ref.model.view(), origin);
        const uint32_t model_index = add_placed_render_model(
            *scene, std::move(model), object_spatial_placement(*door));
        if (model_index != nw::render::kInvalidModelInstanceIndex) {
            if (model_index < scene->static_area_model_info.size()) {
                scene->static_area_model_info[model_index] = AreaRenderSourceInfo{
                    .kind = nw::ObjectType::door,
                    .object = door->handle(),
                    .static_candidate = !options.area_object_editing,
                };
            }
            loaded_area_object_model_lights += append_render_model_authored_lights(*scene, model_index);
            ++loaded_door_models;
        }
    }

    for (size_t i = 0; i < loaded_area->items.size(); ++i) {
        auto* item = loaded_area->items[i];
        if (!item) {
            continue;
        }

        const auto origin = area_object_origin(area_resref, "item", i, *item);
        auto item_scene = load_area_item_scene(resources, *item, origin);
        if (item_scene) {
            const size_t light_count_before = scene->local_lights.size();
            loaded_item_models += append_render_models(*scene, *item_scene, AreaRenderSourceInfo{
                                                                                .kind = nw::ObjectType::item,
                                                                                .object = item->handle(),
                                                                            });
            loaded_area_object_model_lights += scene->local_lights.size() - light_count_before;
        }
    }

    for (size_t i = 0; i < loaded_area->placeables.size(); ++i) {
        auto* placeable = loaded_area->placeables[i];
        if (!placeable) {
            continue;
        }

        const auto origin = area_object_origin(area_resref, "placeable", i, *placeable);
        if (!placeable->instantiate()) {
            LOG_F(WARNING, "Area placeable '{}' failed to instantiate", origin);
            continue;
        }

        const auto* visual = placeable_visual_state(*placeable);
        const nw::Location location = object_spatial_location(*placeable);
        loaded_area_object_model_lights += append_placeable_table_lights(*scene, location, visual, placeable->handle());
        const auto* model_ref = first_valid_visual_model(visual, options.visual_render_mode);
        if (!model_ref) {
            LOG_F(WARNING,
                "Area placeable '{}': {}",
                origin,
                placeable_visual_error(visual));
            continue;
        }

        auto model = load_area_static_model(
            static_model_cache, resources, model_ref->model.view(), origin);
        const uint32_t model_index = add_placed_render_model(
            *scene, std::move(model), object_spatial_placement(*placeable));
        if (model_index != nw::render::kInvalidModelInstanceIndex) {
            if (model_index < scene->static_area_model_info.size()) {
                scene->static_area_model_info[model_index] = AreaRenderSourceInfo{
                    .kind = nw::ObjectType::placeable,
                    .object = placeable->handle(),
                    .static_candidate = !options.area_object_editing,
                };
            }
            loaded_area_object_model_lights += append_render_model_authored_lights(*scene, model_index);
            ++loaded_placeable_models;
        }
    }

    for (size_t i = 0; i < loaded_area->waypoints.size(); ++i) {
        const auto* waypoint = loaded_area->waypoints[i];
        if (!waypoint) {
            continue;
        }

        const auto origin = area_object_origin(area_resref, "waypoint", i, *waypoint);
        const auto model_ref = resolve_waypoint_model(*waypoint);
        bool model_loaded = false;
        if (!model_ref.valid()) {
            LOG_F(WARNING, "Area waypoint '{}': {}", origin, model_ref.error);
        } else {
            auto model = load_area_static_model(
                static_model_cache, resources, model_ref.model, origin);
            const uint32_t model_index = add_placed_render_model(
                *scene, std::move(model), object_spatial_placement(*waypoint));
            if (model_index != nw::render::kInvalidModelInstanceIndex) {
                if (model_index < scene->static_area_model_info.size()) {
                    scene->static_area_model_info[model_index] = AreaRenderSourceInfo{
                        .kind = nw::ObjectType::waypoint,
                        .object = waypoint->handle(),
                        .static_candidate = !options.area_object_editing,
                    };
                }
                loaded_area_object_model_lights
                    += append_render_model_authored_lights(*scene, model_index);
                ++loaded_waypoint_models;
                model_loaded = true;
            }
        }
        if (!model_loaded) {
            append_waypoint_debug_geometry(*scene, *waypoint);
        }
    }

    nw::Vector<nw::ObjectHandle> sound_handles;
    sound_handles.reserve(loaded_area->sounds.size());
    for (const auto* sound : loaded_area->sounds) {
        sound_handles.push_back(sound ? sound->handle() : nw::ObjectHandle{});
    }
    nw::Vector<nw::ObjectSoundDisplay> sound_visuals(
        sound_handles.size());
    nw::Vector<uint8_t> sound_visual_valid(
        sound_handles.size(), uint8_t{0});
    (void)nw::read_sound_displays(
        sound_handles, sound_visuals, sound_visual_valid);

    for (size_t i = 0; i < loaded_area->sounds.size(); ++i) {
        const auto* sound = loaded_area->sounds[i];
        if (!sound) {
            continue;
        }
        const auto* visual = sound_visual_valid[i]
            ? &sound_visuals[i]
            : nullptr;
        bool model_loaded = false;
        if (visual) {
            const auto origin = area_object_origin(
                area_resref, "sound", i, *sound);
            const auto model_resref = sound_toolset_marker_model(*visual);
            auto model = load_area_static_model(
                static_model_cache, resources, model_resref, origin);
            const uint32_t model_index = add_placed_render_model(
                *scene, std::move(model), object_spatial_placement(*sound));
            if (model_index != nw::render::kInvalidModelInstanceIndex) {
                scene->static_area_model_info[model_index] = AreaRenderSourceInfo{
                    .kind = nw::ObjectType::sound,
                    .object = sound->handle(),
                    .static_candidate = !options.area_object_editing,
                };
                if (auto* instance = scene->static_model_instance(model_index)) {
                    instance->shadow = {};
                }
                model_loaded = true;
            }
        }
        (void)append_sound_debug_geometry(
            *scene, *sound, visual, model_loaded);
    }

    for (size_t i = 0; i < loaded_area->stores.size(); ++i) {
        const auto* store = loaded_area->stores[i];
        if (!store) {
            continue;
        }

        const auto origin = area_object_origin(
            area_resref, "store", i, *store);
        auto model = load_area_static_model(
            static_model_cache, resources,
            k_store_toolset_marker_model, origin);
        const uint32_t model_index = add_placed_render_model(
            *scene, std::move(model), object_spatial_placement(*store));
        if (model_index != nw::render::kInvalidModelInstanceIndex) {
            scene->static_area_model_info[model_index] = AreaRenderSourceInfo{
                .kind = nw::ObjectType::store,
                .object = store->handle(),
                .static_candidate = !options.area_object_editing,
            };
            if (auto* instance = scene->static_model_instance(model_index)) {
                instance->shadow = {};
            }
        } else {
            append_store_debug_geometry(*scene, *store);
        }
    }

    for (const auto* trigger : loaded_area->triggers) {
        if (trigger && append_trigger_debug_geometry(*scene, *trigger)) {
            ++loaded_trigger_debug_shapes;
        }
    }

    for (const auto* encounter : loaded_area->encounters) {
        if (encounter && append_encounter_debug_geometry(*scene, *encounter)) {
            ++loaded_encounter_debug_shapes;
        }
    }

    float min_local_light_radius = 0.0f;
    float max_local_light_radius = 0.0f;
    float min_local_light_intensity = 0.0f;
    float max_local_light_intensity = 0.0f;
    float max_local_light_color = 0.0f;
    size_t colored_local_lights = 0;
    if (!scene->local_lights.empty()) {
        min_local_light_radius = std::numeric_limits<float>::max();
        min_local_light_intensity = std::numeric_limits<float>::max();
        for (const auto& light : scene->local_lights) {
            min_local_light_radius = std::min(min_local_light_radius, light.radius);
            max_local_light_radius = std::max(max_local_light_radius, light.radius);
            min_local_light_intensity = std::min(min_local_light_intensity, light.intensity);
            max_local_light_intensity = std::max(max_local_light_intensity, light.intensity);
            const float color = std::max(light.color.x, std::max(light.color.y, light.color.z));
            max_local_light_color = std::max(max_local_light_color, color);
            if (color > 1.0e-4f) {
                ++colored_local_lights;
            }
        }
    }
    const SceneLocalLightTuning local_light_tuning = scene_local_light_tuning(*scene);
    const bool scene_interior = (scene->area_flags & nw::AreaFlags::interior) != nw::AreaFlags::none;
    const bool scene_underground = (scene->area_flags & nw::AreaFlags::underground) != nw::AreaFlags::none;

    LOG_F(INFO,
        "Loaded area {} tileset={} : {}x{} tiles={} loaded_models={} static_assets={} static_local_hits={} static_retained_hits={} static_imports={} static_asset_failures={} flags interior={} underground={} cycle={} night={} tile_lights={} object_lights={} light_slot_tiles={} local_lights={} colored_lights={} light_color_max={:.2f} light_radius=[{:.2f}..{:.2f}] light_intensity=[{:.2f}..{:.2f}] light_scale[r={:.2f}, i={:.2f}] creatures={}/{} doors={}/{} items={}/{} placeables={}/{} waypoints={}/{} triggers={}/{} encounters={}/{} debug_indices={} demand={}ms deserialize={}ms placement[x={}..{}, y={}..{}]",
        area_resref,
        loaded_area->tileset_resref,
        loaded_area->width,
        loaded_area->height,
        loaded_area->tiles.size(),
        scene->static_models.size(),
        static_model_cache.request_count - static_model_cache.failure_count,
        static_model_cache.local_hit_count,
        static_model_cache.retained_hit_count,
        static_model_cache.import_count,
        static_model_cache.failure_count,
        scene_interior,
        scene_underground,
        scene->area_weather.day_night_cycle,
        scene->area_weather.is_night,
        loaded_tile_model_lights,
        loaded_area_object_model_lights,
        tiles_with_light_slots,
        scene->local_lights.size(),
        colored_local_lights,
        max_local_light_color,
        min_local_light_radius,
        max_local_light_radius,
        min_local_light_intensity,
        max_local_light_intensity,
        local_light_tuning.radius_scale,
        local_light_tuning.intensity_scale,
        loaded_creature_models,
        profile.creatures,
        loaded_door_models,
        profile.doors,
        loaded_item_models,
        profile.items,
        loaded_placeable_models,
        profile.placeables,
        loaded_waypoint_models,
        profile.waypoints,
        loaded_trigger_debug_shapes,
        profile.triggers,
        loaded_encounter_debug_shapes,
        profile.encounters,
        scene->debug_shape_indices.size(),
        profile.demand_ms,
        profile.deserialize_ms,
        min_x,
        max_x,
        min_y,
        max_y);
    for (const auto& [model, count] : tile_model_counts) {
        LOG_F(INFO, "Area tile model {} count={}", model, count);
    }
    size_t logged_light_slot_counts = 0;
    for (const auto& [slots, count] : tile_light_slot_counts) {
        if (logged_light_slot_counts >= 16) {
            LOG_F(INFO, "Area tile light slot combinations truncated after 16 of {}",
                tile_light_slot_counts.size());
            break;
        }
        LOG_F(INFO, "Area tile light slots main=({}, {}) source=({}, {}) count={}",
            slots[0],
            slots[1],
            slots[2],
            slots[3],
            count);
        ++logged_light_slot_counts;
    }

    if (!scene_has_preview_model(*scene)) {
        return {};
    }
    scene->area_overlay_z = max_tile_z == std::numeric_limits<float>::lowest() ? 0.0f : max_tile_z;
    scene->area_render_scene = std::make_unique<AreaRenderScene>();
    scene->area_render_scene->rebuild(*scene);
    refresh_water_shore(*scene, resources.gfx_context());
    const auto& area_cache_stats = scene->area_render_scene->stats();
    LOG_F(INFO,
        "Area render cache {} records={} static={} dynamic={} prepared_draws={} surfaces[geometries={} instances={} triangles={} bytes={}] max_prepared_record={} chunks={}/{} max_chunk={} pass[o/w/t]={}/{}/{} shadow_casters={} source[tile/creature/door/item/placeable/waypoint/unknown]={}/{}/{}/{}/{}/{}/{}",
        area_resref,
        area_cache_stats.record_count,
        area_cache_stats.static_record_count,
        area_cache_stats.dynamic_record_count,
        area_cache_stats.prepared_draw_count,
        area_cache_stats.surface_range_count,
        area_cache_stats.surface_instance_count,
        area_cache_stats.surface_triangle_count,
        area_cache_stats.surface_bytes,
        area_cache_stats.max_prepared_draws_per_record,
        area_cache_stats.nonempty_chunk_count,
        area_cache_stats.chunk_count,
        area_cache_stats.max_records_per_chunk,
        area_cache_stats.opaque_cutout_record_count,
        area_cache_stats.water_record_count,
        area_cache_stats.transparent_record_count,
        area_cache_stats.shadow_caster_record_count,
        area_cache_stats.tile_record_count,
        area_cache_stats.creature_record_count,
        area_cache_stats.door_record_count,
        area_cache_stats.item_record_count,
        area_cache_stats.placeable_record_count,
        area_cache_stats.waypoint_record_count,
        area_cache_stats.unknown_record_count);
    scene->rebuild_load_report(area_resref, "area");
    return scene;
}

} // namespace

std::unique_ptr<PreviewScene> load_area_scene(
    PreviewRenderResources& resources, std::string_view area_resref, PreviewSceneLoadOptions options)
{
    return build_area_scene_impl(resources, area_resref, options, nullptr);
}

std::unique_ptr<PreviewScene> build_live_area_scene(
    PreviewRenderResources& resources,
    nw::Area& area,
    std::string_view source,
    PreviewSceneLoadOptions options)
{
    return build_area_scene_impl(resources, source, options, &area);
}

void finish_standalone_model_scene(PreviewScene& scene, ObjectType type, std::string_view source)
{
    // Instance placement is discarded; Encounter keeps its preview-local grid.
    if (type != ObjectType::encounter) {
        const glm::mat4 placement = type == ObjectType::sound
            ? glm::scale(glm::mat4{1.0f}, glm::vec3{k_sound_toolset_marker_scale})
            : glm::mat4{1.0f};
        set_render_scene_root_placement(scene, placement);
    }
    append_scene_authored_model_lights(scene);
    scene.rebuild_load_report(source, "live_object");
}

std::unique_ptr<PreviewScene> build_live_object_scene(
    PreviewRenderResources& resources,
    nw::ObjectHandle object,
    std::string_view source,
    PreviewSceneLoadOptions options)
{
    std::unique_ptr<PreviewScene> scene;
    switch (object.type) {
    case nw::ObjectType::creature:
        if (auto* creature = nw::kernel::objects().get<nw::Creature>(object)) {
            scene = load_area_creature_scene(resources, *creature, source, options);
        }
        break;
    case nw::ObjectType::placeable:
        if (auto* placeable = nw::kernel::objects().get<nw::Placeable>(object)) {
            scene = load_area_placeable_scene(resources, *placeable, source, options);
        }
        break;
    case nw::ObjectType::door:
        if (auto* door = nw::kernel::objects().get<nw::Door>(object)) {
            scene = load_live_door_scene(
                resources, *door, std::filesystem::path{source}, false);
        }
        break;
    case nw::ObjectType::item:
        if (auto* item = nw::kernel::objects().get<nw::Item>(object)) {
            scene = load_live_item_models(resources, *item, source);
            if (scene) {
                set_render_scene_root_placement(*scene, object_spatial_placement(*item));
            }
        }
        break;
    case nw::ObjectType::encounter:
        if (auto* encounter = nw::kernel::objects().get<nw::Encounter>(object)) {
            scene = build_encounter_spawn_scene(
                resources, *encounter, source, options);
        }
        break;
    case nw::ObjectType::waypoint:
        if (auto* waypoint = nw::kernel::objects().get<nw::Waypoint>(object)) {
            scene = load_live_waypoint_scene(resources, *waypoint, std::filesystem::path{source}, false);
        }
        break;
    case nw::ObjectType::sound:
        if (auto* sound = nw::kernel::objects().get<nw::Sound>(object)) {
            scene = load_live_sound_scene(resources, *sound, source);
        }
        break;
    case nw::ObjectType::store:
        if (auto* store = nw::kernel::objects().get<nw::Store>(object)) {
            scene = load_live_store_scene(resources, *store, source);
        }
        break;
    case nw::ObjectType::trigger:
        if (nw::kernel::objects().valid(object)) {
            scene = std::make_unique<PreviewScene>();
        }
        break;
    default:
        return {};
    }
    if (!scene) {
        return {};
    }

    finish_standalone_model_scene(*scene, object.type, source);
    scene->root_object = object;
    scene->active_object = object;
    scene->owns_root_object = false;
    capture_object_palettes(*scene);
    return scene;
}

} // namespace nw::render::viewer
