#include "preview_scene.hpp"
#include "preview_scene_internal.hpp"

#include "preview_model_animation.hpp"
#include "preview_nwn_creature.hpp"
#include "preview_object.hpp"
#include "scene_debug.hpp"
#include "scene_lights.hpp"
#include "tile_light.hpp"
#include "visual_playback.hpp"

#include <nw/model/Mdl.hpp>
#include <nw/render/model_instance_animation.hpp>
#include <nw/render/model_instance_attachment.hpp>
#include <nw/render/nwn/nwn_animation.hpp>
#include <nw/render/particle_json.hpp>
#include <nw/render/projectile_motion.hpp>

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

bool PreviewScene::valid_object_identity(nw::ObjectHandle object) const noexcept
{
    if (!external_object_identities) { return nw::kernel::objects().valid(object); }
    return object.type != nw::ObjectType::invalid && object.id != nw::object_invalid
        && object.version != nw::ObjectHandle::max_version;
}

SceneParticleSystem::SceneParticleSystem(std::shared_ptr<const SceneParticleDefinition> data)
    : definition(std::move(data))
{
    CHECK_F(definition != nullptr, "Scene particle definition must not be null");
    system = nw::render::create_particle_system(definition->compiled.effect);
}

struct SceneParticleUpdates {
    static constexpr size_t batch_size = 64;

    const PreviewScene& scene;
    int32_t dt_ms = 0;
    std::span<SceneParticleSystem> rows;
    // Destroy/join the pool before destroying the borrowed input state.
    nw::BatchWorkerPool pool;

    SceneParticleUpdates(const PreviewScene& owner, size_t worker_count)
        : scene(owner)
        , pool(worker_count, "particles")
    {
    }

    static void run_batch(void* context, size_t batch) noexcept
    {
        auto& self = *static_cast<SceneParticleUpdates*>(context);
        const size_t begin = batch * batch_size;
        const size_t count = std::min(batch_size, self.rows.size() - begin);
        // Only this disjoint system span is mutable. The owner tables and
        // definitions remain read-only until every batch has joined.
        update_scene_particles(self.scene, self.rows.subspan(begin, count), self.dt_ms);
    }

    void update(std::span<SceneParticleSystem> systems, int32_t step_ms)
    {
        rows = systems;
        dt_ms = step_ms;
        const size_t batch_count = rows.size() / batch_size + (rows.size() % batch_size != 0);
        pool.run_batches(batch_count, &SceneParticleUpdates::run_batch, this);
    }
};

PreviewScene::PreviewScene() = default;

PreviewScene::~PreviewScene()
{
    particle_updates_.reset();
    active_object = nw::ObjectHandle{};
    if (external_object_identities || !owns_root_object || root_object.type == nw::ObjectType::invalid) {
        root_object = nw::ObjectHandle{};
        return;
    }

    if (root_object.type == nw::ObjectType::area) {
        if (auto* area = nw::kernel::objects().get<nw::Area>(root_object)) {
            area->clear();
        }
    }
    nw::kernel::objects().destroy(root_object);
    root_object = nw::ObjectHandle{};
}

void PreviewScene::invalidate_runtime_update_indices() noexcept
{
    runtime_update_indices_dirty = true;
}

void PreviewScene::rebuild_runtime_update_indices()
{
    area_object_model_indices.clear();
    area_object_model_indices.reserve(static_models.size());
    for (size_t model_index = 0; model_index < static_models.size(); ++model_index) {
        if (model_index > std::numeric_limits<uint32_t>::max()
            || model_index >= static_area_model_info.size()
            || model_index >= static_model_attachment_binding_indices.size()
            || static_model_attachment_binding_indices[model_index] != kInvalidSceneModelAttachmentBindingIndex) {
            continue;
        }
        const auto object = static_area_model_info[model_index].object;
        if (object.type == nw::ObjectType::invalid) {
            continue;
        }
        area_object_model_indices.push_back({
            .object = object,
            .model_index = static_cast<uint32_t>(model_index),
        });
    }
    std::sort(area_object_model_indices.begin(), area_object_model_indices.end(),
        [](const AreaObjectModelIndexEntry& lhs, const AreaObjectModelIndexEntry& rhs) {
            if (lhs.object != rhs.object) return lhs.object < rhs.object;
            return lhs.model_index < rhs.model_index;
        });

    attachment_owner_offsets.assign(static_models.size() + 1, 0u);
    for (const auto& binding : model_attachments) {
        const auto* owner = model_instances.get(binding.owner_instance_handle);
        if (owner && owner->render_model_index < static_models.size()) {
            ++attachment_owner_offsets[owner->render_model_index + 1];
        }
    }
    for (size_t i = 1; i < attachment_owner_offsets.size(); ++i) {
        attachment_owner_offsets[i] += attachment_owner_offsets[i - 1];
    }
    attachment_owner_binding_indices.assign(attachment_owner_offsets.back(), 0u);
    auto attachment_write = attachment_owner_offsets;
    for (size_t binding_index = 0; binding_index < model_attachments.size(); ++binding_index) {
        const auto* owner = model_instances.get(model_attachments[binding_index].owner_instance_handle);
        if (!owner || owner->render_model_index >= static_models.size()
            || binding_index > std::numeric_limits<uint32_t>::max()) {
            continue;
        }
        attachment_owner_binding_indices[attachment_write[owner->render_model_index]++] = static_cast<uint32_t>(binding_index);
    }

    local_light_owner_offsets.assign(static_models.size() + 1, 0u);
    for (const auto& light : local_lights) {
        if (light.source == SceneLocalLightSource::authored_model
            && light.model_index < static_models.size()
            && light.model_source_node_index >= 0) {
            ++local_light_owner_offsets[light.model_index + 1];
        }
    }
    for (size_t i = 1; i < local_light_owner_offsets.size(); ++i) {
        local_light_owner_offsets[i] += local_light_owner_offsets[i - 1];
    }
    local_light_owner_indices.assign(local_light_owner_offsets.back(), 0u);
    auto light_write = local_light_owner_offsets;
    for (size_t light_index = 0; light_index < local_lights.size(); ++light_index) {
        const auto& light = local_lights[light_index];
        if (light.source != SceneLocalLightSource::authored_model
            || light.model_index >= static_models.size() || light.model_source_node_index < 0
            || light_index > std::numeric_limits<uint32_t>::max()) {
            continue;
        }
        local_light_owner_indices[light_write[light.model_index]++] = static_cast<uint32_t>(light_index);
    }
    runtime_update_indices_dirty = false;
}

void add_preview_load_event(std::vector<PreviewLoadEvent>& events,
    PreviewLoadEventSeverity severity,
    std::string category,
    std::string message)
{
    events.push_back({
        .severity = severity,
        .category = std::move(category),
        .message = std::move(message),
    });
}

void append_preview_load_events(std::vector<PreviewLoadEvent>& target, std::vector<PreviewLoadEvent>& events)
{
    target.insert(target.end(),
        std::make_move_iterator(events.begin()),
        std::make_move_iterator(events.end()));
    events.clear();
}

nw::Location object_spatial_location(const nw::ObjectBase& object)
{
    return nw::kernel::objects().components().location(object.handle());
}

glm::mat4 area_object_render_placement_transform(
    nw::ObjectType type, nw::Location location, glm::vec3 scale)
{
    if (type == nw::ObjectType::creature || type == nw::ObjectType::waypoint) {
        // Area headings use +X, while NWN creature and waypoint geometry face
        // local +Y. Rotate the authored heading once at the render boundary.
        constexpr float k_epsilon = 1.0e-5f;
        if (std::abs(location.orientation.x) > k_epsilon
            || std::abs(location.orientation.y) > k_epsilon) {
            location.orientation = {
                location.orientation.y,
                -location.orientation.x,
                location.orientation.z,
            };
        } else {
            location.orientation = {0.0f, -1.0f, location.orientation.z};
        }
    }

    if (type == nw::ObjectType::sound) {
        scale *= k_sound_toolset_marker_scale;
    }

    return area_object_placement_transform(location, scale);
}

glm::mat4 object_spatial_placement(const nw::ObjectBase& object)
{
    const auto& components = nw::kernel::objects().components();
    const auto* spatial = components.find_spatial(object.handle());
    return area_object_render_placement_transform(
        object.handle().type,
        components.location(object.handle()),
        spatial ? spatial->scale : glm::vec3{1.0f});
}

glm::mat4 item_ground_transform(const AreaRenderSourceInfo& info)
{
    glm::mat4 result{1.0f};
    // Signed axis permutations keep quarter turns exact, including bounds.
    if (info.item_ground_rotation == 1) {
        result[0] = {0.0f, 0.0f, -1.0f, 0.0f};
        result[2] = {1.0f, 0.0f, 0.0f, 0.0f};
    } else if (info.item_ground_rotation == 2) {
        result[1] = {0.0f, 0.0f, 1.0f, 0.0f};
        result[2] = {0.0f, -1.0f, 0.0f, 0.0f};
    }
    result[3].z = info.item_ground_offset;
    return result;
}

void append_scene_load_events(PreviewScene& scene, std::vector<PreviewLoadEvent>& events)
{
    scene.load_report.events.insert(scene.load_report.events.end(), events.begin(), events.end());
    append_preview_load_events(scene.source_load_events, events);
}

void log_preview_warning_context()
{
    if (nw::error_context_stack) {
        LOG_F(WARNING, "\n{}", nw::get_error_context());
    }
}

void log_preview_error_context()
{
    if (nw::error_context_stack) {
        LOG_F(ERROR, "\n{}", nw::get_error_context());
    }
}

namespace {

using namespace std::string_view_literals;

uint32_t add_saturating_u32(uint32_t lhs, uint32_t rhs) noexcept
{
    const uint64_t total = static_cast<uint64_t>(lhs) + static_cast<uint64_t>(rhs);
    return total > std::numeric_limits<uint32_t>::max()
        ? std::numeric_limits<uint32_t>::max()
        : static_cast<uint32_t>(total);
}

uint32_t static_model_index_u32(size_t model_index) noexcept
{
    return model_index > std::numeric_limits<uint32_t>::max()
        ? std::numeric_limits<uint32_t>::max()
        : static_cast<uint32_t>(model_index);
}

size_t render_model_skinned_primitive_count(const nw::render::RenderModel& model) noexcept
{
    return static_cast<size_t>(std::count_if(model.primitives.begin(), model.primitives.end(), [](const auto& prim) {
        return prim.skinned;
    }));
}

size_t render_model_skin_matrix_row_count(const nw::render::ModelInstance& instance) noexcept
{
    size_t result = 0;
    for (const auto& matrices : instance.animation.skin_matrices) {
        result += matrices.size();
    }
    return result;
}

size_t valid_model_attachment_node_count(const nw::render::ModelInstance& instance) noexcept
{
    return static_cast<size_t>(std::count_if(
        instance.attachment_node_transform_valid.begin(),
        instance.attachment_node_transform_valid.end(),
        [](uint8_t valid) noexcept {
            return valid != 0u;
        }));
}

uint32_t selected_runtime_clip_index(
    const nw::render::RenderModel& model,
    const nw::render::ModelInstance* instance) noexcept
{
    if (!instance || model.animations.empty()
        || model.animations.size() > std::numeric_limits<uint32_t>::max()) {
        return std::numeric_limits<uint32_t>::max();
    }
    return instance->animation.clip % static_cast<uint32_t>(model.animations.size());
}

std::string selected_runtime_clip_name(
    const nw::render::RenderModel& model,
    uint32_t clip_index)
{
    if (clip_index == std::numeric_limits<uint32_t>::max()
        || static_cast<size_t>(clip_index) >= model.animations.size()) {
        return {};
    }
    const auto& clip = model.animations[clip_index];
    if (!clip.name.empty()) {
        return clip.name;
    }
    return fmt::format("clip {}", clip_index);
}

bool render_model_particles_match_owner(
    const SceneParticleSystem& scene_particles,
    nw::render::ModelInstanceHandle owner_handle,
    uint32_t owner_model_index) noexcept
{
    if (scene_particles.owner_model_index != owner_model_index) {
        return false;
    }
    if (owner_handle.valid() && scene_particles.owner_instance_handle.valid()
        && scene_particles.owner_instance_handle != owner_handle) {
        return false;
    }
    return true;
}

} // namespace

PreviewRuntimeModelReports build_preview_runtime_model_reports(
    const PreviewScene& scene,
    const nw::render::PreparedModelSurfaceDrawList* prepared_surfaces)
{
    PreviewRuntimeModelReports reports{};
    reports.models.reserve(scene.static_models.size());
    reports.prepared_skin_table_available = prepared_surfaces != nullptr;
    if (prepared_surfaces) {
        reports.prepared_skin_table_stats = prepared_surfaces->render_model_skins.stats;
    }

    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        const auto& model = scene.static_models[model_index];
        if (!model) {
            continue;
        }

        const auto* instance = scene.static_model_instance(model_index);
        const auto owner_model_index = static_model_index_u32(model_index);
        const auto owner_handle = model_index < scene.static_model_instance_handles.size()
            ? scene.static_model_instance_handles[model_index]
            : nw::render::ModelInstanceHandle{};

        PreviewRuntimeModelReport row{
            .owner = model->name.empty() ? std::string{"<unnamed>"} : model->name,
            .model_index = owner_model_index,
            .instance_handle_valid = owner_handle.valid(),
            .instance_present = instance != nullptr,
            .visible = instance ? instance->visible : false,
            .primitive_count = model->primitives.size(),
            .skinned_primitive_count = render_model_skinned_primitive_count(*model),
            .skin_count = model->skins.size(),
            .skeleton_count = model->skeletons.size(),
            .animation_count = model->animations.size(),
            .particle_system_count = model->particle_systems.size(),
        };

        if (instance) {
            row.selected_clip_index = selected_runtime_clip_index(*model, instance);
            row.selected_clip_name = selected_runtime_clip_name(*model, row.selected_clip_index);
            row.clip_time = instance->animation.time;
            row.animation_enabled = instance->animation.enabled;
            row.animation_backend_ready = instance->animation.backend != nullptr;
            row.animation_looping = instance->animation.looping;
            row.skin_matrix_table_count = instance->animation.skin_matrices.size();
            row.skin_matrix_row_count = render_model_skin_matrix_row_count(*instance);
            row.attachment_node_count = instance->attachment_node_world_transforms.size();
            row.valid_attachment_node_count = valid_model_attachment_node_count(*instance);
        }

        for (const auto& scene_particles : scene.particles) {
            if (!render_model_particles_match_owner(scene_particles, owner_handle, owner_model_index)) {
                continue;
            }
            ++row.scene_particle_system_count;
            row.scene_particle_emitter_count += scene_particles.system.emitters.size();
            row.scene_particle_event_count += scene_particles.definition->import.effect_events.size();
            row.scene_particle_live_particle_count += scene_particles.system.particles.core.position.size();
            row.scene_particle_max_particles_total = add_saturating_u32(
                row.scene_particle_max_particles_total,
                scene_particles.definition->compiled.effect.max_particles_total);
            for (const auto& emitter : scene_particles.system.emitters) {
                if (emitter.active) {
                    ++row.scene_particle_active_emitter_count;
                }
            }
        }

        ++reports.render_model_count;
        if (row.skinned_primitive_count > 0) {
            ++reports.skinned_model_count;
        }
        if (row.animation_count > 0) {
            ++reports.animated_model_count;
        }
        if (row.animation_enabled) {
            ++reports.animation_enabled_model_count;
        }
        if (row.animation_backend_ready) {
            ++reports.animation_backend_ready_model_count;
        }
        reports.skin_matrix_row_count += row.skin_matrix_row_count;
        reports.scene_particle_system_count += row.scene_particle_system_count;
        reports.scene_particle_emitter_count += row.scene_particle_emitter_count;
        reports.scene_particle_live_particle_count += row.scene_particle_live_particle_count;
        reports.models.push_back(std::move(row));
    }

    return reports;
}

Lighting studio_preview_lighting()
{
    Lighting result{};
    result.ambient = glm::vec3{0.16f, 0.16f, 0.18f};
    result.key_direction = glm::normalize(glm::vec3{-0.42f, 0.72f, 0.55f});
    result.key_color = glm::vec3{1.0f, 0.96f, 0.90f};
    result.key_intensity = 1.75f;
    result.fill_direction = glm::normalize(glm::vec3{0.65f, 0.58f, 0.25f});
    result.fill_color = glm::vec3{0.55f, 0.66f, 0.85f};
    result.fill_intensity = 0.38f;
    result.rim_direction = glm::normalize(glm::vec3{0.25f, -0.78f, 0.42f});
    result.rim_color = glm::vec3{0.78f, 0.88f, 1.0f};
    result.rim_intensity = 0.28f;
    return result;
}

LightingSpace studio_preview_lighting_space() noexcept
{
    return LightingSpace::camera_relative;
}

namespace {

bool model_has_animation(const nw::model::Mdl& mdl, std::string_view animation)
{
    const auto* current = &mdl;
    while (current) {
        if (current->model.find_animation(animation) != nullptr) {
            return true;
        }
        current = current->model.supermodel.get();
    }
    return false;
}

std::string_view find_first_animation(const nw::model::Mdl& mdl, std::initializer_list<std::string_view> names)
{
    for (const auto name : names) {
        if (model_has_animation(mdl, name)) {
            return name;
        }
    }
    return {};
}

} // namespace

std::string_view preferred_model_animation_name(const nw::model::Mdl& mdl, PreferredModelAnimationContext context)
{
    switch (mdl.model.classification) {
    case nw::model::ModelClass::character: {
        for (const auto& name : creature_animations()[CreatureMotion::idle].clips) {
            if (model_has_animation(mdl, name)) { return name; }
        }
        return {};
    }
    case nw::model::ModelClass::door: {
        if (auto animation = find_first_animation(mdl, {"closed", "opened1", "open"}); !animation.empty()) {
            return animation;
        }
        break;
    }
    case nw::model::ModelClass::effect:
    case nw::model::ModelClass::item:
    case nw::model::ModelClass::tile:
    case nw::model::ModelClass::gui:
    case nw::model::ModelClass::invalid:
        break;
    }

    switch (context) {
    case PreferredModelAnimationContext::sequence_effect:
        if (auto animation = find_first_animation(mdl, {"default", "on", "cast01", "impact", "pause1"}); !animation.empty()) {
            return animation;
        }
        break;
    case PreferredModelAnimationContext::particle_preview:
        if (auto animation = find_first_animation(mdl, {"default", "on", "impact", "opened1", "open", "equip"}); !animation.empty()) {
            return animation;
        }
        break;
    case PreferredModelAnimationContext::hold:
        if (auto animation = find_first_animation(mdl, {"default", "pause1", "on", "impact"}); !animation.empty()) {
            return animation;
        }
        break;
    }

    if (!mdl.model.animations.empty() && mdl.model.animations.front()) {
        return mdl.model.animations.front()->name;
    }
    return {};
}

PreviewSceneLoadOptions default_preview_scene_load_options()
{
    return {};
}

Bounds transform_bounds(const Bounds& bounds, const glm::mat4& transform)
{
    const std::array<glm::vec3, 8> corners{
        glm::vec3{bounds.min.x, bounds.min.y, bounds.min.z},
        glm::vec3{bounds.max.x, bounds.min.y, bounds.min.z},
        glm::vec3{bounds.min.x, bounds.max.y, bounds.min.z},
        glm::vec3{bounds.max.x, bounds.max.y, bounds.min.z},
        glm::vec3{bounds.min.x, bounds.min.y, bounds.max.z},
        glm::vec3{bounds.max.x, bounds.min.y, bounds.max.z},
        glm::vec3{bounds.min.x, bounds.max.y, bounds.max.z},
        glm::vec3{bounds.max.x, bounds.max.y, bounds.max.z},
    };

    Bounds result{
        .min = glm::vec3{std::numeric_limits<float>::max()},
        .max = glm::vec3{std::numeric_limits<float>::lowest()},
    };
    for (const auto& corner : corners) {
        const glm::vec3 transformed = glm::vec3(transform * glm::vec4(corner, 1.0f));
        result.min = glm::min(result.min, transformed);
        result.max = glm::max(result.max, transformed);
    }
    return result;
}

std::optional<Bounds> live_particle_bounds(const std::vector<SceneParticleSystem>& particles)
{
    Bounds result{};
    bool first = true;
    for (const auto& scene_particles : particles) {
        const auto& core = scene_particles.system.particles.core;
        for (size_t i = 0; i < core.position.size(); ++i) {
            const glm::vec3 half_extent{
                std::max(core.size_x[i], 0.001f),
                std::max(core.size_y[i], 0.001f),
                std::max(std::max(core.size_x[i], core.size_y[i]), 0.001f),
            };
            const glm::vec3 min = core.position[i] - half_extent;
            const glm::vec3 max = core.position[i] + half_extent;
            if (first) {
                result = Bounds{.min = min, .max = max};
                first = false;
            } else {
                result.min = glm::min(result.min, min);
                result.max = glm::max(result.max, max);
            }
        }
    }

    if (first) {
        return std::nullopt;
    }
    return result;
}

const nw::render::ModelInstance* scene_particle_owner_instance(
    const PreviewScene& scene,
    const SceneParticleSystem& scene_particles) noexcept
{
    if (!scene_particles.owner_instance_handle.valid()) {
        return nullptr;
    }
    const auto* instance = scene.model_instances.get(scene_particles.owner_instance_handle);
    if (!instance) {
        return nullptr;
    }
    if (instance->render_model_index != scene_particles.owner_model_index) {
        return nullptr;
    }
    return instance;
}

const nw::render::ModelInstance* scene_particle_attachment_owner_instance(
    const PreviewScene& scene,
    const nw::render::ParticleEmitterAttachmentBinding& binding) noexcept
{
    if (!binding.owner_instance_handle.valid()) {
        return nullptr;
    }
    const auto* instance = scene.model_instances.get(binding.owner_instance_handle);
    if (!instance) {
        return nullptr;
    }
    if (instance->render_model_index != binding.owner_model_index) {
        return nullptr;
    }
    return instance;
}

bool scene_particle_owner_visible(const PreviewScene& scene, const SceneParticleSystem& scene_particles) noexcept
{
    if (scene_particles.owner_instance_handle.valid()) {
        const auto* instance = scene_particle_owner_instance(scene, scene_particles);
        return instance && instance->visible;
    }
    return true;
}

bool scene_particle_common_attachment_world_transform(
    const nw::render::ModelInstance* instance,
    nw::render::ModelAttachmentPointIndex attachment_point,
    glm::mat4& out_transform) noexcept
{
    if (!instance
        || attachment_point == nw::render::kInvalidModelAttachmentPointIndex
        || attachment_point >= instance->attachment_node_world_transforms.size()
        || attachment_point >= instance->attachment_node_transform_valid.size()
        || instance->attachment_node_transform_valid[attachment_point] == 0u) {
        return false;
    }

    out_transform = instance->attachment_node_world_transforms[attachment_point];
    return true;
}

const nw::render::ParticleEmitterAttachmentBinding* scene_particle_emitter_attachment(
    const SceneParticleSystem& scene_particles,
    size_t init_index) noexcept
{
    if (init_index >= scene_particles.system.emitter_attachments.size()) {
        return nullptr;
    }
    const auto& binding = scene_particles.system.emitter_attachments[init_index];
    if (binding.emitter == nw::render::kInvalidModelNodeIndex
        || binding.emitter >= scene_particles.system.emitters.size()) {
        return nullptr;
    }
    return &binding;
}

void build_scene_particle_emitter_attachments(SceneParticleSystem& scene_particles)
{
    scene_particles.system.emitter_attachments.clear();
    const size_t count = std::min(scene_particles.definition->compiled.effect.emitters.size(), scene_particles.system.emitters.size());
    scene_particles.system.emitter_attachments.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const auto& attachment = scene_particles.definition->compiled.effect.emitters[i].attachment;
        if (i >= scene_particles.system.emitters.size() || i >= nw::render::kInvalidModelNodeIndex) {
            scene_particles.system.emitter_attachments.push_back(nw::render::ParticleEmitterAttachmentBinding{});
            continue;
        }

        scene_particles.system.emitter_attachments.push_back(nw::render::ParticleEmitterAttachmentBinding{
            .emitter = static_cast<uint32_t>(i),
            .owner_instance_handle = scene_particles.owner_instance_handle,
            .owner_model_index = scene_particles.owner_model_index,
            .emitter_attachment_point = attachment.emitter_attachment_point,
            .target_attachment_point = attachment.target_attachment_point,
        });
    }
}

void sync_scene_particle_emitters(
    const PreviewScene& scene,
    SceneParticleSystem& scene_particles,
    bool reset_previous_positions = false)
{
    if (!scene_particles.owner_instance_handle.valid()) {
        return;
    }

    // Resolve directly into emitter state; no other consumer needs an attachment frame copy.
    const size_t count = std::min(
        scene_particles.definition->compiled.effect.emitters.size(),
        scene_particles.system.emitters.size());
    for (size_t i = 0; i < count; ++i) {
        const auto& attachment = scene_particles.definition->compiled.effect.emitters[i].attachment;
        const auto* binding = scene_particle_emitter_attachment(scene_particles, i);
        const auto* attachment_owner = binding
            ? scene_particle_attachment_owner_instance(scene, *binding)
            : scene_particle_owner_instance(scene, scene_particles);
        const auto* root_owner = attachment_owner ? attachment_owner : scene_particle_owner_instance(scene, scene_particles);
        const glm::mat4 emitter_root = root_owner ? root_owner->root_transform : glm::mat4{1.0f};
        const auto emitter_attachment_point = binding
            ? binding->emitter_attachment_point
            : attachment.emitter_attachment_point;
        const auto target_attachment_point = binding
            ? binding->target_attachment_point
            : attachment.target_attachment_point;
        auto& emitter = scene_particles.system.emitters[binding ? binding->emitter : i];

        const glm::vec3 previous_position = glm::vec3(emitter.world_transform[3]);
        if (!scene_particle_common_attachment_world_transform(
                attachment_owner, emitter_attachment_point, emitter.world_transform)) {
            if (attachment.has_default_transform) {
                emitter.world_transform = emitter_root * attachment.default_transform;
            } else {
                emitter.world_transform = emitter_root;
                if (attachment.has_default_position) {
                    emitter.world_transform *= glm::translate(glm::mat4{1.0f}, attachment.default_position);
                }
                if (attachment.has_default_orientation) {
                    emitter.world_transform *= glm::mat4_cast(attachment.default_orientation);
                }
            }
        }
        if (reset_previous_positions) {
            emitter.prev_world_pos = glm::vec3(emitter.world_transform[3]);
        } else if (previous_position == glm::vec3{0.0f} && emitter.prev_world_pos == glm::vec3{0.0f}) {
            emitter.prev_world_pos = glm::vec3(emitter.world_transform[3]);
        }

        glm::mat4 target_transform{1.0f};
        if (scene_particle_common_attachment_world_transform(
                attachment_owner, target_attachment_point, target_transform)) {
            emitter.target_point = glm::vec3(target_transform[3]);
        } else if (attachment.has_default_target_offset) {
            emitter.target_point = glm::vec3(emitter_root * glm::vec4(attachment.default_target_offset, 1.0f));
        }
    }
}

nw::model::ParticleImportResult model_asset_particle_import(
    const nw::render::ModelAssetParticleSystem& particles)
{
    nw::model::ParticleImportResult import{};
    import.effect = particles.effect;
    if (import.effect.name.empty()) {
        import.effect.name = particles.name;
    }
    import.effect_events.reserve(particles.effect_events.size());
    for (const auto& event : particles.effect_events) {
        import.effect_events.push_back({
            .time = event.time,
            .burst_count = event.burst_count,
        });
    }
    return import;
}

std::string_view render_model_selected_particle_animation_name(
    const nw::render::RenderModel& model,
    const nw::render::ModelInstance* instance) noexcept
{
    if (!instance || model.animations.empty()) {
        return {};
    }

    const uint32_t clip = instance->animation.clip % static_cast<uint32_t>(model.animations.size());
    return model.animations[clip].name;
}

bool render_model_has_particle_animation(
    const nw::render::RenderModel& model,
    std::string_view selected_animation_name) noexcept
{
    return !selected_animation_name.empty()
        && std::any_of(model.particle_systems.begin(), model.particle_systems.end(),
            [selected_animation_name](const nw::render::ModelAssetParticleSystem& particles) {
                return !particles.effect.emitters.empty()
                    && particles.animation_name == selected_animation_name;
            });
}

void append_render_model_particle_systems(
    PreviewScene& scene,
    const std::shared_ptr<nw::render::RenderModel>& model,
    nw::render::ModelInstanceHandle owner_handle,
    uint32_t owner_model_index,
    std::string_view selected_animation_name)
{
    if (model->particle_systems.empty()) { return; }
    if (!scene.particle_definitions.contains(model.get())) {
        absl::erase_if(scene.particle_definitions, [](const auto& entry) {
            return entry.second.owner.expired();
        });
    }
    auto& cached = scene.particle_definitions[model.get()];
    if (cached.owner.expired()) {
        cached.owner = model;
        cached.definitions.clear();
    }
    cached.definitions.resize(model->particle_systems.size());

    const bool use_animation_particles = render_model_has_particle_animation(*model, selected_animation_name);
    for (size_t payload_index = 0; payload_index < model->particle_systems.size(); ++payload_index) {
        const auto& particle_system = model->particle_systems[payload_index];
        const bool selected = use_animation_particles
            ? particle_system.animation_name == selected_animation_name
            : particle_system.animation_name.empty();
        if (particle_system.effect.emitters.empty() || !selected) {
            continue;
        }
        auto definition = cached.definitions[payload_index].lock();
        if (!definition) {
            auto data = std::make_shared<SceneParticleDefinition>();
            data->import = model_asset_particle_import(particle_system);
            data->compiled = nw::render::compile_particle_effect(data->import.effect);
            definition = std::move(data);
            cached.definitions[payload_index] = definition;
        }
        auto& scene_particles = scene.particles.emplace_back(std::move(definition));
        scene_particles.owner_model_index = owner_model_index;
        scene_particles.owner_instance_handle = owner_handle;
        scene_particles.particle_animation_length = particle_system.animation_length;
        nw::render::apply_particle_attachment_defaults(scene_particles.system);
        build_scene_particle_emitter_attachments(scene_particles);
        scene_particles.owner_visible_last = scene_particle_owner_visible(scene, scene_particles);
        if (!scene_particles.owner_visible_last) {
            for (auto& emitter : scene_particles.system.emitters) {
                emitter.active = false;
            }
        }
        sync_scene_particle_emitters(scene, scene_particles, true);
        nw::render::build_particle_render_packets(scene_particles.system);
    }
}

void PreviewScene::rebuild_particles(std::string_view animation_name)
{
    sync_model_instance_runtime_state(*this);

    particles.clear();
    particle_definitions.clear();
    size_t render_model_particle_count = 0;
    for (const auto& model : static_models) {
        if (model) {
            render_model_particle_count += model->particle_systems.size();
        }
    }
    particles.reserve(render_model_particle_count);

    for (size_t model_index = 0; model_index < static_models.size(); ++model_index) {
        const auto& model = static_models[model_index];
        if (!model || model_index > std::numeric_limits<uint32_t>::max()
            || model_index >= static_model_instance_handles.size()) {
            continue;
        }
        append_render_model_particle_systems(
            *this,
            model,
            static_model_instance_handles[model_index],
            static_cast<uint32_t>(model_index),
            animation_name.empty()
                ? render_model_selected_particle_animation_name(*model, static_model_instance(model_index))
                : animation_name);
    }

    if (!load_report.source.empty() || !load_report.kind.empty()) {
        rebuild_load_report(load_report.source, load_report.kind);
    }
}

void PreviewScene::rebuild_model_particles(
    std::span<const uint32_t> model_indices)
{
    if (model_indices.empty()) return;

    const auto selected = [this, model_indices](uint32_t model_index) {
        return model_index < static_models.size()
            && std::find(model_indices.begin(), model_indices.end(), model_index)
            != model_indices.end();
    };
    particles.erase(
        std::remove_if(particles.begin(), particles.end(),
            [&selected](const SceneParticleSystem& row) {
                return selected(row.owner_model_index);
            }),
        particles.end());

    size_t source_particle_count = 0;
    for (size_t input_index = 0; input_index < model_indices.size(); ++input_index) {
        const uint32_t model_index = model_indices[input_index];
        const auto previous_end
            = model_indices.begin() + static_cast<std::ptrdiff_t>(input_index);
        if (model_index >= static_models.size()
            || std::find(model_indices.begin(), previous_end, model_index)
                != previous_end
            || !static_models[model_index]) {
            continue;
        }
        source_particle_count += static_models[model_index]->particle_systems.size();
    }
    particles.reserve(particles.size() + source_particle_count);

    for (size_t input_index = 0; input_index < model_indices.size(); ++input_index) {
        const uint32_t model_index = model_indices[input_index];
        const auto previous_end
            = model_indices.begin() + static_cast<std::ptrdiff_t>(input_index);
        if (model_index >= static_models.size()
            || std::find(model_indices.begin(), previous_end, model_index)
                != previous_end
            || model_index >= static_model_instance_handles.size()) {
            continue;
        }
        const auto& model = static_models[model_index];
        if (!model) continue;
        append_render_model_particle_systems(
            *this,
            model,
            static_model_instance_handles[model_index],
            model_index,
            render_model_selected_particle_animation_name(
                *model, static_model_instance(model_index)));
    }
}

// A distance emitter can travel around a stationary target through animated
// parents. Sample those paths once, without keeping a skeleton per burst.
std::vector<glm::vec3> prepare_emitter_paths(const model::Mdl& mdl, const model::Animation& animation,
    std::span<ParticleEmitterDef> emitters)
{
    if (std::ranges::none_of(emitters, [](const auto& e) {
            return e.emission.metric == ParticleSpawnMetric::per_distance;
        })) { return {}; }
    // Keep at most 4096 positions per recipe. Oversize or incomplete clips
    // use the imported static transforms.
    const float steps = std::ceil(animation.length * 60.f);
    if (!(steps >= 1.f && steps < 4096.f) || emitters.size() > 4096 / (size_t(steps) + 1)) { return {}; }
    std::vector<int32_t> nodes;
    const auto rig = nwn::build_nwn_skeleton(mdl, nodes);
    if (rig.joints.empty()) { return {}; }
    const auto clip = nwn::build_nwn_clip(animation, rig, 0, 1.f);
    if (std::ranges::none_of(clip.tracks, [](const auto& t) {
            return t.translations.size() > 1 || t.rotations.size() > 1 || t.scales.size() > 1;
        })) { return {}; }
    std::vector<uint32_t> joints;
    for (const auto& emitter : emitters) {
        const auto node = emitter.attachment.emitter_attachment_point;
        if (node >= rig.node_to_joint.size() || rig.node_to_joint[node] < 0) { return {}; }
        joints.push_back(static_cast<uint32_t>(rig.node_to_joint[node]));
    }
    Pose pose;
    std::vector<glm::vec3> samples;
    samples.reserve((size_t(steps) + 1) * joints.size());
    for (size_t i = 0; i <= size_t(steps); ++i) {
        if (!sample_clip(rig, clip, animation.length * (float(i) / steps), pose, false)) { return {}; }
        build_model_matrices(rig, pose);
        for (const auto joint : joints) {
            const glm::vec3 position{pose.model[joint][3]};
            if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) { return {}; }
            samples.push_back(position);
        }
    }

    // The importer has no motion data and budgets four metres. A single
    // orbit can travel farther before even the first particle dies.
    for (size_t i = 0; i < emitters.size(); ++i) {
        auto& emitter = emitters[i];
        if (emitter.emission.metric != ParticleSpawnMetric::per_distance) { continue; }
        float peak = emitter.emission.rate;
        for (const auto& key : emitter.emission.rate_over_time.keys) {
            peak = std::max(peak, key.value);
        }
        float distance = 0.f;
        for (size_t j = i + emitters.size(); j < samples.size(); j += emitters.size()) {
            distance += glm::distance(samples[j], samples[j - emitters.size()]);
        }
        const float budget = std::ceil(peak * distance);
        if (budget > float(emitter.max_particles)) {
            emitter.max_particles = uint32_t(std::min(budget, float(kMaxCompiledParticlesPerEmitter)));
        }
    }
    return samples;
}

static void update_visual(const PreviewScene& scene, SceneParticleSystem& row, float dt)
{
    auto& playback = *row.playback;
    const float from = row.animation_time;
    if (from >= playback.duration && row.system.particles.core.position.empty()) { return; }
    if (from < playback.duration) {
        const float until = std::min(playback.duration, from + dt);
        if (playback.cast_key == UINT64_MAX) {
            const auto& recipe = scene.visual_recipes.at(playback.visual);
            const float t = until / playback.duration;
            if (playback.traveling) {
                if (playback.target.type != ObjectType::area) {
                    playback.destination = visual_anchor(scene, playback.target, recipe.target_socket, playback.destination);
                }
                const auto position = recipe.burst_up
                    ? projectile_bezier(playback.origin, playback.control, playback.destination, t)
                    : glm::mix(playback.origin, playback.destination, t);
                position_visual_emitters(row.system, recipe.emitter_positions, glm::translate(glm::mat4{1.0f}, position), t, false);
            } else if (!recipe.emitter_positions.empty()) {
                position_visual_emitters(row.system, recipe.emitter_positions, glm::translate(glm::mat4{1.0f}, playback.origin), t, false);
            }
        }
        model::apply_particle_import_events(row.definition->import, row.system, from, until, playback.duration, from == 0.0f);
        tick_particle_system(row.system, until - from);
        row.animation_time = until;
        dt = std::max(0.0f, from + dt - playback.duration);
        if (until >= playback.duration) {
            for (auto& emitter : row.system.emitters) {
                emitter.active = false;
            }
        }
    }
    // After arrival existing sparks finish their lives without respawning.
    if (dt > 0.0f) { tick_particle_system(row.system, dt); }
    build_particle_render_packets(row.system);
}

// Hand effects must see this frame's sampled pose. Advance them only by
// elapsed simulation time, even if a paused frame is rendered repeatedly.
void update_cast_particles(const PreviewScene& scene, std::span<SceneParticleSystem> particles, std::vector<LocalLight>& lights)
{
    lights.clear();
    if (scene.cast_recipes.empty()) { return; }
    for (auto& row : particles) {
        if (!row.playback || row.playback->cast_key == UINT64_MAX) { continue; }
        const auto& playback = *row.playback;
        const auto& phases = scene.cast_recipes.at(playback.cast_key);
        const auto& recipe = playback.releasing ? phases.cast : phases.conjure;
        glm::mat4 hand{1.0f};
        if (!visual_anchor_transform(scene, playback.target, recipe.target_socket, hand)) { continue; }
        const auto tuning = scene_local_light_tuning(scene);
        const float fade = phases.follow_through > 0.f && playback.releasing
            ? glm::smoothstep(0.f, std::min(0.15f, phases.follow_through), playback.duration - playback.stage_time)
            : 1.f;
        for (const auto& source : recipe.lights) {
            auto light = source.base;
            if (!source.colors.empty() && recipe.duration > 0.f) {
                light.color = render::detail::sample_keys(source.colors, std::fmod(playback.stage_time, recipe.duration), InterpolationMode::linear);
            }
            light.position = glm::vec3{hand * glm::vec4{light.position, 1.0f}};
            light.intensity *= tuning.intensity_scale * fade;
            light.radius *= tuning.radius_scale;
            lights.push_back(light);
        }
        const float dt = playback.stage_time - row.animation_time;
        if (dt <= 0.0f) { continue; }
        position_visual_emitters(row.system, recipe.emitter_positions, hand, playback.stage_time / playback.duration, row.animation_time == 0.0f);
        update_visual(scene, row, dt);
        if (fade < 1.f) {
            for (auto& packet : row.system.render_packets.packets) {
                packet.opacity_scale *= fade;
            }
        }
    }
}

void update_scene_particles(const PreviewScene& scene,
    std::span<SceneParticleSystem> particles, int32_t dt_ms)
{
    const float dt = std::max(0.0f, static_cast<float>(dt_ms) * 0.001f);
    for (auto& scene_particles : particles) {
        if (scene_particles.playback && !scene_particles.playback->persistent) {
            if (dt > 0.0f && scene_particles.playback->cast_key == UINT64_MAX) { update_visual(scene, scene_particles, dt); }
            continue;
        }
        const bool owner_visible = scene_particle_owner_visible(scene, scene_particles);
        if (owner_visible && !scene_particles.owner_visible_last) {
            for (auto& emitter : scene_particles.system.emitters) {
                emitter.active = true;
            }
            sync_scene_particle_emitters(scene, scene_particles, true);
        }
        float current_time = scene_particles.animation_time;
        bool has_animation_time = false;
        float animation_length = 0.0f;
        if (owner_visible && scene_particles.particle_animation_length > 0.0f) {
            current_time = std::fmod(scene_particles.animation_time + dt, scene_particles.particle_animation_length);
            if (current_time < 0.0f) {
                current_time += scene_particles.particle_animation_length;
            }
            has_animation_time = true;
            animation_length = scene_particles.particle_animation_length;
        }
        if (has_animation_time) {
            nw::model::apply_particle_import_events(scene_particles.definition->import,
                scene_particles.system,
                scene_particles.animation_time,
                current_time,
                animation_length,
                !scene_particles.animation_time_initialized);
            scene_particles.animation_time = current_time;
            scene_particles.animation_time_initialized = true;
            for (auto& emitter : scene_particles.system.emitters) {
                emitter.time = current_time;
            }
        }
        if (scene_particles.playback) {
            const auto& playback = *scene_particles.playback;
            const auto& recipe = scene.attached_recipes.at(playback.visual);
            glm::mat4 root{1.0f};
            if (visual_anchor_transform(scene, playback.target, recipe.target_socket, root)) {
                position_visual_emitters(scene_particles.system, recipe.emitter_positions, root, current_time / recipe.duration, false);
            }
        } else if (owner_visible) {
            sync_scene_particle_emitters(scene, scene_particles);
        }
        std::vector<bool> hidden_emitter_active;
        if (!owner_visible) {
            hidden_emitter_active.reserve(scene_particles.system.emitters.size());
            for (auto& emitter : scene_particles.system.emitters) {
                hidden_emitter_active.push_back(emitter.active);
                emitter.active = false;
            }
        }
        nw::render::tick_particle_system(scene_particles.system, dt);
        if (!owner_visible) {
            for (size_t i = 0; i < hidden_emitter_active.size() && i < scene_particles.system.emitters.size(); ++i) {
                scene_particles.system.emitters[i].active = hidden_emitter_active[i];
            }
        }
        scene_particles.owner_visible_last = owner_visible;
        nw::render::build_particle_render_packets(scene_particles.system);
    }
}

void PreviewScene::update(int32_t dt_ms)
{
    if (particles.size() < 16 * SceneParticleUpdates::batch_size) {
        update_scene_particles(*this, particles, dt_ms);
        return;
    }
    if (!particle_updates_) {
        const size_t worker_count = std::min(size_t{4}, size_t{std::thread::hardware_concurrency()});
        if (worker_count < 2) {
            update_scene_particles(*this, particles, dt_ms);
            return;
        }
        particle_updates_ = std::make_unique<SceneParticleUpdates>(*this, worker_count);
    }
    particle_updates_->update(particles, dt_ms);
}

void PreviewScene::set_particle_target_point(
    nw::render::ModelInstanceHandle owner_handle, uint32_t owner_model_index, const glm::vec3& target_point)
{
    for (auto& scene_particles : particles) {
        if (scene_particles.owner_instance_handle != owner_handle
            || scene_particles.owner_model_index != owner_model_index) {
            continue;
        }
        for (auto& emitter : scene_particles.system.emitters) {
            emitter.target_point = target_point;
        }
    }
}

Bounds PreviewScene::current_bounds() const
{
    if (static_models.empty()) {
        if (auto particle_bounds = live_particle_bounds(particles)) {
            return *particle_bounds;
        }
    }

    Bounds result{};
    bool first = true;
    for (size_t model_index = 0; model_index < static_models.size(); ++model_index) {
        const auto& model = static_models[model_index];
        if (!model) continue;
        auto current = model->bounds;
        if (model_index < static_model_instance_handles.size()) {
            if (const auto* instance = model_instances.get(static_model_instance_handles[model_index])) {
                current = instance->current_bounds;
            }
        }
        if (first) {
            result = current;
            first = false;
        } else {
            result.min = glm::min(result.min, current.min);
            result.max = glm::max(result.max, current.max);
        }
    }
    return first ? bounds : result;
}

bool render_model_contains_water(const nw::render::RenderModel& model) noexcept
{
    for (const auto& material : model.materials) {
        if (material.alpha_mode == nw::render::MaterialMode::water) {
            return true;
        }
    }
    return false;
}

nw::render::ModelInstanceShadowSummary render_model_shadow_summary(const nw::render::RenderModel& model) noexcept
{
    const auto summary = model.shadow.valid
        ? model.shadow
        : nw::render::summarize_render_model_shadows(model);

    nw::render::ModelInstanceShadowSummary result{};
    result.bounds = summary.bounds;
    result.caster_count = summary.caster_count;
    result.casts_shadow = summary.casts_shadow;
    return result;
}

nw::render::ModelInstanceShadowSummary render_model_shadow_summary(
    const nw::render::RenderModel& model,
    const Bounds& world_bounds) noexcept
{
    auto result = render_model_shadow_summary(model);
    result.bounds = world_bounds;
    return result;
}

static std::span<const nw::render::ModelSocket> scene_model_sockets(
    const PreviewScene& scene,
    nw::render::ModelInstanceHandle handle,
    const nw::render::ModelInstance& instance) noexcept
{
    if (instance.render_model_index < scene.static_models.size()
        && instance.render_model_index < scene.static_model_instance_handles.size()
        && scene.static_model_instance_handles[instance.render_model_index] == handle) {
        const auto& model = scene.static_models[instance.render_model_index];
        if (model) {
            return model->sockets;
        }
    }
    return {};
}

nw::render::ModelInstance make_common_render_model_instance(
    const nw::render::RenderModel& model, size_t model_index)
{
    nw::render::ModelInstance result{};
    result.visible = true;
    result.root_transform = glm::mat4{1.0f};
    result.current_bounds = model.bounds;
    result.shadow = render_model_shadow_summary(model, result.current_bounds);
    result.render_model_index = static_cast<uint32_t>(
        std::min<size_t>(model_index, std::numeric_limits<uint32_t>::max()));
    result.scene_animation_enabled = !model.animations.empty();
    result.animation.enabled = !model.animations.empty() && !model.skeletons.empty();
    nw::render::publish_render_model_static_node_world_transforms(result, model);
    return result;
}

static bool sync_model_runtime_row(PreviewScene& scene, uint32_t model_index)
{
    if (model_index >= scene.static_models.size()) {
        return false;
    }
    const auto& model = scene.static_models[model_index];
    auto* instance = scene.static_model_instance(model_index);
    if (!model || !instance) {
        return false;
    }
    if (!instance->scene_animation_enabled && scene.area_render_scene
        && model_index < scene.static_area_model_info.size()
        && scene.static_area_model_info[model_index].static_candidate) {
        // Static roots can move through explicit runtime publication as well
        // as area edits. Rebuild their retained submission payloads next time.
        scene.area_render_scene->surface_batch_cache().valid = false;
    }
    if (!instance->animation.enabled) {
        nw::render::publish_render_model_static_node_world_transforms(*instance, *model);
    }
    instance->current_bounds = transform_bounds(model->bounds, instance->root_transform);
    instance->shadow = render_model_shadow_summary(*model, instance->current_bounds);
    return true;
}

PreviewSceneRuntimeSyncStats sync_model_instance_runtime_state(PreviewScene& scene)
{
    PreviewSceneRuntimeSyncStats stats{};
    for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
        stats.render_model_count += sync_model_runtime_row(
            scene, static_cast<uint32_t>(model_index));
    }

    auto& attachment_inputs = scene.attachment_transform_inputs;
    auto& attachment_outputs = scene.attachment_transform_outputs;
    attachment_inputs.clear();
    attachment_inputs.reserve(scene.model_attachments.size());
    for (const auto& binding : scene.model_attachments) {
        auto* child_instance = scene.model_instances.get(binding.child_instance_handle);
        const auto* owner_instance = scene.model_instances.get(binding.owner_instance_handle);
        if (child_instance) {
            ++stats.render_model_attachment_binding_count;
        }
        attachment_inputs.push_back(nw::render::ModelAttachmentRootTransformInput{
            .owner_instance = owner_instance,
            .owner_sockets = owner_instance
                ? scene_model_sockets(scene, binding.owner_instance_handle, *owner_instance)
                : std::span<const nw::render::ModelSocket>{},
            .child_sockets = child_instance
                ? scene_model_sockets(scene, binding.child_instance_handle, *child_instance)
                : std::span<const nw::render::ModelSocket>{},
            .owner_socket_index = binding.owner_socket_index,
            .child_source_socket_index = binding.child_source_socket_index,
            .child_local_transform = binding.child_local_transform,
            .child_root_bind_translation = binding.child_root_bind_translation,
            .child_local_scale = binding.child_local_scale,
            .orientation = binding.orientation,
            .source_offset = binding.source_offset,
        });
    }

    attachment_outputs.resize(attachment_inputs.size());
    nw::render::build_model_attachment_root_transforms(attachment_inputs, attachment_outputs);
    for (size_t i = 0; i < attachment_outputs.size(); ++i) {
        auto* instance = scene.model_instances.get(scene.model_attachments[i].child_instance_handle);
        if (!instance) {
            continue;
        }
        if (!attachment_outputs[i].valid) {
            ++stats.render_model_attachment_root_failed_count;
            continue;
        }

        instance->root_transform = attachment_outputs[i].root_transform;
        if (instance->render_model_index < scene.static_models.size()) {
            const auto& model = scene.static_models[instance->render_model_index];
            if (model) {
                if (!instance->animation.enabled) {
                    nw::render::publish_render_model_static_node_world_transforms(*instance, *model);
                }
                instance->current_bounds = transform_bounds(model->bounds, instance->root_transform);
                instance->shadow = render_model_shadow_summary(*model, instance->current_bounds);
            }
            ++stats.render_model_attachment_root_resolved_count;
        }
    }
    return stats;
}

PreviewSceneRuntimeSyncStats sync_model_instance_runtime_state(
    PreviewScene& scene, std::span<const uint32_t> root_model_indices)
{
    PreviewSceneRuntimeSyncStats stats{};
    if (root_model_indices.empty()) {
        return stats;
    }
    if (scene.runtime_update_indices_dirty) {
        scene.rebuild_runtime_update_indices();
    }

    auto& models = scene.runtime_sync_model_scratch;
    models.clear();
    models.reserve(root_model_indices.size());
    for (const uint32_t model_index : root_model_indices) {
        if (model_index >= scene.static_models.size()
            || (model_index < scene.static_model_attachment_binding_indices.size()
                && scene.static_model_attachment_binding_indices[model_index]
                    != kInvalidSceneModelAttachmentBindingIndex)
            || std::find(models.begin(), models.end(), model_index) != models.end()) {
            continue;
        }
        models.push_back(model_index);
    }

    size_t frontier_begin = 0;
    while (frontier_begin < models.size()) {
        const size_t frontier_end = models.size();
        for (size_t i = frontier_begin; i < frontier_end; ++i) {
            stats.render_model_count += sync_model_runtime_row(scene, models[i]);
        }

        auto& inputs = scene.attachment_transform_inputs;
        auto& outputs = scene.attachment_transform_outputs;
        auto& bindings = scene.runtime_sync_binding_scratch;
        inputs.clear();
        bindings.clear();
        for (size_t i = frontier_begin; i < frontier_end; ++i) {
            const uint32_t owner_model_index = models[i];
            if (owner_model_index + 1 >= scene.attachment_owner_offsets.size()) {
                continue;
            }
            const size_t begin = scene.attachment_owner_offsets[owner_model_index];
            const size_t end = scene.attachment_owner_offsets[owner_model_index + 1];
            for (size_t offset = begin; offset < end; ++offset) {
                const uint32_t binding_index = scene.attachment_owner_binding_indices[offset];
                if (binding_index >= scene.model_attachments.size()) {
                    continue;
                }
                const auto& binding = scene.model_attachments[binding_index];
                auto* child_instance = scene.model_instances.get(binding.child_instance_handle);
                const auto* owner_instance = scene.model_instances.get(binding.owner_instance_handle);
                if (!child_instance || !owner_instance
                    || child_instance->render_model_index >= scene.static_models.size()
                    || std::find(models.begin(), models.end(), child_instance->render_model_index) != models.end()) {
                    continue;
                }
                inputs.push_back(nw::render::ModelAttachmentRootTransformInput{
                    .owner_instance = owner_instance,
                    .owner_sockets = scene_model_sockets(
                        scene, binding.owner_instance_handle, *owner_instance),
                    .child_sockets = scene_model_sockets(
                        scene, binding.child_instance_handle, *child_instance),
                    .owner_socket_index = binding.owner_socket_index,
                    .child_source_socket_index = binding.child_source_socket_index,
                    .child_local_transform = binding.child_local_transform,
                    .child_root_bind_translation = binding.child_root_bind_translation,
                    .child_local_scale = binding.child_local_scale,
                    .orientation = binding.orientation,
                    .source_offset = binding.source_offset,
                });
                bindings.push_back(binding_index);
            }
        }

        outputs.resize(inputs.size());
        nw::render::build_model_attachment_root_transforms(inputs, outputs);
        stats.render_model_attachment_binding_count += static_cast<uint32_t>(
            std::min<size_t>(inputs.size(), std::numeric_limits<uint32_t>::max()));
        for (size_t i = 0; i < outputs.size(); ++i) {
            const auto& binding = scene.model_attachments[bindings[i]];
            auto* child_instance = scene.model_instances.get(binding.child_instance_handle);
            if (!child_instance || !outputs[i].valid) {
                ++stats.render_model_attachment_root_failed_count;
                continue;
            }
            child_instance->root_transform = outputs[i].root_transform;
            models.push_back(child_instance->render_model_index);
            ++stats.render_model_attachment_root_resolved_count;
        }
        frontier_begin = frontier_end;
    }
    return stats;
}

AreaObjectSpatialUpdateStats update_area_object_spatial_states(
    PreviewScene& scene, std::span<const nw::ObjectSpatialState> spatial_states)
{
    AreaObjectSpatialUpdateStats stats{
        .input_count = static_cast<uint32_t>(
            std::min<size_t>(spatial_states.size(), std::numeric_limits<uint32_t>::max())),
    };
    if (spatial_states.empty()) {
        return stats;
    }

    const auto valid_spatial = [](const nw::ObjectSpatialState& row) {
        const auto finite = [](glm::vec3 value) {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        };
        return row.owner.type != nw::ObjectType::invalid
            && finite(row.position)
            && finite(row.orientation)
            && finite(row.scale)
            && row.scale.x > 0.0f
            && row.scale.y > 0.0f
            && row.scale.z > 0.0f;
    };
    const auto placement_for = [](const nw::ObjectSpatialState& row) {
        nw::Location location;
        location.area = row.area;
        location.position = row.position;
        location.orientation = row.orientation;
        return area_object_render_placement_transform(row.owner.type, location, row.scale);
    };

    if (scene.runtime_update_indices_dirty) {
        scene.rebuild_runtime_update_indices();
    }
    auto& accepted_owners = scene.spatial_update_owner_scratch;
    auto& changed_models = scene.spatial_update_model_scratch;
    accepted_owners.clear();
    changed_models.clear();
    accepted_owners.reserve(spatial_states.size());
    changed_models.reserve(spatial_states.size());

    for (const auto& spatial : spatial_states) {
        if (!valid_spatial(spatial)) {
            ++stats.rejected_input_count;
            continue;
        }
        if (std::find(accepted_owners.begin(), accepted_owners.end(), spatial.owner)
            != accepted_owners.end()) {
            continue;
        }
        accepted_owners.push_back(spatial.owner);

        const AreaObjectModelIndexEntry key{.object = spatial.owner};
        auto begin = std::lower_bound(scene.area_object_model_indices.begin(),
            scene.area_object_model_indices.end(), key,
            [](const AreaObjectModelIndexEntry& lhs, const AreaObjectModelIndexEntry& rhs) {
                return lhs.object < rhs.object;
            });
        for (auto it = begin;
            it != scene.area_object_model_indices.end() && it->object == spatial.owner;
            ++it) {
            auto* instance = scene.static_model_instance(it->model_index);
            if (!instance) {
                continue;
            }
            instance->root_transform = placement_for(spatial);
            if (spatial.owner.type == nw::ObjectType::item) {
                instance->root_transform *= item_ground_transform(
                    scene.static_area_model_info[it->model_index]);
            }
            changed_models.push_back(it->model_index);
            ++stats.render_model_root_count;
        }

        for (auto& range : scene.debug_shape_object_ranges) {
            if (range.object != spatial.owner) {
                continue;
            }
            const size_t vertex_end = static_cast<size_t>(range.first_vertex)
                + static_cast<size_t>(range.vertex_count);
            const size_t sound_dot_end = static_cast<size_t>(range.first_sound_dot)
                + static_cast<size_t>(range.sound_dot_count);
            if (vertex_end > scene.debug_shape_vertices.size()
                || sound_dot_end > scene.sound_debug_dot_instances.size()) {
                continue;
            }
            const glm::vec3 delta = spatial.position - range.root_position;
            for (size_t vertex_index = range.first_vertex;
                vertex_index < vertex_end;
                ++vertex_index) {
                scene.debug_shape_vertices[vertex_index].position += delta;
            }
            for (size_t dot_index = range.first_sound_dot;
                dot_index < sound_dot_end;
                ++dot_index) {
                scene.sound_debug_dot_instances[dot_index].center_radius
                    += glm::vec4{delta, 0.0f};
            }
            for (auto& selection : scene.debug_shape_selection_ranges) {
                if (selection.object != spatial.owner) {
                    continue;
                }
                selection.bounds.min += delta;
                selection.bounds.max += delta;
                selection.plane_z += delta.z;
                const size_t point_end = static_cast<size_t>(selection.first_point)
                    + static_cast<size_t>(selection.point_count);
                if (point_end > scene.debug_shape_selection_points.size()) {
                    continue;
                }
                for (size_t point_index = selection.first_point;
                    point_index < point_end;
                    ++point_index) {
                    scene.debug_shape_selection_points[point_index] += delta;
                }
            }
            range.root_position = spatial.position;
            stats.debug_shape_vertex_count += range.vertex_count;
        }
    }

    if (!changed_models.empty()) {
        sync_model_instance_runtime_state(scene, changed_models);
        // Model-bound lights already occupy AreaRenderScene's stable dynamic
        // light list. Movement changes payload values, not index membership.
        refresh_scene_dynamic_local_light_render_data(
            scene, scene.runtime_sync_model_scratch);
    }
    return stats;
}

bool PreviewScene::contains_water() const noexcept
{
    return has_water || (area_render_scene && area_render_scene->stats().water_record_count != 0);
}

nw::render::ModelInstance* PreviewScene::static_model_instance(size_t model_index) noexcept
{
    if (model_index >= static_models.size() || model_index >= static_model_instance_handles.size()
        || model_index > std::numeric_limits<uint32_t>::max()) {
        return nullptr;
    }

    auto* instance = model_instances.get(static_model_instance_handles[model_index]);
    if (!instance || instance->render_model_index != static_cast<uint32_t>(model_index)) {
        return nullptr;
    }
    return instance;
}

const nw::render::ModelInstance* PreviewScene::static_model_instance(size_t model_index) const noexcept
{
    if (model_index >= static_models.size() || model_index >= static_model_instance_handles.size()
        || model_index > std::numeric_limits<uint32_t>::max()) {
        return nullptr;
    }

    const auto* instance = model_instances.get(static_model_instance_handles[model_index]);
    if (!instance || instance->render_model_index != static_cast<uint32_t>(model_index)) {
        return nullptr;
    }
    return instance;
}

void PreviewScene::add(std::unique_ptr<nw::render::RenderModel> model)
{
    add(std::shared_ptr<nw::render::RenderModel>{std::move(model)});
}

void PreviewScene::add(std::shared_ptr<nw::render::RenderModel> model)
{
    if (!model) {
        return;
    }
    palette_resource_generation = 0;
    if (static_models.empty()) {
        bounds = model->bounds;
    } else {
        bounds.min = glm::min(bounds.min, model->bounds.min);
        bounds.max = glm::max(bounds.max, model->bounds.max);
    }
    for (const auto& prim : model->primitives) {
        vertex_count += prim.vertices.valid() ? prim.index_count : 0;
        index_count += prim.index_count;
    }
    has_water = has_water || render_model_contains_water(*model);
    has_gltf_models = has_gltf_models || model->source_kind == nw::render::ModelAssetSourceKind::gltf;
    const size_t model_index = static_models.size();
    const auto owner_handle = model_instances.create(make_common_render_model_instance(*model, model_index));
    static_model_instance_handles.push_back(owner_handle);
    static_model_attachment_binding_indices.push_back(kInvalidSceneModelAttachmentBindingIndex);

    if (model_index <= std::numeric_limits<uint32_t>::max()) {
        particles.reserve(particles.size() + model->particle_systems.size());
        const auto* instance = model_instances.get(owner_handle);
        append_render_model_particle_systems(
            *this,
            model,
            owner_handle,
            static_cast<uint32_t>(model_index),
            render_model_selected_particle_animation_name(*model, instance));
    }
    static_models.push_back(std::move(model));
    static_area_model_info.emplace_back();
    invalidate_runtime_update_indices();
}

void PreviewScene::add_attached(std::unique_ptr<nw::render::RenderModel> model, uint32_t owner_model_index,
    std::string_view owner_socket, std::string_view child_source_socket, float child_local_scale)
{
    if (!model) {
        return;
    }

    const size_t child_model_index = static_models.size();

    add(std::move(model));

    if (child_model_index > std::numeric_limits<uint32_t>::max()) {
        return;
    }

    const RenderModelAttachmentSetup attachment{
        .child_model_index = static_cast<uint32_t>(child_model_index),
        .owner_model_index = owner_model_index,
        .owner_socket = owner_socket,
        .child_source_socket = child_source_socket,
        .child_local_scale = child_local_scale,
    };
    attach_render_models(std::span<const RenderModelAttachmentSetup>{&attachment, 1});
}

RenderModelAttachmentSetupStats PreviewScene::attach_render_models(
    std::span<const RenderModelAttachmentSetup> attachments)
{
    RenderModelAttachmentSetupStats stats{
        .input_count = static_cast<uint32_t>(
            std::min<size_t>(attachments.size(), std::numeric_limits<uint32_t>::max())),
    };
    const auto finite_transform = [](const glm::mat4& transform) {
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                if (!std::isfinite(transform[column][row])) {
                    return false;
                }
            }
        }
        return true;
    };

    for (const auto& attachment : attachments) {
        if (attachment.child_model_index >= static_models.size()
            || attachment.child_model_index >= static_model_instance_handles.size()
            || attachment.child_model_index >= static_model_attachment_binding_indices.size()
            || attachment.owner_model_index >= static_models.size()
            || attachment.owner_model_index >= static_model_instance_handles.size()
            || attachment.child_model_index == attachment.owner_model_index
            || !static_models[attachment.child_model_index]
            || !static_models[attachment.owner_model_index]) {
            ++stats.invalid_model_count;
            continue;
        }
        if (!finite_transform(attachment.child_local_transform)) {
            ++stats.invalid_transform_count;
            continue;
        }
        if (!std::isfinite(attachment.child_local_scale) || attachment.child_local_scale <= 0.0f) {
            ++stats.invalid_scale_count;
            continue;
        }

        const auto& owner_model = *static_models[attachment.owner_model_index];
        const uint32_t owner_socket_index = owner_model.socket_index(attachment.owner_socket);
        if (owner_socket_index == nw::render::kInvalidModelNodeIndex) {
            ++stats.missing_owner_socket_count;
            continue;
        }

        const auto& child_model = *static_models[attachment.child_model_index];
        const uint32_t child_source_socket_index = child_model.socket_index(attachment.child_source_socket);
        const glm::vec3 root_bind_translation = child_model.nodes.empty()
            ? glm::vec3{0.0f}
            : glm::vec3{child_model.nodes.front().world_transform[3]};
        const nw::render::ModelInstanceAttachmentBinding binding{
            .child_instance_handle = static_model_instance_handles[attachment.child_model_index],
            .owner_instance_handle = static_model_instance_handles[attachment.owner_model_index],
            .owner_socket_index = owner_socket_index,
            .child_source_socket_index = child_source_socket_index,
            .child_local_transform = attachment.child_local_transform,
            .child_root_bind_translation = root_bind_translation,
            .child_local_scale = attachment.child_local_scale,
            .orientation = attachment.orientation,
            .source_offset = attachment.source_offset,
        };

        uint32_t& binding_index = static_model_attachment_binding_indices[attachment.child_model_index];
        if (binding_index < model_attachments.size()) {
            model_attachments[binding_index] = binding;
            invalidate_runtime_update_indices();
            ++stats.attached_count;
            continue;
        }
        if (model_attachments.size() >= kInvalidSceneModelAttachmentBindingIndex) {
            ++stats.binding_limit_count;
            continue;
        }
        binding_index = static_cast<uint32_t>(model_attachments.size());
        model_attachments.push_back(binding);
        invalidate_runtime_update_indices();
        ++stats.attached_count;
    }
    return stats;
}

void PreviewScene::add_particle_effect(nw::render::ParticleEffectDef effect)
{
    auto data = std::make_shared<SceneParticleDefinition>();
    data->import.effect = std::move(effect);
    data->compiled = nw::render::compile_particle_effect(data->import.effect);
    auto& scene_particles = particles.emplace_back(std::move(data));
    build_scene_particle_emitter_attachments(scene_particles);
    for (size_t i = 0; i < scene_particles.definition->compiled.effect.emitters.size(); ++i) {
        const auto& emitter = scene_particles.definition->compiled.effect.emitters[i];
        if (emitter.emission.mode == nw::render::ParticleEmissionMode::event_burst
            || emitter.emission.trigger_on_effect_events) {
            // Standalone particle JSON has no authored effect-event timeline, so
            // synthesize one initial pulse to make trigger-driven effects previewable.
            nw::render::trigger_particle_emitter(scene_particles.system, static_cast<uint16_t>(i));
        }
    }
    nw::render::build_particle_render_packets(scene_particles.system);

    if (const auto effect_bounds = nw::render::particle_emitter_spawn_bounds(scene_particles.definition->import.effect.emitters)) {
        if (static_models.empty() && particles.size() == 1) {
            bounds = *effect_bounds;
        } else {
            bounds.min = glm::min(bounds.min, effect_bounds->min);
            bounds.max = glm::max(bounds.max, effect_bounds->max);
        }
    }
}

int32_t compute_particle_prime_ms(const PreviewScene& scene, bool explicit_animation)
{
    auto first_effect_event_ms = [](const auto& events) -> std::optional<int32_t> {
        if (events.empty()) {
            return std::nullopt;
        }
        return std::max(0, static_cast<int32_t>(std::ceil(events.front().time * 1000.0f)));
    };

    auto first_positive_track_key = [](const auto& keys) -> const nw::render::ParticleCurveKeyF32* {
        for (const auto& key : keys) {
            if (key.value > 0.0f) {
                return &key;
            }
        }
        return nullptr;
    };

    if (explicit_animation) {
        int32_t prime_ms = 16;
        for (const auto& scene_particles : scene.particles) {
            const auto effect_event_ms = first_effect_event_ms(scene_particles.definition->import.effect_events);
            const auto count = std::min(scene_particles.definition->compiled.effect.emitters.size(), scene_particles.definition->import.effect.emitters.size());
            for (size_t i = 0; i < count; ++i) {
                const auto& emitter = scene_particles.definition->compiled.effect.emitters[i];
                const auto& authored = scene_particles.definition->import.effect.emitters[i];
                int32_t activation_ms = 0;

                if (emitter.emission.mode == nw::render::ParticleEmissionMode::event_burst
                    || emitter.emission.trigger_on_effect_events) {
                    if (effect_event_ms) {
                        activation_ms = *effect_event_ms;
                    }
                } else if (const auto* active_key = first_positive_track_key(emitter.emission_rate_track.keys)) {
                    activation_ms = std::max(0, static_cast<int32_t>(std::ceil(active_key->time * 1000.0f)));
                }

                float visible_rate = emitter.emission.rate;
                if (const auto* active_key = first_positive_track_key(emitter.emission_rate_track.keys)) {
                    visible_rate = active_key->value;
                }

                int32_t settle_ms = 33;
                if (emitter.emission.mode == nw::render::ParticleEmissionMode::continuous
                    && emitter.emission.metric == nw::render::ParticleSpawnMetric::per_second
                    && visible_rate > 0.0f) {
                    const int32_t interval_ms = static_cast<int32_t>(std::ceil(1000.0f / visible_rate));
                    const float lifetime = std::max(authored.initial.lifetime.min, authored.initial.lifetime.max);
                    const int32_t lifetime_ms = static_cast<int32_t>(std::ceil(std::max(0.0f, lifetime) * 1000.0f * 0.25f));
                    settle_ms = std::max({150, interval_ms + 16, lifetime_ms});
                }

                prime_ms = std::max(prime_ms, activation_ms + settle_ms);
            }
        }
        return std::min(prime_ms, 3000);
    }

    int32_t prime_ms = 250;
    bool has_fade_in_continuous = false;
    for (const auto& scene_particles : scene.particles) {
        const auto count = std::min(scene_particles.definition->compiled.effect.emitters.size(), scene_particles.definition->import.effect.emitters.size());
        for (size_t i = 0; i < count; ++i) {
            const auto& emitter = scene_particles.definition->compiled.effect.emitters[i];
            const auto& authored = scene_particles.definition->import.effect.emitters[i];
            if (emitter.emission.mode != nw::render::ParticleEmissionMode::continuous) {
                continue;
            }
            if (emitter.emission.metric != nw::render::ParticleSpawnMetric::per_second) {
                continue;
            }

            float rate = emitter.emission.rate;
            if (!emitter.emission_rate_track.keys.empty()) {
                rate = emitter.emission_rate_track.keys.front().value;
            }
            if (rate <= 0.0f) {
                continue;
            }

            const int32_t interval_ms = static_cast<int32_t>(std::ceil(1000.0f / rate));
            const float lifetime = std::max(authored.initial.lifetime.min, authored.initial.lifetime.max);
            bool fades_in_over_life = false;
            if (!authored.over_life.alpha.keys.empty()) {
                const float alpha_start = authored.over_life.alpha.keys.front().value;
                const float alpha_end = authored.over_life.alpha.keys.back().value;
                fades_in_over_life = alpha_end > alpha_start + 1.0e-4f;
            }
            has_fade_in_continuous = has_fade_in_continuous || fades_in_over_life;
            const float settle_lifetime = fades_in_over_life ? lifetime * 0.75f : lifetime * 0.5f;
            const int32_t visible_settle_ms = static_cast<int32_t>(std::ceil(std::max(0.0f, settle_lifetime) * 1000.0f));
            prime_ms = std::max(prime_ms, std::max(interval_ms + 16, visible_settle_ms));
        }
    }

    return std::min(prime_ms, has_fade_in_continuous ? 3000 : 1500);
}

} // namespace nw::render::viewer
