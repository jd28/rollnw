#include "preview_scene.hpp"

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
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/resources/assets.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/string.hpp>

#include <absl/container/flat_hash_map.h>
#include <taskflow/algorithm/for_each.hpp>
#include <taskflow/taskflow.hpp>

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

#if defined(__linux__)
#include <pthread.h>
#endif

namespace nw::render::viewer {

namespace {

constexpr float k_sound_toolset_marker_scale = 0.25f;
constexpr std::string_view k_sound_area_marker_model = "gi_sound_area";
constexpr std::string_view k_sound_position_marker_model = "gi_sound_pos";
constexpr std::string_view k_sound_random_position_marker_model = "gi_sound_rndm";
constexpr std::string_view k_store_toolset_marker_model = "gi_store";

std::string_view sound_toolset_marker_model(
    const nwn1::SoundToolsetVisualState& visual) noexcept
{
    if (!visual.positional) {
        return k_sound_area_marker_model;
    }
    return visual.random_position
        ? k_sound_random_position_marker_model
        : k_sound_position_marker_model;
}

} // namespace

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

namespace {

struct ParticleWorkerNames final : tf::WorkerInterface {
    void scheduler_prologue(tf::Worker& worker) override
    {
        constexpr std::array names{"particles0", "particles1", "particles2", "particles3"};
        loguru::set_thread_name(names.at(worker.id()));
#if defined(__linux__)
        // Loguru uses TLS-only names on Linux; expose workers to CPU profilers.
        pthread_setname_np(pthread_self(), names.at(worker.id()));
#endif
    }

    void scheduler_epilogue(tf::Worker&, std::exception_ptr error) override
    {
        // Task exceptions go through the future. Losing a scheduler worker is
        // fatal: returning would leave a frame waiting for unfinished work.
        if (error) { std::terminate(); }
    }
};

} // namespace

struct SceneParticleUpdates {
    static constexpr size_t batch_size = 64;

    const PreviewScene& scene;
    size_t batch_count = 0;
    int32_t dt_ms = 0;
    std::span<SceneParticleSystem> rows;
    tf::Taskflow tasks;
    // Destroy/join the executor before destroying the graph and borrowed input.
    tf::Executor executor;

    SceneParticleUpdates(const PreviewScene& owner, size_t worker_count)
        : scene(owner)
        , executor(worker_count, std::make_shared<ParticleWorkerNames>())
    {
        tasks.for_each_index(size_t{0}, std::ref(batch_count), size_t{1}, [this](size_t batch) {
            const size_t begin = batch * batch_size;
            const size_t count = std::min(batch_size, rows.size() - begin);
            // Only this disjoint system span is mutable. The owner tables and
            // definitions remain read-only until every batch has joined.
            update_scene_particles(scene, rows.subspan(begin, count), dt_ms);
        });
    }

    void update(std::span<SceneParticleSystem> systems, int32_t step_ms)
    {
        rows = systems;
        dt_ms = step_ms;
        batch_count = rows.size() / batch_size + (rows.size() % batch_size != 0);
        executor.run(tasks).get();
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
        if (auto animation = find_first_animation(mdl, {"cpause1", "pause1"}); !animation.empty()) {
            return animation;
        }
        break;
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

static Bounds transform_bounds(const Bounds& bounds, const glm::mat4& transform)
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

void update_scene_particles(const PreviewScene& scene,
    std::span<SceneParticleSystem> particles, int32_t dt_ms)
{
    const float dt = std::max(0.0f, static_cast<float>(dt_ms) * 0.001f);
    for (auto& scene_particles : particles) {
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
        if (owner_visible) {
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

static bool render_model_contains_water(const nw::render::RenderModel& model) noexcept
{
    for (const auto& material : model.materials) {
        if (material.alpha_mode == nw::render::MaterialMode::water) {
            return true;
        }
    }
    return false;
}

static nw::render::ModelInstanceShadowSummary render_model_shadow_summary(const nw::render::RenderModel& model) noexcept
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

static nw::render::ModelInstanceShadowSummary render_model_shadow_summary(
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

static nw::render::ModelInstance make_common_render_model_instance(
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
    return has_water;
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
    material.plt_colors2 = render_model_plt_color_row(colors, 8u);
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

static void capture_object_palettes(PreviewScene& scene)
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

static bool add_dynamic_creature_scene_models(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    const nw::ObjectVisualState* visual,
    std::string_view origin,
    PreviewSceneLoadOptions options,
    std::vector<PreviewLoadEvent>* load_events,
    const CreatureModelBinding* prepared = nullptr)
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

static bool add_item_visual_models(
    PreviewScene& scene, PreviewRenderResources& resources,
    const nw::ObjectVisualState* visual, std::string_view origin,
    ObjectVisualRenderMode render_mode = ObjectVisualRenderMode::game)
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

static std::unique_ptr<PreviewScene> load_blueprint_model_scene(PreviewRenderResources& resources,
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

struct AreaStaticModelCache {
    absl::flat_hash_map<nw::Resref, std::shared_ptr<nw::render::RenderModel>> models;
    size_t request_count = 0;
    size_t local_hit_count = 0;
    size_t retained_hit_count = 0;
    size_t import_count = 0;
    size_t failure_count = 0;
};

static std::shared_ptr<nw::render::RenderModel> load_area_static_model(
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

static uint32_t add_placed_render_model(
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

static uint32_t add_placed_render_model(
    PreviewScene& scene,
    std::unique_ptr<nw::render::RenderModel> model,
    const glm::mat4& placement)
{
    return add_placed_render_model(
        scene,
        std::shared_ptr<nw::render::RenderModel>{std::move(model)},
        placement);
}

static void set_render_scene_root_placement(PreviewScene& scene, const glm::mat4& placement)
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

static void move_render_model_runtime_state(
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

static void append_render_model_attachment_bindings(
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

static size_t append_render_models(
    PreviewScene& target,
    PreviewScene& source,
    AreaRenderSourceInfo area_info = {},
    bool include_authored_lights = true)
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

static std::unique_ptr<PreviewScene> load_area_creature_scene(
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
static std::vector<glm::mat4> gallery_placements(std::span<const Bounds> bounds)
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

static std::unique_ptr<PreviewScene> load_area_placeable_scene(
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

static std::unique_ptr<PreviewScene> load_live_item_models(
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

static bool place_item_visual_models(PreviewScene& scene, int32_t rotation,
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

static std::unique_ptr<PreviewScene> load_area_item_scene(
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

static nwn1::WaypointToolsetVisualState resolve_waypoint_model(const nw::Waypoint& waypoint)
{
    std::array<nwn1::WaypointToolsetVisualState, 1> states;
    (void)nwn1::waypoint_toolset_visual_states(std::array{waypoint.handle()}, states);
    return std::move(states[0]);
}

static std::unique_ptr<PreviewScene> load_live_door_scene(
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

static std::unique_ptr<PreviewScene> load_waypoint_visual_scene(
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

static std::unique_ptr<PreviewScene> load_live_waypoint_scene(
    PreviewRenderResources& resources, const nw::Waypoint& waypoint, const std::filesystem::path& path,
    bool include_authored_lights = true)
{
    const auto model = resolve_waypoint_model(waypoint);
    auto scene = load_waypoint_visual_scene(resources,
        {.owner = waypoint.handle(), .model = model.model.view(), .diagnostic = model.error, .appearance = model.appearance, .available = model.valid()},
        path_to_string(path), include_authored_lights);
    scene->root_object = waypoint.handle();
    scene->active_object = scene->root_object;
    scene->owns_root_object = false;
    return scene;
}

static std::unique_ptr<PreviewScene> load_marker_visual_scene(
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

static std::unique_ptr<PreviewScene> load_live_sound_scene(
    PreviewRenderResources& resources, const nw::Sound& sound, std::string_view origin)
{
    const auto visual = nwn1::sound_toolset_visual_state(sound.handle());
    auto scene = load_marker_visual_scene(resources,
        {.owner = sound.handle(), .model = visual ? sound_toolset_marker_model(*visual) : std::string_view{}, .position = object_spatial_location(sound).position, .sound = visual.value_or(ObjectSoundDisplay{}), .available = bool(visual)},
        object_spatial_placement(sound), false, origin);
    if (!scene) { return {}; }
    scene->root_object = sound.handle();
    scene->active_object = scene->root_object;
    scene->owns_root_object = false;
    return scene;
}

static std::unique_ptr<PreviewScene> load_live_store_scene(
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

bool scene_has_preview_model(const PreviewScene& scene) noexcept
{
    return !scene.static_models.empty();
}

} // namespace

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

static std::vector<nw::ObjectHandle> area_object_handles(const nw::Area& area)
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
                static_model_cache, resources, model_ref.model.view(), origin);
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
    nw::Vector<nwn1::SoundToolsetVisualState> sound_visuals(
        sound_handles.size());
    nw::Vector<uint8_t> sound_visual_valid(
        sound_handles.size(), uint8_t{0});
    (void)nwn1::sound_toolset_visual_states(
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

static void finish_standalone_model_scene(PreviewScene& scene, ObjectType type, std::string_view source)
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

bool build_creature_visual_scenes(
    PreviewRenderResources& resources,
    std::span<const nw::ObjectVisualState> input,
    std::span<std::unique_ptr<PreviewScene>> output,
    std::string& diagnostic,
    PreviewSceneLoadOptions options)
{
    if (input.size() != output.size() || input.size() > 4096) {
        diagnostic = "Creature visual batch capacity mismatch or limit exceeded";
        return false;
    }
    std::vector<CreatureModelSelection> selections;
    selections.reserve(input.size());
    for (const auto& visual : input) {
        selections.push_back({visual.appearance, visual.body_variant});
    }
    std::vector<CreatureModelBinding> models(input.size());
    if (!prepare_creature_models(selections, models, diagnostic)) { return false; }
    return build_creature_visual_scenes(resources, input, models, output, diagnostic, options);
}

static bool validate_creature_visual_bindings(std::span<const ObjectVisualState> input,
    std::span<const CreatureModelBinding> models, std::string& diagnostic)
{
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& visual = input[i];
        const auto& binding = models[i];
        const auto& display = binding.display;
        if (binding.selection.appearance != visual.appearance || binding.selection.body_variant != visual.body_variant
            || !display.valid() || binding.model.empty() || binding.model.size() > Resref::maximum_size
            || std::ranges::find(display.models, binding.model) == display.models.end()
            || !std::isfinite(display.wing_tail_scale) || display.wing_tail_scale < 0
            || !std::isfinite(display.helmet_scale) || display.helmet_scale < 0
            || !std::isfinite(display.hand_item_scale) || display.hand_item_scale < 0) {
            diagnostic = "Invalid or mismatched prepared creature model binding";
            return false;
        }
        if (!nw::object_visual_plt_color_mask_valid(visual.base_plt_color_mask)
            || std::ranges::any_of(visual.models, [](const auto& row) {
                   return !nw::object_visual_model_flags_valid(row.flags)
                       || !nw::object_visual_plt_color_mask_valid(row.plt_color_mask);
               })) {
            diagnostic = "Creature visual batch has invalid flags or palette masks";
            return false;
        }
    }
    return true;
}

bool build_creature_visual_scenes(
    PreviewRenderResources& resources,
    std::span<const nw::ObjectVisualState> input,
    std::span<const CreatureModelBinding> models,
    std::span<std::unique_ptr<PreviewScene>> output,
    std::string& diagnostic,
    PreviewSceneLoadOptions options)
{
    diagnostic.clear();
    if (input.size() != output.size() || input.size() != models.size() || input.size() > 4096) {
        diagnostic = "Creature visual batch capacity mismatch";
        return false;
    }
    if (!validate_creature_visual_bindings(input, models, diagnostic)) { return false; }
    try {
        std::vector<std::unique_ptr<PreviewScene>> next;
        next.reserve(input.size());
        for (size_t index = 0; index < input.size(); ++index) {
            const auto& visual = input[index];
            auto scene = std::make_unique<PreviewScene>();
            scene->owns_root_object = false;
            const auto source = fmt::format("Creature visual row {}", index);
            if (!add_dynamic_creature_scene_models(*scene, resources, &visual, source, options, &scene->source_load_events, &models[index])) {
                diagnostic = fmt::format("{} failed to assemble", source);
                return false;
            }
            scene->hold_animation = visual.hold_animation.view();
            append_scene_authored_model_lights(*scene);
            scene->rebuild_load_report(source, "creature_visual");
            next.push_back(std::move(scene));
        }
        for (size_t index = 0; index < next.size(); ++index) {
            output[index] = std::move(next[index]);
        }
        return true;
    } catch (const std::exception& error) {
        diagnostic = error.what();
        return false;
    }
}

bool build_item_visual_scenes(PreviewRenderResources& resources,
    std::span<const ObjectVisualState> input,
    std::span<std::unique_ptr<PreviewScene>> output, std::string& diagnostic,
    PreviewSceneLoadOptions options)
{
    ERRARE("[viewer/item-visuals] owners {} output {}", input.size(), output.size());
    try {
        require_with_context(input.size() == output.size() && input.size() <= 4096,
            "Item visual batch capacity mismatch or limit exceeded");
        require_with_context(options.visual_render_mode == ObjectVisualRenderMode::game
                || options.visual_render_mode == ObjectVisualRenderMode::toolset,
            "Invalid Item visual render mode");
        size_t rows = 0;
        for (const auto& visual : input) {
            ERRARE("[viewer/item-visuals] owner {} models {}", visual.owner.to_ull(), visual.models.size());
            require_with_context(visual.owner.id != object_invalid && visual.owner.version != ObjectHandle::max_version
                    && visual.owner.type == ObjectType::item && visual.models.size() <= 16384 - rows
                    && visual.lights.empty() && visual.hold_animation.empty()
                    && object_visual_plt_color_mask_valid(visual.base_plt_color_mask),
                "Invalid prepared Item visual identity, rows or palette");
            rows += visual.models.size();
            for (const auto& row : visual.models) {
                require_with_context(row.kind == ObjectVisualModelKind::item_model && !row.model.empty()
                        && object_visual_model_flags_valid(row.flags) && object_visual_plt_color_mask_valid(row.plt_color_mask),
                    "Invalid prepared Item model row");
            }
        }
        std::vector<std::unique_ptr<PreviewScene>> staged;
        staged.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            auto scene = std::make_unique<PreviewScene>();
            scene->owns_root_object = false;
            const auto source = fmt::format("Item visual row {} owner {}", i, input[i].owner.to_ull());
            require_with_context(add_item_visual_models(*scene, resources, &input[i], source, options.visual_render_mode),
                "Prepared Item model assembly failed");
            append_scene_authored_model_lights(*scene);
            scene->rebuild_load_report(source, "item_visual");
            staged.push_back(std::move(scene));
        }
        std::ranges::move(staged, output.begin());
        diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        diagnostic = error_with_context(ex.what());
        return false;
    }
}

bool build_static_object_visual_scenes(PreviewRenderResources& resources,
    std::span<const ObjectVisualState> input,
    std::span<std::unique_ptr<PreviewScene>> output, std::string& diagnostic,
    PreviewSceneLoadOptions options)
{
    ERRARE("[viewer/static-object-visuals] owners {} output {}", input.size(), output.size());
    try {
        require_with_context(input.size() == output.size() && input.size() <= 4096,
            "Static object scene capacity mismatch or limit exceeded");
        require_with_context(options.visual_render_mode == ObjectVisualRenderMode::game
                || options.visual_render_mode == ObjectVisualRenderMode::toolset,
            "Invalid static object visual render mode");
        size_t models = 0, lights = 0;
        for (const auto& visual : input) {
            ERRARE("[viewer/static-object-visuals] owner {} models {} lights {}",
                visual.owner.to_ull(), visual.models.size(), visual.lights.size());
            require_with_context(visual.owner.id != object_invalid && visual.owner.version != ObjectHandle::max_version
                    && (visual.owner.type == ObjectType::door || visual.owner.type == ObjectType::placeable
                        || visual.owner.type == ObjectType::waypoint)
                    && visual.models.size() <= 16384 - models && visual.lights.size() <= 16384 - lights
                    && object_visual_plt_color_mask_valid(visual.base_plt_color_mask),
                "Invalid static object identity, row count or palette");
            models += visual.models.size();
            lights += visual.lights.size();
            for (size_t i = 0; i < visual.models.size(); ++i) {
                const auto& row = visual.models[i];
                ERRARE("[viewer/static-object-visuals] model row {} '{}'", i, row.model.view());
                require_with_context(row.kind == ObjectVisualModelKind::root
                        && object_visual_model_flags_valid(row.flags) && object_visual_plt_color_mask_valid(row.plt_color_mask),
                    "Invalid static object model kind, flags or palette");
            }
            for (size_t i = 0; i < visual.lights.size(); ++i) {
                const auto& row = visual.lights[i];
                ERRARE("[viewer/static-object-visuals] light row {} color {}", i, row.light_color);
                require_with_context(row.light_color >= 0 && std::isfinite(row.light_offset.x)
                        && std::isfinite(row.light_offset.y) && std::isfinite(row.light_offset.z),
                    "Invalid static object light color or offset");
            }
        }
        std::vector<std::unique_ptr<PreviewScene>> staged;
        staged.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& visual = input[i];
            const auto origin = fmt::format("Static object visual row {} owner {}", i, visual.owner.to_ull());
            const auto* model = first_valid_visual_model(&visual, options.visual_render_mode);
            ERRARE("[viewer/static-object-visuals] row {} owner {} model '{}'", i, visual.owner.to_ull(),
                model ? model->model.view() : std::string_view{});
            std::unique_ptr<PreviewScene> scene;
            if (model) {
                scene = load_blueprint_model_scene(resources, origin, "static_object_visual",
                    fmt::format("visual appearance {}", visual.appearance), model->model.view(), true);
            }
            if (!scene && visual.owner.type == ObjectType::waypoint) {
                scene = std::make_unique<PreviewScene>();
                add_preview_load_event(scene->source_load_events, PreviewLoadEventSeverity::warning,
                    "waypoint_model", model ? fmt::format("Waypoint model '{}' could not be loaded", model->model.view()) : "Waypoint has no visible model");
            }
            require_with_context(bool(scene), "Prepared static object model assembly failed");
            scene->owns_root_object = false;
            scene->hold_animation = visual.hold_animation.view();
            if (visual.owner.type == ObjectType::placeable) {
                scene->hold_animation = options.visual_render_mode == ObjectVisualRenderMode::toolset
                    ? "default"
                    : std::string{visual.hold_animation.view()};
                append_placeable_table_lights(*scene, Location{}, &visual, visual.owner);
            }
            scene->rebuild_load_report(origin, "static_object_visual");
            staged.push_back(std::move(scene));
        }
        std::ranges::move(staged, output.begin());
        diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        diagnostic = error_with_context(ex.what());
        return false;
    }
}

bool build_helper_visual_scenes(PreviewRenderResources& resources,
    std::span<const PreparedHelperVisual> input,
    std::span<std::unique_ptr<PreviewScene>> output, std::string& diagnostic)
{
    ERRARE("[viewer/helper-visuals] owners {} output {}", input.size(), output.size());
    try {
        require_with_context(input.size() == output.size() && input.size() <= 16,
            "Helper scene capacity mismatch or batch exceeds 16 owners");
        std::array<uint64_t, 16> identities{};
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[viewer/helper-visuals] row {} owner {} available {} appearance {} model '{}'",
                i, row.owner.to_ull(), row.available, row.appearance, row.model.substr(0, 128));
            require_with_context(row.owner.id != object_invalid && row.owner.version != ObjectHandle::max_version
                    && (row.owner.type == ObjectType::sound || row.owner.type == ObjectType::store || row.owner.type == ObjectType::waypoint)
                    && row.appearance >= -1,
                "Invalid helper owner or appearance");
            identities[i] = row.owner.to_ull();
            ERRARE("[viewer/helper-visuals] model bytes {}/{} diagnostic bytes {}/{}",
                row.model.size(), Resref::maximum_size, row.diagnostic.size(), 16 * 1024);
            require_with_context(row.model.size() <= Resref::maximum_size && row.diagnostic.size() <= 16 * 1024
                    && row.model.find('\0') == row.model.npos && row.diagnostic.find('\0') == row.diagnostic.npos,
                "Helper model/diagnostic text exceeds its bound or contains NUL");
            try {
                (void)nlohmann::json(row.model).dump();
                (void)nlohmann::json(row.diagnostic).dump();
            } catch (const std::exception& ex) {
                throw std::runtime_error(error_with_context(ex.what()));
            }
            const auto& sound = row.sound;
            ERRARE("[viewer/helper-visuals] position ({}, {}, {}) Sound range [{}, {}] elevation {}",
                row.position.x, row.position.y, row.position.z, sound.distance_min, sound.distance_max, sound.elevation);
            require_with_context(std::isfinite(row.position.x) && std::isfinite(row.position.y) && std::isfinite(row.position.z)
                    && std::isfinite(sound.distance_min) && std::isfinite(sound.distance_max) && std::isfinite(sound.elevation)
                    && sound.distance_min >= 0 && sound.distance_max >= sound.distance_min,
                "Helper position or Sound range is invalid");
            require_with_context(row.available || row.model.empty(), "Unavailable helper has a model");
            if (!row.available || row.owner.type != ObjectType::sound) {
                require_with_context(sound.distance_min == 0 && sound.distance_max == 0 && sound.elevation == 0
                        && !sound.positional && !sound.random_position,
                    "Unavailable or non-Sound helper contains Sound data");
            }
            if (row.owner.type == ObjectType::sound && sound.positional) {
                for (int axis = 0; axis < 3; ++axis) {
                    require_with_context(std::abs(double(row.position[axis])) + double(sound.distance_max) <= double(std::numeric_limits<float>::max()),
                        "Helper Sound bounds exceed finite float coordinates");
                }
            }
        }
        const auto end = identities.begin() + input.size();
        std::sort(identities.begin(), end);
        const auto duplicate = std::adjacent_find(identities.begin(), end);
        if (duplicate != end) { require_with_context(false, fmt::format("Repeated helper identity {}", *duplicate)); }
        std::vector<std::unique_ptr<PreviewScene>> staged;
        staged.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[viewer/helper-visuals] assemble row {} owner {}", i, row.owner.to_ull());
            const auto origin = fmt::format("Helper visual row {} owner {}", i, row.owner.to_ull());
            auto scene = row.owner.type == ObjectType::waypoint
                ? load_waypoint_visual_scene(resources, row, origin, false)
                : load_marker_visual_scene(resources, row, glm::mat4{1}, true, origin);
            require_with_context(bool(scene), "Helper scene assembly failed");
            scene->owns_root_object = false;
            scene->external_object_identities = true;
            scene->active_object = row.owner;
            finish_standalone_model_scene(*scene, row.owner.type, origin);
            staged.push_back(std::move(scene));
        }
        std::ranges::move(staged, output.begin());
        diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        diagnostic = error_with_context(ex.what());
        return false;
    }
}

namespace {

void validate_prepared_area_objects(std::span<const PreparedAreaObject> objects,
    std::span<const CreatureModelBinding> creatures, std::span<const ToolsetModelDisplay> helpers,
    std::vector<uint64_t>& identities, std::string& diagnostic)
{
    const auto require = require_with_context;
    size_t rows = 0, lights = 0;
    for (const auto& object : objects) {
        const auto owner = object.visual.owner;
        ERRARE("[viewer/prepared] validate owner {} models {} lights {}", owner.to_ull(), object.visual.models.size(), object.visual.lights.size());
        require(owner.id != object_invalid && owner.version != ObjectHandle::max_version
                && (owner.type == ObjectType::creature || owner.type == ObjectType::item || owner.type == ObjectType::door
                    || owner.type == ObjectType::placeable || owner.type == ObjectType::waypoint || owner.type == ObjectType::store
                    || owner.type == ObjectType::sound || owner.type == ObjectType::trigger || owner.type == ObjectType::encounter),
            "Invalid prepared object identity");
        identities.push_back(owner.to_ull());
        glm::mat4 placement;
        require(build_area_object_world_transform(object.spatial, placement)
                && object.spatial.scale.x > 0 && object.spatial.scale.y > 0 && object.spatial.scale.z > 0,
            "Invalid prepared object placement");
        require(object.visual.models.size() <= 16384 - rows && object.visual.lights.size() <= 16384 - lights
                && object_visual_plt_color_mask_valid(object.visual.base_plt_color_mask)
                && object.ground_rotation >= 0 && object.ground_rotation <= 2
                && (owner.type == ObjectType::item || object.ground_rotation == 0),
            "Invalid prepared visual rows or ground pose");
        rows += object.visual.models.size();
        lights += object.visual.lights.size();
        for (const auto& row : object.visual.models) {
            require(object_visual_model_flags_valid(row.flags) && object_visual_plt_color_mask_valid(row.plt_color_mask),
                "Invalid prepared model flags or palette");
        }
        require((owner.type == ObjectType::creature) == (object.creature != UINT32_MAX), "Missing or unexpected creature recipe");
        if (object.creature != UINT32_MAX) {
            require(object.creature < creatures.size(), "Invalid creature recipe index");
            const auto& binding = creatures[object.creature];
            require(validate_creature_visual_bindings(std::span{&object.visual, 1},
                        std::span{&binding, 1}, diagnostic),
                diagnostic);
        }
        if (object.helper != UINT32_MAX) {
            require(object.helper < helpers.size(), "Invalid helper recipe index");
            const auto& helper = helpers[object.helper];
            require(helper.model.size() <= Resref::maximum_size && helper.model.find('\0') == helper.model.npos
                    && (!object.helper_available || !helper.model.empty()) && std::isfinite(helper.scale) && helper.scale > 0,
                "Invalid prepared helper recipe");
        }
    }
}

void append_prepared_area_objects(PreviewRenderResources& resources, std::span<const PreparedAreaObject> objects,
    std::span<const CreatureModelBinding> creatures, std::span<const ToolsetModelDisplay> helpers,
    AreaStaticModelCache& cache, PreviewScene& scene, PreviewSceneLoadOptions options, std::string& diagnostic)
{
    const auto require = require_with_context;
    std::vector<PreparedObjectOverlay> overlays;
    for (const auto& object : objects) {
        const auto owner = object.visual.owner;
        scene.area_objects.push_back(owner);
        if (!object.visual_error.empty()) {
            add_preview_load_event(scene.source_load_events, PreviewLoadEventSeverity::warning,
                "area_visual", fmt::format("Object {}: {}", owner.to_ull(), object.visual_error));
        }
        glm::mat4 placement;
        require(build_area_object_world_transform(object.spatial, placement), "Invalid object placement");
        // Initial models and later spatial updates must use the same
        // authored-heading to model-facing conversion. Overlays and
        // profile-scaled helper models keep their own placement below.
        Location model_location;
        model_location.position = object.spatial.position;
        model_location.orientation = object.spatial.orientation;
        const auto model_placement = area_object_render_placement_transform(
            owner.type, model_location, object.spatial.scale);
        bool model_loaded = false;
        const auto info = AreaRenderSourceInfo{.kind = owner.type, .object = owner, .static_candidate = !options.area_object_editing && owner.type != ObjectType::creature && owner.type != ObjectType::item};
        if (owner.type == ObjectType::creature || owner.type == ObjectType::item) {
            auto object_scene = std::make_unique<PreviewScene>();
            object_scene->owns_root_object = false;
            if (owner.type == ObjectType::creature) {
                const auto& binding = creatures[object.creature];
                require(build_creature_visual_scenes(resources, std::span{&object.visual, 1}, std::span{&binding, 1},
                            std::span{&object_scene, 1}, diagnostic, options),
                    diagnostic);
                (void)prime_scene_hold_animation(*object_scene);
                set_render_scene_root_placement(*object_scene, model_placement);
            } else {
                require(add_item_visual_models(*object_scene, resources, &object.visual, "Prepared area item"), "Item assembly failed");
                require(place_item_visual_models(*object_scene, object.ground_rotation, model_placement, "Prepared area item"), "Item ground placement failed");
            }
            scene.source_load_events.insert(scene.source_load_events.end(),
                object_scene->source_load_events.begin(), object_scene->source_load_events.end());
            model_loaded = append_render_models(scene, *object_scene, info) != 0;
        } else if (owner.type == ObjectType::door || owner.type == ObjectType::placeable || owner.type == ObjectType::waypoint) {
            if (owner.type == ObjectType::placeable) {
                Location location;
                location.position = object.spatial.position;
                location.orientation = object.spatial.orientation;
                append_placeable_table_lights(scene, location, &object.visual, owner);
            }
            for (const auto& row : object.visual.models) {
                if (row.model.empty()) { continue; }
                auto model = load_area_static_model(cache, resources, row.model.view(), "Prepared area object");
                if (model && owner.type != ObjectType::placeable && !object.visual.hold_animation.empty()) {
                    // Resolve the supplied pose before moving the instance into
                    // the area. Existing transfer retains animation/particle data.
                    PreviewScene posed;
                    posed.owns_root_object = false;
                    posed.hold_animation = object.visual.hold_animation.view();
                    const auto index = add_placed_render_model(posed, std::move(model), model_placement);
                    if (index != kInvalidModelInstanceIndex) {
                        (void)prime_scene_hold_animation(posed);
                        model_loaded = append_render_models(scene, posed, info) != 0;
                    }
                    break;
                }
                const auto index = add_placed_render_model(scene, std::move(model), model_placement);
                if (index != kInvalidModelInstanceIndex) {
                    scene.static_area_model_info[index] = info;
                    append_render_model_authored_lights(scene, index);
                    model_loaded = true;
                }
                break;
            }
        }
        auto overlay = object.overlay;
        overlay.object = owner;
        overlay.position = object.spatial.position;
        overlay.placement = placement;
        if (options.visual_render_mode == ObjectVisualRenderMode::toolset && object.helper != UINT32_MAX && object.helper_available) {
            const auto& helper = helpers[object.helper];
            if (helper.render) {
                auto model = load_area_static_model(cache, resources, helper.model, "Prepared area helper");
                const auto index = add_placed_render_model(scene, std::move(model),
                    glm::scale(placement, glm::vec3{helper.scale}));
                if (index != kInvalidModelInstanceIndex) {
                    scene.static_area_model_info[index] = info;
                    scene.static_model_instance(index)->shadow = {};
                    model_loaded = true;
                }
            } else {
                overlay.spawn_model = helper.model;
                overlay.spawn_scale = helper.scale;
            }
        }
        if (options.visual_render_mode == ObjectVisualRenderMode::toolset && object.has_overlay) {
            overlay.marker_model_loaded = model_loaded;
            overlays.push_back(overlay);
        }
    }
    require(build_object_overlays(overlays, scene, diagnostic), diagnostic);
}

} // namespace

bool build_placed_object_visual_scenes(PreviewRenderResources& resources,
    std::span<const PreparedAreaObject> input, std::span<const CreatureModelBinding> creatures,
    std::span<const ToolsetModelDisplay> helpers, std::span<std::unique_ptr<PreviewScene>> output,
    std::string& diagnostic, PreviewSceneLoadOptions options)
{
    ERRARE("[viewer/prepared] build placed objects {} output {}", input.size(), output.size());
    diagnostic.clear();
    try {
        require_with_context(!input.empty() && input.size() <= 16 && input.size() == output.size(),
            "Placed object scene batch requires 1..16 matching slots");
        require_with_context(options.visual_render_mode == ObjectVisualRenderMode::game
                || options.visual_render_mode == ObjectVisualRenderMode::toolset,
            "Invalid placed object render mode");
        std::vector<uint64_t> identities;
        validate_prepared_area_objects(input, creatures, helpers, identities, diagnostic);
        std::ranges::sort(identities);
        require_with_context(std::adjacent_find(identities.begin(), identities.end()) == identities.end(),
            "Duplicate placed object identity");
        // Replacement owners remain individually movable, including static-model
        // objects; tile batching belongs to the retained area.
        options.area_object_editing = true;
        resources.prepare_area_static_models(nw::kernel::resman().generation());
        AreaStaticModelCache cache;
        std::vector<std::unique_ptr<PreviewScene>> staged;
        staged.reserve(input.size());
        for (const auto& object : input) {
            ERRARE("[viewer/prepared] build placed owner {}", object.visual.owner.to_ull());
            auto scene = std::make_unique<PreviewScene>();
            scene->owns_root_object = false;
            scene->external_object_identities = true;
            scene->active_object = object.visual.owner;
            append_prepared_area_objects(resources, {&object, 1}, creatures, helpers, cache, *scene, options, diagnostic);
            sync_model_instance_runtime_state(*scene);
            scene->rebuild_load_report("Prepared placed object", "object_visual");
            staged.push_back(std::move(scene));
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        diagnostic = error_with_context(ex.what());
        return false;
    }
}

bool build_area_visual_scenes(PreviewRenderResources& resources,
    std::span<const PreparedAreaVisual> input,
    std::span<std::unique_ptr<PreviewScene>> output, std::string& diagnostic,
    PreviewSceneLoadOptions options)
{
    diagnostic.clear();
    try {
        const auto require = [](bool value, const std::string& error) { if (!value) { throw std::runtime_error(error); } };
        require(input.size() == output.size() && input.size() <= 16, "Invalid prepared area batch capacity");
        require(options.visual_render_mode == ObjectVisualRenderMode::game
                || options.visual_render_mode == ObjectVisualRenderMode::toolset,
            "Invalid prepared area render mode");
        // Tile/object/recipe checks precede loading. Overlay generation also
        // rejects atomically. The adapter validates the complete wire schema,
        // budgets, context and acquisition/publication scope before this call.
        std::vector<uint64_t> identities;
        for (const auto& area : input) {
            require(area.width > 0 && area.height > 0 && area.width <= INT16_MAX && area.height <= INT16_MAX
                    && area.tiles.size() <= 65536 && uint64_t(area.width) * area.height == area.tiles.size()
                    && area.tile_models.size() == area.tiles.size()
                    && std::isfinite(area.tile_height) && area.tile_height > 0
                    && area.objects.size() <= 4096
                    && (static_cast<uint32_t>(area.flags) & ~static_cast<uint32_t>(AreaFlags::interior | AreaFlags::underground | AreaFlags::natural)) == 0
                    && std::isfinite(area.weather.fog_clip_distance),
                "Invalid prepared area dimensions or columns");
            for (size_t i = 0; i < area.tiles.size(); ++i) {
                const auto& tile = area.tiles[i];
                require(tile.orientation >= 0 && tile.orientation <= 3 && tile.id >= kAreaTileVoidId,
                    "Invalid prepared tile");
                const auto model = area.tile_models[i];
                require(model == UINT32_MAX || (model < area.tile_model_names.size() && !area.tile_model_names[model].empty() && area.tile_model_names[model].size() <= Resref::maximum_size && area.tile_model_names[model].find('\0') == std::string::npos),
                    "Invalid prepared tile model index");
            }
            validate_prepared_area_objects(area.objects, area.creatures, area.helpers, identities, diagnostic);
        }
        std::ranges::sort(identities);
        require(std::adjacent_find(identities.begin(), identities.end()) == identities.end(), "Duplicate prepared object identity");
        std::vector<std::unique_ptr<PreviewScene>> staged;
        for (const auto& area : input) {
            auto scene = std::make_unique<PreviewScene>();
            scene->owns_root_object = false;
            scene->external_object_identities = true;
            scene->is_area = true;
            scene->area_width = area.width;
            scene->area_height = area.height;
            scene->area_flags = area.flags;
            scene->area_weather = area.weather;
            scene->area_tiles.assign(area.tiles.begin(), area.tiles.end());
            scene->area_tile_model_indices.assign(area.tiles.size(), kInvalidModelInstanceIndex);
            resources.prepare_area_static_models(nw::kernel::resman().generation());
            AreaStaticModelCache cache;
            float max_z = std::numeric_limits<float>::lowest();
            for (size_t i = 0; i < area.tiles.size(); ++i) {
                if (area.tile_models[i] == UINT32_MAX) { continue; }
                const auto& tile = area.tiles[i];
                const auto x = static_cast<int32_t>(i % area.width), y = static_cast<int32_t>(i / area.width);
                glm::mat4 placement;
                require(build_area_tile_world_transform(area.tile_height, {x, y, tile.height, tile.orientation}, placement),
                    "Invalid prepared tile placement");
                auto model = load_area_static_model(cache, resources, area.tile_model_names[area.tile_models[i]], "Prepared area tile");
                require(bool(model), "Required prepared tile model failed to load");
                const auto index = add_placed_render_model(*scene, std::move(model), placement);
                require(index != kInvalidModelInstanceIndex, "Cannot add prepared tile model");
                scene->area_tile_model_indices[i] = index;
                auto* instance = scene->static_model_instance(index);
                require(instance != nullptr, "Cannot create prepared tile instance");
                instance->scene_animation_enabled = instance->animation.enabled = false;
                append_tile_render_model_lights(*scene, index, tile, x, y);
                scene->static_area_model_info[index] = {.kind = ObjectType::tile,
                    .tile_x = static_cast<int16_t>(x),
                    .tile_y = static_cast<int16_t>(y),
                    .tile_orientation = static_cast<uint8_t>(tile.orientation),
                    .static_candidate = true};
                max_z = std::max(max_z, static_cast<float>(tile.height) * area.tile_height);
            }
            append_prepared_area_objects(resources, area.objects, area.creatures, area.helpers, cache, *scene, options, diagnostic);
            scene->area_overlay_z = max_z == std::numeric_limits<float>::lowest() ? 0.0f : max_z;
            scene->area_render_scene = std::make_unique<AreaRenderScene>();
            scene->area_render_scene->rebuild(*scene);
            scene->rebuild_load_report("Prepared area", "area_visual");
            staged.push_back(std::move(scene));
        }
        std::move(staged.begin(), staged.end(), output.begin());
        return true;
    } catch (const std::exception& error) {
        diagnostic = error.what();
        return false;
    }
}

namespace {

bool contains_object(std::span<const nw::ObjectHandle> objects, nw::ObjectHandle object)
{
    return std::find(objects.begin(), objects.end(), object) != objects.end();
}

bool contains_instance_handle(
    std::span<const nw::render::ModelInstanceHandle> handles,
    nw::render::ModelInstanceHandle handle)
{
    return std::find(handles.begin(), handles.end(), handle) != handles.end();
}

bool valid_scene_model_columns(const PreviewScene& scene) noexcept
{
    constexpr size_t max_model_count = std::numeric_limits<uint32_t>::max();
    return scene.static_models.size() <= max_model_count
        && scene.model_attachments.size() < kInvalidSceneModelAttachmentBindingIndex
        && scene.static_models.size() == scene.static_model_instance_handles.size()
        && scene.static_models.size() == scene.static_model_attachment_binding_indices.size()
        && scene.static_models.size() == scene.static_area_model_info.size();
}

void destroy_scene_instance(
    PreviewScene& scene, nw::render::ModelInstanceHandle handle) noexcept
{
    if (auto* instance = scene.model_instances.get(handle)) {
        for (const auto material : instance->material_override_handles) {
            scene.material_overrides.destroy(material);
        }
    }
    scene.model_instances.destroy(handle);
}

void rebuild_scene_model_summaries(PreviewScene& scene)
{
    scene.vertex_count = 0;
    scene.index_count = 0;
    scene.has_water = false;
    scene.has_gltf_models = false;
    bool has_bounds = false;
    const auto append_bounds = [&scene, &has_bounds](const Bounds& bounds) {
        if (!has_bounds) {
            scene.bounds = bounds;
            has_bounds = true;
            return;
        }
        scene.bounds.min = glm::min(scene.bounds.min, bounds.min);
        scene.bounds.max = glm::max(scene.bounds.max, bounds.max);
    };

    for (const auto& model : scene.static_models) {
        if (!model) {
            continue;
        }
        for (const auto& primitive : model->primitives) {
            scene.vertex_count += primitive.vertices.valid() ? primitive.index_count : 0;
            scene.index_count += primitive.index_count;
        }
        scene.has_water = scene.has_water || render_model_contains_water(*model);
        scene.has_gltf_models = scene.has_gltf_models
            || model->source_kind == nw::render::ModelAssetSourceKind::gltf;
        append_bounds(model->bounds);
    }
    if (!has_bounds) {
        scene.bounds = {};
    }
}

struct SceneModelRemoval {
    std::vector<uint32_t> render_index_map;
    std::vector<nw::render::ModelInstanceHandle> handles;
    uint32_t removed_count = 0;
};

std::optional<SceneModelRemoval> remove_model_rows(
    PreviewScene& scene, std::span<const uint8_t> remove_render)
{
    if (!valid_scene_model_columns(scene) || remove_render.size() != scene.static_models.size()) {
        return std::nullopt;
    }

    scene.palette_resource_generation = 0;
    scene.model_palette_rows.clear();
    SceneModelRemoval removal;
    removal.render_index_map.assign(scene.static_models.size(), nw::render::kInvalidModelInstanceIndex);
    for (size_t i = 0; i < scene.static_models.size(); ++i) {
        if (remove_render[i] != 0u) {
            removal.handles.push_back(scene.static_model_instance_handles[i]);
        }
    }
    if (removal.handles.empty()) {
        for (size_t index = 0; index < removal.render_index_map.size(); ++index) {
            removal.render_index_map[index] = static_cast<uint32_t>(index);
        }
        return removal;
    }

    for (const auto& binding : scene.model_attachments) {
        const bool remove_child = contains_instance_handle(removal.handles, binding.child_instance_handle);
        const bool remove_owner = contains_instance_handle(removal.handles, binding.owner_instance_handle);
        if (remove_child != remove_owner) {
            return std::nullopt;
        }
    }

    std::erase_if(scene.particles, [&removal](const SceneParticleSystem& particles) {
        return contains_instance_handle(removal.handles, particles.owner_instance_handle);
    });
    std::erase_if(scene.model_attachments, [&removal](const auto& binding) {
        return contains_instance_handle(removal.handles, binding.child_instance_handle);
    });

    size_t write = 0;
    for (size_t read = 0; read < scene.static_models.size(); ++read) {
        if (remove_render[read] != 0u) {
            destroy_scene_instance(scene, scene.static_model_instance_handles[read]);
            continue;
        }
        removal.render_index_map[read] = static_cast<uint32_t>(write);
        if (write != read) {
            scene.static_models[write] = std::move(scene.static_models[read]);
            scene.static_model_instance_handles[write] = scene.static_model_instance_handles[read];
            scene.static_area_model_info[write] = scene.static_area_model_info[read];
        }
        if (auto* instance = scene.model_instances.get(scene.static_model_instance_handles[write])) {
            instance->render_model_index = static_cast<uint32_t>(write);
        }
        ++write;
    }
    scene.static_models.resize(write);
    scene.static_model_instance_handles.resize(write);
    scene.static_area_model_info.resize(write);
    scene.static_model_attachment_binding_indices.assign(
        write, kInvalidSceneModelAttachmentBindingIndex);

    for (size_t i = 0; i < scene.model_attachments.size(); ++i) {
        const auto child = scene.model_attachments[i].child_instance_handle;
        const auto render = std::find(scene.static_model_instance_handles.begin(),
            scene.static_model_instance_handles.end(), child);
        if (render != scene.static_model_instance_handles.end()) {
            scene.static_model_attachment_binding_indices[static_cast<size_t>(
                std::distance(scene.static_model_instance_handles.begin(), render))]
                = static_cast<uint32_t>(i);
        }
    }

    for (auto& particles : scene.particles) {
        if (particles.owner_model_index < removal.render_index_map.size()) {
            particles.owner_model_index = removal.render_index_map[particles.owner_model_index];
        }
    }

    std::erase_if(scene.local_lights, [&remove_render](const SceneLocalLight& light) {
        return light.model_index < remove_render.size() && remove_render[light.model_index] != 0u;
    });
    for (auto& light : scene.local_lights) {
        if (light.model_index < removal.render_index_map.size()) {
            light.model_index = removal.render_index_map[light.model_index];
        }
    }

    for (auto& index : scene.area_tile_model_indices) {
        if (index < removal.render_index_map.size()) {
            index = removal.render_index_map[index];
        }
    }

    removal.removed_count = static_cast<uint32_t>(removal.handles.size());
    scene.invalidate_runtime_update_indices();
    rebuild_scene_model_summaries(scene);
    return removal;
}

std::optional<SceneModelRemoval> remove_object_model_rows(
    PreviewScene& scene, std::span<const nw::ObjectHandle> objects)
{
    if (!valid_scene_model_columns(scene)) { return std::nullopt; }
    std::vector<uint8_t> removed(scene.static_models.size());
    for (size_t index = 0; index < removed.size(); ++index) {
        removed[index] = !scene.is_area
            || contains_object(objects, scene.static_area_model_info[index].object);
    }
    auto result = remove_model_rows(scene, removed);
    if (result) {
        std::erase_if(scene.local_lights, [objects](const auto& light) {
            return light.source == SceneLocalLightSource::placeable_table
                && contains_object(objects, light.object);
        });
    }
    return result;
}

void validate_prepared_model_rows(const PreviewScene& scene)
{
    require_with_context(valid_scene_model_columns(scene), "Prepared visual model columns differ in size");
    for (size_t i = 0; i < scene.static_models.size(); ++i) {
        ERRARE("[viewer/prepared] model {}", i);
        const auto* instance = scene.static_model_instance(static_cast<uint32_t>(i));
        require_with_context(scene.static_models[i] && instance && instance->render_model_index == i,
            "Prepared visual model or instance is unavailable");
        const auto binding = scene.static_model_attachment_binding_indices[i];
        require_with_context(binding == kInvalidSceneModelAttachmentBindingIndex
                || (binding < scene.model_attachments.size() && scene.model_attachments[binding].child_instance_handle == scene.static_model_instance_handles[i]),
            "Prepared visual attachment index is invalid");
    }
    for (size_t i = 0; i < scene.model_attachments.size(); ++i) {
        const auto& row = scene.model_attachments[i];
        const auto* child = scene.model_instances.get(row.child_instance_handle);
        const auto* parent = scene.model_instances.get(row.owner_instance_handle);
        require_with_context(child && parent && child->render_model_index < scene.static_models.size()
                && parent->render_model_index < scene.static_models.size()
                && scene.static_model_instance_handles[child->render_model_index] == row.child_instance_handle
                && scene.static_model_instance_handles[parent->render_model_index] == row.owner_instance_handle
                && scene.static_model_attachment_binding_indices[child->render_model_index] == i,
            "Prepared visual attachment handles are invalid");
    }
    for (const auto& row : scene.particles) {
        require_with_context(row.owner_model_index < scene.static_models.size()
                && scene.static_model_instance_handles[row.owner_model_index] == row.owner_instance_handle
                && row.definition && row.system.effect == &row.definition->compiled.effect,
            "Prepared visual particle owner or definition is invalid");
    }
    for (const auto& row : scene.local_lights) {
        require_with_context(row.model_index < scene.static_models.size()
                || (row.source == SceneLocalLightSource::placeable_table
                    && (scene.is_area || row.object == scene.active_object)),
            "Prepared visual light has no model owner");
    }
}

void validate_prepared_object(const PreviewScene& scene)
{
    require_with_context(!scene.is_area && !scene.area_render_scene && scene.external_object_identities && !scene.owns_root_object
            && scene.root_object == ObjectHandle{}
            && scene.valid_object_identity(scene.active_object),
        "Expected a detached external object visual");
    validate_prepared_model_rows(scene);
    for (const auto& row : scene.static_area_model_info) {
        require_with_context(row.object == ObjectHandle{} || (row.object == scene.active_object && row.kind == scene.active_object.type),
            "Prepared model row belongs to another object");
    }
}

void validate_prepared_creature(const PreviewScene& scene)
{
    validate_prepared_object(scene);
    require_with_context(scene.active_object.type == ObjectType::creature, "Expected a detached external Creature visual");
    require_with_context(scene.debug_shape_vertices.empty() && scene.debug_shape_indices.empty() && scene.debug_shape_ranges.empty()
            && scene.debug_shape_selection_points.empty() && scene.debug_shape_selection_ranges.empty()
            && scene.debug_shape_object_ranges.empty() && scene.sound_debug_dot_instances.empty(),
        "Prepared Creature placement/gallery does not support overlays");
}

// Transfer a complete attachment closure. Row indices/owners are preflighted;
// original particle instances move instead of being restarted by Scene::add.
void move_prepared_model_rows(PreviewScene& target, PreviewScene& source,
    std::span<const uint32_t> rows, ObjectHandle owner)
{
    std::vector<uint32_t> indices(source.static_models.size(), kInvalidModelInstanceIndex);
    for (const auto row : rows) {
        const auto next = static_cast<uint32_t>(target.static_models.size());
        indices[row] = next;
        auto& model = source.static_models[row];
        const auto handle = target.model_instances.create(make_common_render_model_instance(*model, next));
        target.static_models.push_back(std::move(model));
        target.static_model_instance_handles.push_back(handle);
        target.static_model_attachment_binding_indices.push_back(kInvalidSceneModelAttachmentBindingIndex);
        auto info = source.static_area_model_info[row];
        info.kind = owner.type;
        info.object = owner;
        target.static_area_model_info.push_back(info);
        move_render_model_runtime_state(target, source, row, next);
    }
    append_render_model_attachment_bindings(target, source, indices);
    size_t write = 0;
    for (size_t read = 0; read < source.particles.size(); ++read) {
        const auto next = indices[source.particles[read].owner_model_index];
        if (next != kInvalidModelInstanceIndex) {
            auto& moved = target.particles.emplace_back(std::move(source.particles[read]));
            moved.owner_model_index = next;
            moved.owner_instance_handle = target.static_model_instance_handles[next];
        } else {
            if (write != read) { source.particles[write] = std::move(source.particles[read]); }
            ++write;
        }
    }
    source.particles.erase(source.particles.begin() + static_cast<ptrdiff_t>(write), source.particles.end());
    for (const auto& light : source.local_lights) {
        if (light.source == SceneLocalLightSource::placeable_table && light.object == owner) {
            target.local_lights.push_back(light);
        } else if (light.model_index < indices.size() && indices[light.model_index] != kInvalidModelInstanceIndex) {
            auto& moved = target.local_lights.emplace_back(light);
            moved.model_index = indices[light.model_index];
        }
    }
    target.invalidate_runtime_update_indices();
}

} // namespace

bool compose_creature_gallery_scenes(std::vector<std::unique_ptr<PreviewScene>> input,
    std::unique_ptr<PreviewScene>& output, std::string& diagnostic)
{
    ERRARE("[viewer/gallery] compose {} children", input.size());
    try {
        require_with_context(input.size() <= 16, "Gallery exceeds 16 prepared children");
        std::vector<ObjectHandle> owners;
        std::vector<Bounds> bounds;
        owners.reserve(input.size());
        bounds.reserve(input.size());
        size_t models = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            ERRARE("[viewer/gallery] child {}", i);
            require_with_context(input[i] != nullptr, "Gallery child scene is missing");
            validate_prepared_creature(*input[i]);
            const auto owner = input[i]->active_object;
            require_with_context(std::ranges::find(owners, owner) == owners.end(), "Gallery child identity is repeated");
            owners.push_back(owner);
            models += input[i]->static_models.size();
        }
        require_with_context(models <= UINT32_MAX, "Gallery model index capacity exceeded");
        for (auto& child : input) {
            (void)prime_scene_hold_animation(*child);
            bounds.push_back(child->current_bounds());
        }
        const auto placements = gallery_placements(bounds);
        auto staged = std::make_unique<PreviewScene>();
        staged->external_object_identities = true;
        staged->owns_root_object = false;
        for (size_t i = 0; i < input.size(); ++i) {
            auto& child = *input[i];
            set_render_scene_root_placement(child, placements[i]);
            for (auto& light : child.local_lights) {
                light.position += glm::vec3(placements[i][3]);
            }
            std::vector<uint32_t> rows(child.static_models.size());
            for (uint32_t j = 0; j < rows.size(); ++j) {
                rows[j] = j;
            }
            move_prepared_model_rows(*staged, child, rows, owners[i]);
            for (auto& event : child.source_load_events) {
                event.message = fmt::format("Gallery child {} ({}): {}", i, owners[i].to_ull(), event.message);
                staged->source_load_events.push_back(std::move(event));
            }
        }
        sync_model_instance_runtime_state(*staged);
        refresh_scene_local_light_render_data(*staged);
        (void)refresh_scene_dynamic_local_light_render_data(*staged);
        rebuild_scene_model_summaries(*staged);
        staged->playback_prepared = true;
        staged->rebuild_load_report("Received gallery", "creature_gallery");
        output = std::move(staged);
        diagnostic.clear();
        return true;
    } catch (const std::exception& ex) {
        diagnostic = error_with_context(ex.what());
        return false;
    }
}

ObjectVisualRefreshResult place_prepared_creature_scenes(
    std::span<const AreaObjectTransformInput> transforms, std::span<std::unique_ptr<PreviewScene>> scenes)
{
    ERRARE("[viewer/prepared] place Creature scenes {} transforms {}", scenes.size(), transforms.size());
    bool changed = false;
    try {
        require_with_context(!scenes.empty() && scenes.size() <= 16 && scenes.size() == transforms.size(), "Prepared placement requires 1..16 matching rows");
        std::vector<glm::mat4> placements(scenes.size());
        const auto stats = build_area_object_world_transforms(transforms, placements);
        require_with_context(!stats.rejected_count, "Prepared placement has invalid spatial values");
        for (size_t i = 0; i < scenes.size(); ++i) {
            require_with_context(scenes[i] != nullptr && glm::all(glm::greaterThan(transforms[i].scale, glm::vec3{0.0f})), "Prepared placement requires a scene and positive scale");
            validate_prepared_creature(*scenes[i]);
        }
        changed = true;
        for (size_t i = 0; i < scenes.size(); ++i) {
            set_render_scene_root_placement(*scenes[i], placements[i]);
        }
        return {.status = ObjectVisualRefreshStatus::success, .object_count = static_cast<uint32_t>(scenes.size())};
    } catch (const std::exception& ex) {
        return {.status = changed ? ObjectVisualRefreshStatus::failed : ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = error_with_context(ex.what())};
    }
}

ObjectVisualRefreshResult exchange_prepared_area_visuals(PreviewScene& area, std::span<std::unique_ptr<PreviewScene>> scenes)
{
    ERRARE("[viewer/prepared] exchange area models {} object scenes {}", area.static_models.size(), scenes.size());
    bool changed = false;
    try {
        require_with_context(area.is_area && area.area_render_scene && area.external_object_identities && !area.owns_root_object
                && area.root_object == ObjectHandle{} && !scenes.empty() && scenes.size() <= 16,
            "Prepared exchange requires an external area and 1..16 scenes");
        validate_prepared_model_rows(area);
        std::vector<ObjectHandle> owners;
        size_t incoming = 0;
        for (const auto& scene : scenes) {
            require_with_context(scene && scene.get() != &area, "Prepared exchange scene is absent or aliases the area");
            validate_prepared_object(*scene);
            const auto owner = scene->active_object;
            ERRARE("[viewer/prepared] exchange owner {} models {}", owner.to_ull(), scene->static_models.size());
            require_with_context(std::ranges::find(owners, owner) == owners.end()
                    && std::ranges::count(area.area_objects, owner) == 1,
                "Prepared exchange owner is repeated or not an area member");
            owners.push_back(owner);
            incoming += scene->static_models.size();
        }
        require_with_context(incoming <= UINT32_MAX - area.static_models.size(), "Prepared exchange model capacity exceeded");
        std::vector<std::vector<uint32_t>> rows(scenes.size());
        std::vector<uint32_t> selected(area.static_models.size(), UINT32_MAX);
        for (uint32_t i = 0; i < area.static_models.size(); ++i) {
            const auto owner = std::ranges::find(owners, area.static_area_model_info[i].object);
            if (owner != owners.end()) {
                const auto index = static_cast<uint32_t>(owner - owners.begin());
                selected[i] = index;
                rows[index].push_back(i);
            }
        }
        for (const auto& attachment : area.model_attachments) {
            const auto* child = area.model_instances.get(attachment.child_instance_handle);
            const auto* parent = area.model_instances.get(attachment.owner_instance_handle);
            require_with_context(child && parent && child->render_model_index < selected.size() && parent->render_model_index < selected.size()
                    && selected[child->render_model_index] == selected[parent->render_model_index],
                "Prepared exchange attachment is invalid or crosses object ownership");
        }
        std::vector<std::unique_ptr<PreviewScene>> displaced(scenes.size());
        for (size_t i = 0; i < scenes.size(); ++i) {
            displaced[i] = std::make_unique<PreviewScene>();
            displaced[i]->owns_root_object = false;
            displaced[i]->external_object_identities = true;
            displaced[i]->active_object = owners[i];
        }
        const auto overlays = exchange_area_debug_geometry(area, scenes, displaced);
        require_with_context(overlays.ok(), overlays.diagnostic);
        changed = true;
        for (size_t i = 0; i < scenes.size(); ++i) {
            move_prepared_model_rows(*displaced[i], area, rows[i], owners[i]);
            sync_model_instance_runtime_state(*displaced[i]);
            refresh_scene_local_light_render_data(*displaced[i]);
            rebuild_scene_model_summaries(*displaced[i]);
        }
        const auto removal = remove_object_model_rows(area, owners);
        require_with_context(removal.has_value(), "Prepared exchange could not compact original model rows");
        for (size_t i = 0; i < scenes.size(); ++i) {
            std::vector<uint32_t> all(scenes[i]->static_models.size());
            for (uint32_t j = 0; j < all.size(); ++j) {
                all[j] = j;
            }
            move_prepared_model_rows(area, *scenes[i], all, owners[i]);
        }
        sync_model_instance_runtime_state(area);
        refresh_scene_local_light_render_data(area);
        rebuild_scene_model_summaries(area);
        if (!area.area_render_scene->rebuild_dynamic_records(area, true)) { area.area_render_scene->rebuild(area); }
        require_with_context(refresh_scene_light_debug_geometry(area), "Prepared exchange could not refresh light overlays");
        std::ranges::move(displaced, scenes.begin());
        return {.status = ObjectVisualRefreshStatus::success, .object_count = static_cast<uint32_t>(owners.size()), .removed_model_count = removal->removed_count, .added_model_count = static_cast<uint32_t>(incoming)};
    } catch (const std::exception& ex) {
        return {.status = changed ? ObjectVisualRefreshStatus::failed : ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = error_with_context(ex.what())};
    }
}

ObjectVisualRefreshResult update_prepared_area_memberships(PreviewScene& area,
    std::span<const ObjectHandle> removed, std::span<std::unique_ptr<PreviewScene>> inserted)
{
    ERRARE("[viewer/prepared] membership removals {} insertions {}", removed.size(), inserted.size());
    bool changed = false;
    try {
        require_with_context(area.is_area && area.area_render_scene && area.external_object_identities
                && !area.owns_root_object && area.root_object == ObjectHandle{}
                && removed.size() + inserted.size() > 0 && removed.size() + inserted.size() <= 128,
            "Prepared membership requires an external area and 1..128 changes");
        validate_prepared_model_rows(area);
        std::vector<ObjectHandle> members = area.area_objects;
        std::vector<ObjectHandle> checked;
        for (const auto owner : removed) {
            require_with_context(std::ranges::count(members, owner) == 1
                    && std::ranges::find(checked, owner) == checked.end(),
                "Prepared removal is absent or repeated");
            checked.push_back(owner);
        }
        std::erase_if(members, [&](auto owner) { return std::ranges::find(removed, owner) != removed.end(); });
        PreviewScene geometry;
        size_t incoming = 0;
        for (const auto& scene : inserted) {
            require_with_context(scene && scene.get() != &area, "Prepared insertion is absent or aliases the area");
            validate_prepared_object(*scene);
            const auto owner = scene->active_object;
            require_with_context(std::ranges::find(area.area_objects, owner) == area.area_objects.end()
                    && std::ranges::find(members, owner) == members.end(),
                "Prepared insertion already exists or overlaps a removal");
            members.push_back(owner);
            incoming += scene->static_models.size();
            auto displaced = std::make_unique<PreviewScene>();
            displaced->active_object = owner;
            const auto overlays = exchange_area_debug_geometry(geometry, {&scene, 1}, {&displaced, 1});
            require_with_context(overlays.ok(), overlays.diagnostic);
        }
        require_with_context(incoming <= UINT32_MAX - area.static_models.size(), "Prepared membership model capacity exceeded");
        for (const auto& attachment : area.model_attachments) {
            const auto* child = area.model_instances.get(attachment.child_instance_handle);
            const auto* parent = area.model_instances.get(attachment.owner_instance_handle);
            require_with_context(child && parent && child->render_model_index < area.static_models.size()
                    && parent->render_model_index < area.static_models.size()
                    && area.static_area_model_info[child->render_model_index].object == area.static_area_model_info[parent->render_model_index].object,
                "Prepared membership attachment crosses ownership");
        }
        const auto overlays = replace_area_debug_geometry(area, removed, geometry);
        require_with_context(overlays.ok(), overlays.diagnostic);
        changed = true;
        const auto removal = remove_object_model_rows(area, removed);
        require_with_context(removal.has_value(), "Prepared membership could not compact model rows");
        for (auto& scene : inserted) {
            std::vector<uint32_t> rows(scene->static_models.size());
            for (uint32_t i = 0; i < rows.size(); ++i) {
                rows[i] = i;
            }
            move_prepared_model_rows(area, *scene, rows, scene->active_object);
        }
        sync_model_instance_runtime_state(area);
        refresh_scene_local_light_render_data(area);
        rebuild_scene_model_summaries(area);
        if (!area.area_render_scene->rebuild_dynamic_records(area, true)) { area.area_render_scene->rebuild(area); }
        require_with_context(refresh_scene_light_debug_geometry(area), "Prepared membership could not refresh light overlays");
        area.area_objects.swap(members);
        if (std::ranges::find(removed, area.active_object) != removed.end()) { area.active_object = ObjectHandle{}; }
        for (auto& scene : inserted) {
            scene.reset();
        }
        return {.status = ObjectVisualRefreshStatus::success,
            .object_count = static_cast<uint32_t>(removed.size() + inserted.size()),
            .removed_model_count = removal->removed_count,
            .added_model_count = static_cast<uint32_t>(incoming)};
    } catch (const std::exception& ex) {
        return {.status = changed ? ObjectVisualRefreshStatus::failed : ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = error_with_context(ex.what())};
    }
}

namespace {

using AreaTileRefreshClock = std::chrono::steady_clock;

float area_tile_refresh_elapsed_seconds(
    AreaTileRefreshClock::time_point begin,
    AreaTileRefreshClock::time_point end) noexcept
{
    return std::chrono::duration<float>(end - begin).count();
}

} // namespace

AreaTransientVisualResult refresh_live_area_tiles(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    std::span<const uint32_t> tile_indices)
{
    const auto* area = scene.external_object_identities ? nullptr : nw::kernel::objects().get<nw::Area>(scene.root_object);
    if (!area || tile_indices.size() > area->tiles.size() || area->width <= 0 || area->height <= 0
        || uint64_t(area->width) * uint64_t(area->height) != area->tiles.size()) {
        return {.status = AreaTransientVisualStatus::invalid_input, .diagnostic = "Live area tile refresh requires a valid native grid"};
    }
    std::vector<AreaTileRefreshRow> rows;
    rows.reserve(tile_indices.size());
    for (const auto index : tile_indices) {
        if (index >= area->tiles.size()) {
            return {.status = AreaTransientVisualStatus::invalid_input, .diagnostic = "Live area tile refresh index is out of range"};
        }
        rows.push_back({index, area->tiles[index]});
    }
    return refresh_area_tiles(scene, resources, {area->handle(), area->width, area->height, area->tileset}, rows);
}

AreaTransientVisualResult refresh_area_tiles(
    PreviewScene& scene, PreviewRenderResources& resources,
    const AreaTilePreviewSource& source, std::span<const AreaTileRefreshRow> rows)
{
    AreaTransientVisualResult result;
    scene.last_area_tile_refresh_stats = {};
    if (rows.empty()) {
        result.diagnostic = "Live area tile refresh batch is empty";
        return result;
    }
    if (!scene.is_area || !scene.area_render_scene
        || (scene.external_object_identities ? scene.root_object != nw::ObjectHandle{} : source.area != scene.root_object)
        || source.area.type != nw::ObjectType::area
        || !source.tileset || source.width <= 0 || source.height <= 0
        || source.width > std::numeric_limits<int16_t>::max()
        || source.height > std::numeric_limits<int16_t>::max()
        || static_cast<uint64_t>(source.width)
                * static_cast<uint64_t>(source.height)
            != scene.area_tiles.size()
        || scene.area_width != source.width
        || scene.area_height != source.height
        || scene.area_tile_model_indices.size() != scene.area_tiles.size()
        || rows.size() > scene.area_tiles.size()
        || !std::isfinite(source.tileset->tile_height)
        || source.tileset->tile_height <= 0.0f) {
        result.status = AreaTransientVisualStatus::invalid_input;
        result.diagnostic = "Live area tile refresh input is invalid";
        return result;
    }
    auto& refresh_stats = scene.last_area_tile_refresh_stats;
    refresh_stats.changed_tile_count = static_cast<uint32_t>(
        rows.size());
    const auto model_prepare_begin = AreaTileRefreshClock::now();

    struct PendingTileRefresh {
        std::shared_ptr<nw::render::RenderModel> model;
        glm::mat4 placement{1.0f};
        nw::AreaTile tile;
        uint32_t tile_index = 0;
        uint32_t model_index = nw::render::kInvalidModelInstanceIndex;
        int16_t tile_x = -1;
        int16_t tile_y = -1;
    };
    std::vector<PendingTileRefresh> pending;
    pending.reserve(rows.size());
    resources.prepare_area_static_models(nw::kernel::resman().generation());
    AreaStaticModelCache static_model_cache;
    for (size_t index = 0; index < rows.size(); ++index) {
        const uint32_t tile_index = rows[index].index;
        if ((index > 0 && rows[index - 1].index >= tile_index)
            || tile_index >= scene.area_tiles.size()) {
            result.status = AreaTransientVisualStatus::invalid_input;
            result.diagnostic
                = "Live area tile refresh indices are not sorted and in range";
            return result;
        }
        const auto& tile = rows[index].tile;
        if (tile.id < nw::kAreaTileVoidId
            || (!nw::area_tile_is_void(tile) && static_cast<size_t>(tile.id) >= source.tileset->tiles.size())
            || tile.orientation < 0 || tile.orientation >= 4) {
            result.status = AreaTransientVisualStatus::invalid_input;
            result.diagnostic
                = "Live area tile refresh row is outside the tileset";
            return result;
        }
        const uint32_t model_index
            = scene.area_tile_model_indices[tile_index];
        std::shared_ptr<nw::render::RenderModel> model;
        if (!nw::area_tile_is_void(tile)) {
            const auto& tile_definition = source.tileset->tiles[static_cast<size_t>(tile.id)];
            model = load_area_static_model(static_model_cache, resources,
                tile_definition.model, "live area tile refresh");
        }
        const uint32_t tile_x
            = tile_index % static_cast<uint32_t>(source.width);
        const uint32_t tile_y
            = tile_index / static_cast<uint32_t>(source.width);
        glm::mat4 placement{1.0f};
        if ((model_index != nw::render::kInvalidModelInstanceIndex
                && (model_index >= scene.static_models.size()
                    || !scene.static_models[model_index] || !scene.static_model_instance(model_index)))
            || (!nw::area_tile_is_void(tile) && !model)
            || !nw::build_area_tile_world_transform(
                source.tileset->tile_height,
                nw::AreaTileTransformInput{
                    static_cast<int32_t>(tile_x),
                    static_cast<int32_t>(tile_y), tile.height,
                    tile.orientation},
                placement)) {
            result.status = AreaTransientVisualStatus::failed;
            result.diagnostic
                = "Live area tile refresh model could not be built";
            return result;
        }
        pending.push_back({
            .model = std::move(model),
            .placement = placement,
            .tile = tile,
            .tile_index = tile_index,
            .model_index = model_index,
            .tile_x = static_cast<int16_t>(tile_x),
            .tile_y = static_cast<int16_t>(tile_y),
        });
    }

    std::sort(pending.begin(), pending.end(),
        [](const PendingTileRefresh& lhs,
            const PendingTileRefresh& rhs) {
            return lhs.model_index < rhs.model_index;
        });
    if (std::adjacent_find(pending.begin(), pending.end(),
            [](const PendingTileRefresh& lhs,
                const PendingTileRefresh& rhs) {
                return lhs.model_index != nw::render::kInvalidModelInstanceIndex
                    && lhs.model_index == rhs.model_index;
            })
        != pending.end()) {
        result.status = AreaTransientVisualStatus::invalid_input;
        result.diagnostic = "Live area tile refresh model rows are not unique";
        return result;
    }

    std::vector<uint8_t> remove_models(scene.static_models.size());
    bool topology_changed = false;
    for (const auto& row : pending) {
        if (!row.model && row.model_index != nw::render::kInvalidModelInstanceIndex) {
            remove_models[row.model_index] = 1;
            topology_changed = true;
        } else if (row.model && row.model_index == nw::render::kInvalidModelInstanceIndex) {
            topology_changed = true;
        }
    }
    if (topology_changed && !remove_model_rows(scene, remove_models)) {
        result.status = AreaTransientVisualStatus::failed;
        result.diagnostic = "Live area tile rows could not be isolated";
        return result;
    }
    for (auto& row : pending) {
        row.model_index = scene.area_tile_model_indices[row.tile_index];
        if (row.model && row.model_index == nw::render::kInvalidModelInstanceIndex) {
            row.model_index = add_placed_render_model(scene, row.model, row.placement);
            if (row.model_index == nw::render::kInvalidModelInstanceIndex) {
                result.status = AreaTransientVisualStatus::failed;
                result.diagnostic = "Live area tile instance could not be appended";
                return result;
            }
            scene.area_tile_model_indices[row.tile_index] = row.model_index;
        }
    }
    std::sort(pending.begin(), pending.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.model_index < rhs.model_index;
    });
    std::vector<uint32_t> model_indices;
    std::vector<uint32_t> replaced_model_indices;
    std::vector<nw::AreaTile> light_tiles;
    for (const auto& row : pending) {
        if (row.model) {
            model_indices.push_back(row.model_index);
            light_tiles.push_back(row.tile);
        }
    }
    refresh_stats.model_prepare_seconds
        = area_tile_refresh_elapsed_seconds(
            model_prepare_begin, AreaTileRefreshClock::now());
    const auto instance_refresh_begin = AreaTileRefreshClock::now();
    scene.invalidate_runtime_update_indices();
    for (const auto& row : pending) {
        if (!row.model) { continue; }
        auto* instance = scene.static_model_instance(row.model_index);
        if (scene.static_models[row.model_index] != row.model) {
            for (const auto material :
                instance->material_override_handles) {
                scene.material_overrides.destroy(material);
            }
            scene.static_models[row.model_index] = row.model;
            *instance = make_common_render_model_instance(
                *row.model, row.model_index);
            replaced_model_indices.push_back(row.model_index);
            ++refresh_stats.replaced_model_count;
        } else {
            ++refresh_stats.retained_model_count;
        }
        instance->scene_animation_enabled = false;
        instance->animation.enabled = false;
        instance->root_transform = row.placement;
        nw::render::publish_render_model_static_node_world_transforms(
            *instance, *row.model);
        instance->current_bounds
            = transform_bounds(row.model->bounds, row.placement);
        instance->shadow
            = render_model_shadow_summary(*row.model,
                instance->current_bounds);
        scene.static_area_model_info[row.model_index] = {
            .kind = nw::ObjectType::tile,
            .tile_x = row.tile_x,
            .tile_y = row.tile_y,
            .tile_orientation
            = static_cast<uint8_t>(row.tile.orientation),
            .static_candidate = true,
        };
    }
    scene.rebuild_model_particles(replaced_model_indices);
    refresh_stats.instance_refresh_seconds
        = area_tile_refresh_elapsed_seconds(
            instance_refresh_begin, AreaTileRefreshClock::now());

    std::vector<uint32_t> changed_light_indices;
    const auto light_refresh_begin = AreaTileRefreshClock::now();
    auto light_refresh = refresh_scene_tile_model_lights(scene,
        model_indices, light_tiles, changed_light_indices);
    if (light_refresh == SceneTileLightRefreshStatus::invalid) {
        std::erase_if(scene.local_lights,
            [&model_indices](const SceneLocalLight& light) {
                return light.source
                    == SceneLocalLightSource::tile_model
                    && std::binary_search(model_indices.begin(),
                        model_indices.end(), light.model_index);
            });
        for (const auto& row : pending) {
            if (!row.model) { continue; }
            append_tile_render_model_lights(scene, row.model_index,
                row.tile, row.tile_x, row.tile_y);
        }
        refresh_scene_local_light_render_data(scene);
        light_refresh
            = SceneTileLightRefreshStatus::reindexed_rows;
    }
    if (topology_changed) { refresh_scene_local_light_render_data(scene); }
    refresh_stats.light_refresh_seconds
        = area_tile_refresh_elapsed_seconds(
            light_refresh_begin, AreaTileRefreshClock::now());
    const auto scene_summary_begin = AreaTileRefreshClock::now();
    rebuild_scene_model_summaries(scene);
    refresh_stats.scene_summary_seconds
        = area_tile_refresh_elapsed_seconds(
            scene_summary_begin, AreaTileRefreshClock::now());
    const auto record_refresh_begin = AreaTileRefreshClock::now();
    bool records_rebuilt = false;
    if (!topology_changed) {
        records_rebuilt = light_refresh == SceneTileLightRefreshStatus::stable_rows
            ? scene.area_render_scene->rebuild_tile_records_with_stable_light_rows(
                  scene, model_indices, replaced_model_indices, changed_light_indices)
            : scene.area_render_scene->rebuild_tile_records(scene, model_indices);
    }
    if (!records_rebuilt) { scene.area_render_scene->rebuild(scene); }
    refresh_stats.record_refresh_seconds
        = area_tile_refresh_elapsed_seconds(
            record_refresh_begin, AreaTileRefreshClock::now());

    if (!refresh_scene_light_debug_geometry(scene)) {
        result.status = AreaTransientVisualStatus::failed;
        result.diagnostic = "Area light debug geometry refresh failed";
        return result;
    }
    for (const auto& row : pending) {
        scene.area_tiles[row.tile_index] = row.tile;
    }
    result.status = AreaTransientVisualStatus::success;
    result.object_count = static_cast<uint32_t>(pending.size());
    result.model_count = static_cast<uint32_t>(pending.size());
    return result;
}

static bool apply_area_tile_preview_ghost(
    PreviewScene& scene, uint32_t model_index)
{
    if (model_index >= scene.static_models.size()
        || !scene.static_models[model_index]) {
        return false;
    }
    auto* instance = scene.static_model_instance(model_index);
    if (!instance) {
        return false;
    }

    for (const auto handle : instance->material_override_handles) {
        scene.material_overrides.destroy(handle);
    }
    const auto& materials = scene.static_models[model_index]->materials;
    instance->material_override_handles.clear();
    instance->material_override_handles.reserve(materials.size());
    constexpr float k_ghost_opacity = 0.20f;
    for (const auto& material : materials) {
        auto ghost = material;
        ghost.albedo.a *= k_ghost_opacity;
        ghost.alpha_mode = nw::render::MaterialMode::transparent;
        instance->material_override_handles.push_back(
            scene.material_overrides.create(
                nw::render::ModelMaterialOverride{
                    .material = std::move(ghost),
                }));
    }
    instance->shadow = {};
    return true;
}

AreaTransientVisualResult update_area_tile_previews(
    PreviewScene& scene, PreviewRenderResources& resources,
    std::span<const AreaTilePreviewRow> rows, AreaTilePreviewLease& lease)
{
    if (scene.external_object_identities) {
        return {.status = AreaTransientVisualStatus::invalid_input, .diagnostic = "External tile previews require an explicit source"};
    }
    const auto* native = nw::kernel::objects().get<nw::Area>(scene.root_object);
    const auto source = native
        ? AreaTilePreviewSource{native->handle(), native->width, native->height, native->tileset}
        : AreaTilePreviewSource{};
    return update_area_tile_previews(scene, resources, source, rows, lease);
}

AreaTransientVisualResult update_area_tile_previews(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    const AreaTilePreviewSource& source,
    std::span<const AreaTilePreviewRow> rows,
    AreaTilePreviewLease& lease)
{
    AreaTransientVisualResult result;
    if (rows.empty()) {
        result.diagnostic = "Area tile preview batch is empty";
        return result;
    }
    const auto* area = &source;
    if (!scene.is_area || !scene.area_render_scene
        || (scene.external_object_identities ? scene.root_object != nw::ObjectHandle{} : source.area != scene.root_object)
        || source.width != scene.area_width || source.height != scene.area_height
        || source.area.type != nw::ObjectType::area
        || (lease.active
            && (lease.preview_objects.size()
                    != lease.preview_model_indices.size()
                || (lease.preview_objects.empty()
                    && lease.suppressed_tile_model_indices.empty())))
        || !area->tileset || area->width <= 0 || area->height <= 0
        || static_cast<uint64_t>(area->width)
                * static_cast<uint64_t>(area->height)
            != scene.area_tiles.size()
        || !std::isfinite(area->tileset->tile_height)
        || area->tileset->tile_height <= 0.0f
        || scene.area_tile_model_indices.size() != scene.area_tiles.size()
        || rows.size() > std::numeric_limits<uint32_t>::max()
        || scene.static_models.size()
            > nw::render::kInvalidModelInstanceIndex - rows.size()) {
        result.status = AreaTransientVisualStatus::invalid_input;
        result.diagnostic = "Area tile preview input is invalid";
        return result;
    }

    for (size_t index = 1; index < rows.size(); ++index) {
        if (rows[index - 1].tile_index >= rows[index].tile_index) {
            result.status = AreaTransientVisualStatus::invalid_input;
            result.diagnostic
                = "Area tile preview rows are not strictly increasing";
            return result;
        }
    }

    struct PendingTilePreview {
        std::shared_ptr<nw::render::RenderModel> model;
        glm::mat4 placement{1.0f};
        uint32_t original_model_index = nw::render::kInvalidModelInstanceIndex;
        nw::ObjectHandle preview_object;
        int16_t tile_x = -1;
        int16_t tile_y = -1;
        uint8_t tile_orientation = 0;
    };
    std::vector<PendingTilePreview> pending;
    pending.reserve(rows.size());
    std::vector<uint32_t> suppressed_tile_model_indices;
    suppressed_tile_model_indices.reserve(rows.size());
    resources.prepare_area_static_models(nw::kernel::resman().generation());
    AreaStaticModelCache static_model_cache;
    for (const auto& row : rows) {
        const bool void_tile = row.tile_id == nw::kAreaTileVoidId;
        if (row.tile_index >= scene.area_tiles.size()
            || (!void_tile
                && (row.tile_id < 0
                    || static_cast<size_t>(row.tile_id)
                        >= area->tileset->tiles.size()))
            || (void_tile && row.orientation != 0)
            || (!void_tile
                && (row.orientation < 0 || row.orientation >= 4))) {
            result.status = AreaTransientVisualStatus::invalid_input;
            result.diagnostic = "Area tile preview row is outside the area or SET";
            return result;
        }
        const uint32_t original_model_index
            = scene.area_tile_model_indices[row.tile_index];
        if (scene.static_model_instance(original_model_index)) {
            suppressed_tile_model_indices.push_back(
                original_model_index);
        }
        if (void_tile) {
            continue;
        }
        const auto& tile = area->tileset->tiles[static_cast<size_t>(row.tile_id)];
        auto model = load_area_static_model(
            static_model_cache, resources, tile.model, "area tile preview");
        glm::mat4 placement{1.0f};
        const uint32_t tile_x
            = row.tile_index % static_cast<uint32_t>(area->width);
        const uint32_t tile_y
            = row.tile_index / static_cast<uint32_t>(area->width);
        if (!model
            || tile_x > static_cast<uint32_t>(
                   std::numeric_limits<int16_t>::max())
            || tile_y > static_cast<uint32_t>(
                   std::numeric_limits<int16_t>::max())
            || !nw::build_area_tile_world_transform(area->tileset->tile_height,
                nw::AreaTileTransformInput{
                    static_cast<int32_t>(tile_x),
                    static_cast<int32_t>(tile_y),
                    row.height,
                    row.orientation,
                },
                placement)) {
            result.status = AreaTransientVisualStatus::failed;
            result.diagnostic = "Area tile preview model could not be built";
            return result;
        }
        pending.push_back({
            .model = std::move(model),
            .placement = placement,
            .original_model_index = original_model_index,
            .preview_object = nw::ObjectHandle{
                .id = static_cast<nw::ObjectID>(row.tile_index),
                .type = nw::ObjectType::tile,
                .version = 1,
            },
            .tile_x = static_cast<int16_t>(tile_x),
            .tile_y = static_cast<int16_t>(tile_y),
            .tile_orientation = static_cast<uint8_t>(row.orientation),
        });
    }
    bool can_reuse = lease.active
        && lease.preview_model_indices.size() == pending.size()
        && lease.suppressed_tile_model_indices.size()
            == suppressed_tile_model_indices.size();
    for (size_t index = 0; can_reuse && index < pending.size(); ++index) {
        const uint32_t model_index = lease.preview_model_indices[index];
        can_reuse = model_index < scene.static_models.size()
            && scene.static_models[model_index]
            && scene.static_model_instance(model_index);
    }
    if (can_reuse) {
        bool models_changed = false;
        for (size_t index = 0; index < pending.size(); ++index) {
            const uint32_t model_index = lease.preview_model_indices[index];
            const auto& row = pending[index];
            auto* instance = scene.static_model_instance(model_index);
            const bool model_changed
                = scene.static_models[model_index] != row.model;
            if (model_changed) {
                models_changed = true;
                const auto owner_handle
                    = scene.static_model_instance_handles[model_index];
                std::erase_if(scene.particles,
                    [owner_handle](const SceneParticleSystem& particles) {
                        return particles.owner_instance_handle == owner_handle;
                    });
                for (const auto material : instance->material_override_handles) {
                    scene.material_overrides.destroy(material);
                }
                scene.static_models[model_index] = row.model;
                *instance = make_common_render_model_instance(
                    *row.model, model_index);
                instance->scene_animation_enabled = false;
                instance->animation.enabled = false;
                append_render_model_particle_systems(
                    scene, row.model, owner_handle, model_index, {});
            }
            instance->root_transform = row.placement;
            nw::render::publish_render_model_static_node_world_transforms(
                *instance, *scene.static_models[model_index]);
            instance->current_bounds = transform_bounds(
                scene.static_models[model_index]->bounds, row.placement);
            if (model_changed
                && !apply_area_tile_preview_ghost(scene, model_index)) {
                result.status = AreaTransientVisualStatus::failed;
                result.diagnostic
                    = "Area tile preview ghost could not be updated";
                return result;
            }
            instance->shadow = {};
            scene.static_area_model_info[model_index] = {
                .kind = nw::ObjectType::tile,
                .object = row.preview_object,
                .tile_x = row.tile_x,
                .tile_y = row.tile_y,
                .tile_orientation = row.tile_orientation,
                .tile_preview = true,
            };
        }
        lease.suppressed_tile_model_indices
            = std::move(suppressed_tile_model_indices);
        lease.preview_objects.clear();
        lease.preview_objects.reserve(pending.size());
        for (const auto& row : pending) {
            lease.preview_objects.push_back(row.preview_object);
        }
        if (models_changed) {
            rebuild_scene_model_summaries(scene);
        }
        if (!scene.area_render_scene->refresh_tile_preview_records(
                scene, lease.preview_model_indices)) {
            scene.area_render_scene->rebuild(scene);
        }
        if (!scene.area_render_scene
                ->set_tile_preview_suppressed_models(
                    lease.suppressed_tile_model_indices)) {
            scene.area_render_scene->rebuild(scene);
            result.status = AreaTransientVisualStatus::failed;
            result.diagnostic
                = "Area tile preview suppression could not be updated";
            return result;
        }
        result.status = AreaTransientVisualStatus::success;
        result.object_count = static_cast<uint32_t>(rows.size());
        result.model_count = static_cast<uint32_t>(pending.size());
        return result;
    }

    if (lease.active) {
        const bool removed_cached_rows
            = scene.area_render_scene->remove_tile_preview_records(
                lease.preview_model_indices);
        const auto removal = lease.preview_objects.empty()
            ? std::optional<SceneModelRemoval>{SceneModelRemoval{}}
            : remove_object_model_rows(scene, lease.preview_objects);
        if (!removal) {
            scene.area_render_scene->rebuild(scene);
            result.status = AreaTransientVisualStatus::failed;
            result.diagnostic
                = "Previous area tile preview rows could not be removed";
            return result;
        }
        if (!removed_cached_rows
            || !scene.area_render_scene
                ->set_tile_preview_suppressed_models({})) {
            scene.area_render_scene->rebuild(scene);
        }
        lease = {};
    }

    if (pending.empty() && suppressed_tile_model_indices.empty()) {
        result.status = AreaTransientVisualStatus::success;
        result.object_count = static_cast<uint32_t>(rows.size());
        return result;
    }

    std::vector<nw::ObjectHandle> preview_objects;
    std::vector<uint32_t> preview_model_indices;
    preview_objects.reserve(pending.size());
    preview_model_indices.reserve(pending.size());
    scene.static_models.reserve(scene.static_models.size() + pending.size());
    scene.static_model_instance_handles.reserve(
        scene.static_model_instance_handles.size() + pending.size());
    scene.static_model_attachment_binding_indices.reserve(
        scene.static_model_attachment_binding_indices.size() + pending.size());
    scene.static_area_model_info.reserve(
        scene.static_area_model_info.size() + pending.size());
    for (auto& row : pending) {
        const uint32_t model_index = add_placed_render_model(
            scene, std::move(row.model), row.placement);
        if (model_index == nw::render::kInvalidModelInstanceIndex) {
            (void)remove_object_model_rows(scene, preview_objects);
            scene.area_render_scene->rebuild(scene);
            result.status = AreaTransientVisualStatus::failed;
            result.diagnostic = "Area tile preview model append failed";
            return result;
        }
        scene.static_area_model_info[model_index] = {
            .kind = nw::ObjectType::tile,
            .object = row.preview_object,
            .tile_x = row.tile_x,
            .tile_y = row.tile_y,
            .tile_orientation = row.tile_orientation,
            .tile_preview = true,
        };
        preview_objects.push_back(row.preview_object);
        preview_model_indices.push_back(model_index);
        auto* instance = scene.static_model_instance(model_index);
        if (!instance) {
            (void)remove_object_model_rows(scene, preview_objects);
            scene.area_render_scene->rebuild(scene);
            result.status = AreaTransientVisualStatus::failed;
            result.diagnostic = "Area tile preview instance append failed";
            return result;
        }
        instance->scene_animation_enabled = false;
        instance->animation.enabled = false;
        if (!apply_area_tile_preview_ghost(scene, model_index)) {
            (void)remove_object_model_rows(scene, preview_objects);
            scene.area_render_scene->rebuild(scene);
            result.status = AreaTransientVisualStatus::failed;
            result.diagnostic = "Area tile preview ghost could not be created";
            return result;
        }
    }
    if (!scene.area_render_scene->append_tile_preview_records(
            scene, preview_model_indices)) {
        scene.area_render_scene->rebuild(scene);
    }
    if (!scene.area_render_scene->set_tile_preview_suppressed_models(
            suppressed_tile_model_indices)) {
        (void)remove_object_model_rows(scene, preview_objects);
        scene.area_render_scene->rebuild(scene);
        result.status = AreaTransientVisualStatus::failed;
        result.diagnostic
            = "Area tile preview suppression could not be created";
        return result;
    }
    lease = {
        .suppressed_tile_model_indices
        = std::move(suppressed_tile_model_indices),
        .preview_objects = std::move(preview_objects),
        .preview_model_indices = std::move(preview_model_indices),
        .active = true,
    };
    result.status = AreaTransientVisualStatus::success;
    result.object_count = static_cast<uint32_t>(rows.size());
    result.model_count = static_cast<uint32_t>(pending.size());
    return result;
}

AreaTransientVisualResult restore_area_tile_previews(
    PreviewScene& scene, AreaTilePreviewLease& lease)
{
    AreaTransientVisualResult result;
    if (!lease.active) {
        return result;
    }
    if (!scene.is_area || !scene.area_render_scene
        || lease.preview_objects.size()
            != lease.preview_model_indices.size()
        || (lease.preview_objects.empty()
            && lease.suppressed_tile_model_indices.empty())) {
        result.status = AreaTransientVisualStatus::invalid_input;
        result.diagnostic = "Area tile preview lease is invalid";
        return result;
    }
    std::vector<std::shared_ptr<nw::render::RenderModel>> retained_models;
    retained_models.reserve(lease.preview_model_indices.size());
    for (const uint32_t model_index : lease.preview_model_indices) {
        if (model_index >= scene.static_models.size()
            || !scene.static_models[model_index]) {
            result.status = AreaTransientVisualStatus::invalid_input;
            result.diagnostic = "Area tile preview model row is invalid";
            return result;
        }
        const auto& model = scene.static_models[model_index];
        if (std::find(retained_models.begin(), retained_models.end(), model)
            == retained_models.end()) {
            retained_models.push_back(model);
        }
    }
    const bool removed_cached_rows
        = scene.area_render_scene->remove_tile_preview_records(
            lease.preview_model_indices);
    const auto removal = lease.preview_objects.empty()
        ? std::optional<SceneModelRemoval>{SceneModelRemoval{}}
        : remove_object_model_rows(scene, lease.preview_objects);
    if (!removal) {
        scene.area_render_scene->rebuild(scene);
        result.status = AreaTransientVisualStatus::failed;
        result.diagnostic = "Area tile preview rows could not be removed";
        return result;
    }
    uint32_t restored = 0;
    for (const uint32_t model_index :
        lease.suppressed_tile_model_indices) {
        restored += scene.static_model_instance(model_index) ? 1u : 0u;
    }
    if (!removed_cached_rows
        || !scene.area_render_scene
            ->set_tile_preview_suppressed_models({})) {
        scene.area_render_scene->rebuild(scene);
    }
    result.object_count = removal->removed_count;
    result.model_count = restored;
    const uint32_t expected_restore_count
        = static_cast<uint32_t>(
            lease.suppressed_tile_model_indices.size());
    lease = {
        .retained_models = std::move(retained_models),
    };
    if (restored != expected_restore_count) {
        result.status = AreaTransientVisualStatus::failed;
        result.diagnostic = "Area tile preview original model restore was incomplete";
        return result;
    }
    result.status = AreaTransientVisualStatus::success;
    return result;
}

static std::unique_ptr<PreviewScene> load_area_object_visual(
    PreviewRenderResources& resources, nw::ObjectHandle object,
    std::string_view origin, PreviewSceneLoadOptions options)
{
    std::unique_ptr<PreviewScene> preview;
    if (object.type == nw::ObjectType::creature) {
        auto* creature = nw::kernel::objects().get<nw::Creature>(object);
        if (creature) {
            preview = load_area_creature_scene(resources, *creature, origin, options);
        }
    } else if (object.type == nw::ObjectType::door) {
        auto* door = nw::kernel::objects().get<nw::Door>(object);
        if (door) {
            preview = load_live_door_scene(
                resources, *door, std::filesystem::path{origin}, false);
        }
    } else if (object.type == nw::ObjectType::item) {
        auto* item = nw::kernel::objects().get<nw::Item>(object);
        if (item) {
            preview = load_area_item_scene(resources, *item, origin);
        }
    } else if (object.type == nw::ObjectType::placeable) {
        auto* placeable = nw::kernel::objects().get<nw::Placeable>(object);
        if (placeable) {
            preview = load_area_placeable_scene(resources, *placeable, origin, options);
        }
    } else if (object.type == nw::ObjectType::sound) {
        auto* sound = nw::kernel::objects().get<nw::Sound>(object);
        if (sound) {
            preview = load_live_sound_scene(resources, *sound, origin);
        }
    } else if (object.type == nw::ObjectType::store) {
        auto* store = nw::kernel::objects().get<nw::Store>(object);
        if (store) {
            preview = load_live_store_scene(resources, *store, origin);
        }
    } else if (object.type == nw::ObjectType::waypoint) {
        auto* waypoint = nw::kernel::objects().get<nw::Waypoint>(object);
        if (waypoint) {
            preview = load_live_waypoint_scene(
                resources, *waypoint, std::filesystem::path{origin});
            if (!preview || !scene_has_preview_model(*preview)) {
                preview = std::make_unique<PreviewScene>();
                if (!append_waypoint_debug_geometry(
                        *preview, *waypoint)) {
                    preview.reset();
                }
            }
        }
    } else if (object.type == nw::ObjectType::encounter || object.type == nw::ObjectType::trigger) {
        preview = std::make_unique<PreviewScene>();
        bool appended = false;
        if (object.type == nw::ObjectType::encounter) {
            const auto* encounter
                = nw::kernel::objects().get<nw::Encounter>(object);
            appended = encounter
                && append_encounter_debug_geometry(*preview, *encounter);
        } else if (object.type == nw::ObjectType::trigger) {
            const auto* trigger
                = nw::kernel::objects().get<nw::Trigger>(object);
            appended = trigger
                && append_trigger_debug_geometry(*preview, *trigger);
        }
        (void)appended; // Empty authored regions have no drawable rows.
    }
    if (preview && object.type == nw::ObjectType::waypoint) {
        const auto* waypoint = nw::kernel::objects().get<nw::Waypoint>(object);
        set_render_scene_root_placement(*preview, object_spatial_placement(*waypoint));
    }
    return preview;
}

bool prepare_object_ghosts(std::span<std::unique_ptr<PreviewScene>> scenes,
    float opacity, std::string& diagnostic)
{
    ERRARE("[viewer/ghosts] prepare scenes={} opacity={}", scenes.size(), opacity);
    diagnostic.clear();
    try {
        require_with_context(!scenes.empty() && scenes.size() <= 16 && std::isfinite(opacity)
                && opacity > 0.0f && opacity < 1.0f,
            "Invalid ghost batch or opacity");
        for (const auto& scene : scenes) {
            require_with_context(scene && !scene->is_area && scene->external_object_identities && !scene->owns_root_object
                    && scene->active_object != ObjectHandle{} && scene->active_object.type != ObjectType::area,
                "Ghost requires a detached externally identified object scene");
        }
        for (auto& scene : scenes) {
            for (size_t i = 0; i < scene->static_models.size(); ++i) {
                const auto& model = scene->static_models[i];
                auto* instance = scene->static_model_instance(i);
                if (!model || !instance) { continue; }
                instance->material_override_handles.resize(model->materials.size());
                for (size_t j = 0; j < model->materials.size(); ++j) {
                    auto& handle = instance->material_override_handles[j];
                    auto* override = scene->material_overrides.get(handle);
                    if (!override) {
                        handle = scene->material_overrides.create(ModelMaterialOverride{.material = model->materials[j]});
                        override = scene->material_overrides.get(handle);
                    }
                    if (!override) { throw std::runtime_error(error_with_context("Cannot allocate ghost material override")); }
                    override->material.albedo.a *= opacity;
                    override->material.alpha_mode = MaterialMode::transparent;
                }
                instance->shadow = {};
            }
            for (auto& vertex : scene->debug_shape_vertices) {
                vertex.color.a *= opacity;
            }
            for (auto& dot : scene->sound_debug_dot_instances) {
                dot.color.a *= opacity;
            }
            scene->particles.clear();
            scene->local_lights.clear();
            scene->render_local_lights.clear();
        }
        return true;
    } catch (const std::exception& ex) {
        diagnostic = error_with_context(ex.what());
        return false;
    }
}

AreaObjectPreviewAppendResult append_area_object_previews(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    std::span<const nw::ObjectHandle> objects,
    float opacity,
    PreviewSceneLoadOptions options)
{
    AreaObjectPreviewAppendResult result;
    if (objects.empty()) {
        result.diagnostic = "Area object preview batch is empty";
        return result;
    }
    if (!scene.is_area || !scene.area_render_scene || scene.root_object.type != nw::ObjectType::area
        || !std::isfinite(opacity) || opacity <= 0.0f || opacity >= 1.0f
        || objects.size() > std::numeric_limits<uint32_t>::max()) {
        result.status = AreaObjectPreviewAppendStatus::invalid_input;
        result.diagnostic = "Area object preview input is invalid";
        return result;
    }

    std::vector<nw::ObjectHandle> ordered{objects.begin(), objects.end()};
    std::sort(ordered.begin(), ordered.end());
    if (std::adjacent_find(ordered.begin(), ordered.end()) != ordered.end()) {
        result.status = AreaObjectPreviewAppendStatus::invalid_input;
        result.diagnostic = "Area object preview batch contains duplicate handles";
        return result;
    }

    std::vector<std::unique_ptr<PreviewScene>> previews;
    previews.reserve(objects.size());
    for (size_t i = 0; i < objects.size(); ++i) {
        const auto object = objects[i];
        const auto* spatial = nw::kernel::objects().components().find_spatial(object);
        if ((object.type != nw::ObjectType::creature
                && object.type != nw::ObjectType::door
                && object.type != nw::ObjectType::encounter
                && object.type != nw::ObjectType::item
                && object.type != nw::ObjectType::placeable
                && object.type != nw::ObjectType::sound
                && object.type != nw::ObjectType::store
                && object.type != nw::ObjectType::trigger
                && object.type != nw::ObjectType::waypoint)
            || !nw::kernel::objects().valid(object) || !spatial
            || spatial->area != scene.root_object.id) {
            result.status = AreaObjectPreviewAppendStatus::invalid_input;
            result.diagnostic = "Area object preview contains an invalid or wrong-area object";
            return result;
        }

        const std::string origin = fmt::format("placement preview {}", i);
        auto preview = load_area_object_visual(resources, object, origin, options);
        if (!preview
            || (!scene_has_preview_model(*preview)
                && preview->debug_shape_indices.empty()
                && preview->sound_debug_dot_instances.empty())) {
            result.status = AreaObjectPreviewAppendStatus::failed;
            result.diagnostic = "Area object preview visual construction failed";
            return result;
        }
        if (object.type == nw::ObjectType::creature) {
            prime_scene_hold_animation(*preview);
        }
        make_area_object_preview_translucent(*preview, opacity);
        previews.push_back(std::move(preview));
    }

    const size_t render_model_start = scene.static_model_instance_handles.size();
    size_t appended_models = 0;
    for (size_t i = 0; i < previews.size(); ++i) {
        const auto object = objects[i];
        if (scene_has_preview_model(*previews[i])) {
            appended_models += append_render_models(scene,
                *previews[i],
                AreaRenderSourceInfo{.kind = object.type, .object = object},
                false);
        }
        if ((!previews[i]->debug_shape_indices.empty()
                || !previews[i]->sound_debug_dot_instances.empty())
            && !append_debug_geometry(scene, *previews[i])) {
            result.status = AreaObjectPreviewAppendStatus::failed;
            result.diagnostic = "Area object preview debug geometry exceeds scene capacity";
            return result;
        }
    }

    for (size_t i = render_model_start; i < scene.static_model_instance_handles.size(); ++i) {
        if (auto* instance = scene.model_instances.get(scene.static_model_instance_handles[i])) {
            instance->shadow = {};
        }
    }

    scene.active_object = objects.front();
    if (!scene.area_render_scene->rebuild_dynamic_records(scene, false)) {
        scene.area_render_scene->rebuild(scene);
    }
    result.status = AreaObjectPreviewAppendStatus::success;
    result.object_count = static_cast<uint32_t>(objects.size());
    result.model_count = static_cast<uint32_t>(
        std::min<size_t>(appended_models, std::numeric_limits<uint32_t>::max()));
    return result;
}

AreaTransientVisualResult append_area_transient_visuals(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    std::span<const nw::ObjectHandle> objects,
    PreviewSceneLoadOptions options)
{
    AreaTransientVisualResult result;
    if (objects.empty()) {
        result.diagnostic = "Area transient visual batch is empty";
        return result;
    }
    if (!scene.is_area || !scene.area_render_scene
        || scene.root_object.type != nw::ObjectType::area
        || objects.size() > std::numeric_limits<uint32_t>::max()) {
        result.status = AreaTransientVisualStatus::invalid_input;
        result.diagnostic = "Area transient visual input is invalid";
        return result;
    }

    std::vector<nw::ObjectHandle> ordered{objects.begin(), objects.end()};
    std::sort(ordered.begin(), ordered.end());
    if (std::adjacent_find(ordered.begin(), ordered.end()) != ordered.end()) {
        result.status = AreaTransientVisualStatus::invalid_input;
        result.diagnostic = "Area transient visual batch contains duplicate handles";
        return result;
    }

    std::vector<std::unique_ptr<PreviewScene>> visuals;
    visuals.reserve(objects.size());
    for (size_t i = 0; i < objects.size(); ++i) {
        const auto object = objects[i];
        const auto* spatial = nw::kernel::objects().components().find_spatial(object);
        if ((object.type != nw::ObjectType::creature
                && object.type != nw::ObjectType::placeable)
            || !nw::kernel::objects().valid(object) || !spatial
            || spatial->area != scene.root_object.id) {
            result.status = AreaTransientVisualStatus::invalid_input;
            result.diagnostic = "Area transient visual contains an invalid or wrong-area object";
            return result;
        }

        const std::string origin = fmt::format("runtime transient {}", i);
        std::unique_ptr<PreviewScene> visual;
        if (object.type == nw::ObjectType::creature) {
            if (auto* creature = nw::kernel::objects().get<nw::Creature>(object)) {
                visual = load_area_creature_scene(resources, *creature, origin, options);
            }
        } else if (auto* placeable = nw::kernel::objects().get<nw::Placeable>(object)) {
            visual = load_area_placeable_scene(resources, *placeable, origin, options);
        }
        if (!visual) {
            result.status = AreaTransientVisualStatus::failed;
            result.diagnostic = "Area transient visual construction failed";
            return result;
        }
        if (object.type == nw::ObjectType::creature) {
            prime_scene_hold_animation(*visual);
        }
        visuals.push_back(std::move(visual));
    }

    const size_t light_count_before = scene.local_lights.size();
    size_t appended_models = 0;
    for (size_t i = 0; i < visuals.size(); ++i) {
        appended_models += append_render_models(scene,
            *visuals[i],
            AreaRenderSourceInfo{
                .kind = objects[i].type == nw::ObjectType::creature
                    ? nw::ObjectType::creature
                    : nw::ObjectType::placeable,
                .object = objects[i],
            });
    }

    const bool light_topology_changed
        = scene.local_lights.size() != light_count_before;
    if (!scene.area_render_scene->rebuild_dynamic_records(
            scene, light_topology_changed)) {
        scene.area_render_scene->rebuild(scene);
    }
    result.status = AreaTransientVisualStatus::success;
    result.object_count = static_cast<uint32_t>(objects.size());
    result.model_count = static_cast<uint32_t>(
        std::min<size_t>(appended_models, std::numeric_limits<uint32_t>::max()));
    return result;
}

AreaTransientVisualResult remove_area_transient_visuals(
    PreviewScene& scene,
    std::span<const nw::ObjectHandle> objects)
{
    AreaTransientVisualResult result;
    if (objects.empty()) {
        result.diagnostic = "Area transient visual removal batch is empty";
        return result;
    }
    if (!scene.is_area || !scene.area_render_scene
        || scene.root_object.type != nw::ObjectType::area
        || objects.size() > std::numeric_limits<uint32_t>::max()) {
        result.status = AreaTransientVisualStatus::invalid_input;
        result.diagnostic = "Area transient visual removal input is invalid";
        return result;
    }

    std::vector<nw::ObjectHandle> ordered{objects.begin(), objects.end()};
    std::sort(ordered.begin(), ordered.end());
    if (std::adjacent_find(ordered.begin(), ordered.end()) != ordered.end()) {
        result.status = AreaTransientVisualStatus::invalid_input;
        result.diagnostic = "Area transient visual removal contains duplicate handles";
        return result;
    }

    const size_t light_count_before = scene.local_lights.size();
    auto removal = remove_object_model_rows(scene, objects);
    if (!removal || removal->removed_count == 0) {
        result.status = AreaTransientVisualStatus::failed;
        result.diagnostic = "Area transient visual rows were not found";
        return result;
    }

    const bool light_topology_changed
        = scene.local_lights.size() != light_count_before;
    if (light_topology_changed) {
        refresh_scene_local_light_render_data(scene);
    }
    if (!scene.area_render_scene->rebuild_dynamic_records(
            scene, light_topology_changed)) {
        scene.area_render_scene->rebuild(scene);
    }
    result.status = AreaTransientVisualStatus::success;
    result.object_count = static_cast<uint32_t>(objects.size());
    result.model_count = removal->removed_count;
    return result;
}

ObjectVisualRefreshResult replace_area_object_visuals(
    PreviewScene& scene, PreviewRenderResources& resources,
    std::span<const nw::ObjectHandle> removed,
    std::span<const nw::ObjectHandle> added, PreviewSceneLoadOptions options, nw::ObjectHandle source_area)
{
    if (source_area.type == nw::ObjectType::invalid) { source_area = scene.root_object; }
    if (!scene.is_area || !scene.area_render_scene || source_area.type != nw::ObjectType::area
        || !nw::kernel::objects().valid(source_area)) {
        return {.status = ObjectVisualRefreshStatus::invalid_input, .diagnostic = "Invalid visual source area"};
    }
    for (const auto handles : {removed, added}) {
        std::vector<nw::ObjectHandle> sorted{handles.begin(), handles.end()};
        std::sort(sorted.begin(), sorted.end());
        if (sorted.size() > UINT32_MAX || std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) {
            return {.status = ObjectVisualRefreshStatus::invalid_input,
                .diagnostic = "Visual replacement contains duplicate or too many objects"};
        }
    }
    if (!valid_scene_model_columns(scene)) {
        return {.status = ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = "Area object model columns are invalid"};
    }
    const auto finite = [](const glm::vec3& value) {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    std::vector<std::unique_ptr<PreviewScene>> replacements;
    PreviewScene geometry;
    for (const auto object : added) {
        const auto* spatial = nw::kernel::objects().components().find_spatial(object);
        if (!nw::kernel::objects().valid(object) || !spatial
            || spatial->area != source_area.id
            || !finite(spatial->position) || !finite(spatial->orientation) || !finite(spatial->scale)) {
            return {.status = ObjectVisualRefreshStatus::invalid_input,
                .diagnostic = "Area visual replacement contains a stale, non-finite or wrong-area object"};
        }
        if (const auto* shape = nw::kernel::objects().components().find_geometry(object)) {
            if (!std::ranges::all_of(shape->points, finite)
                || !std::ranges::all_of(shape->spawn_points, [&](const auto& point) {
                       return finite(point.position) && std::isfinite(point.orientation);
                   })) {
                return {.status = ObjectVisualRefreshStatus::invalid_input,
                    .diagnostic = "Area visual replacement geometry is non-finite"};
            }
        }
        auto replacement = load_area_object_visual(resources, object, "area visual refresh", options);
        if (!replacement || !append_debug_geometry(geometry, *replacement)) {
            return {.status = ObjectVisualRefreshStatus::failed,
                .diagnostic = "Area object visual construction failed"};
        }
        prime_scene_hold_animation(*replacement);
        // Equipment refresh rebuilds creature models. Keep the base animation
        // clock so a hand overlay does not restart the lower body's idle/walk.
        if (object.type == nw::ObjectType::creature) {
            for (size_t model_index = 0; model_index < scene.static_models.size(); ++model_index) {
                if (scene.static_area_model_info[model_index].object != object) { continue; }
                const auto* instance = scene.static_model_instance(model_index);
                const auto& model = scene.static_models[model_index];
                if (!instance || !model || !instance->animation.enabled
                    || instance->animation.clip >= model->animations.size()) { continue; }
                const auto& animation = instance->animation;
                const auto& name = model->animations[animation.clip].name;
                if (!set_render_model_animation_clip_by_name(*replacement, name, animation.time)) { continue; }
                for (size_t target = 0; target < replacement->static_models.size(); ++target) {
                    auto* next = replacement->static_model_instance(target);
                    const auto& asset = replacement->static_models[target];
                    if (next && asset && next->animation.clip < asset->animations.size()
                        && asset->animations[next->animation.clip].name == name) {
                        next->animation.playback_rate = animation.playback_rate;
                        next->animation.looping = animation.looping;
                    }
                }
                break;
            }
        }
        replacements.push_back(std::move(replacement));
    }
    // Overlay compaction validates every range before publishing it.
    auto debug = replace_area_debug_geometry(scene, removed, geometry);
    if (!debug.ok()) { return debug; }
    const auto removal = remove_object_model_rows(scene, removed);
    if (!removal) {
        return {.status = ObjectVisualRefreshStatus::failed,
            .diagnostic = "Area object model rows could not be isolated"};
    }
    size_t added_models = 0;
    for (size_t index = 0; index < added.size(); ++index) {
        const auto object = added[index];
        added_models += append_render_models(scene, *replacements[index],
            {.kind = object.type, .object = object, .static_candidate = !options.area_object_editing && object.type != nw::ObjectType::creature && object.type != nw::ObjectType::item});
        if (object.type == nw::ObjectType::placeable) {
            const auto* placeable = nw::kernel::objects().get<nw::Placeable>(object);
            append_placeable_table_lights(scene, object_spatial_location(*placeable),
                placeable_visual_state(*placeable), object);
        }
    }
    refresh_scene_local_light_render_data(scene);
    sync_model_instance_runtime_state(scene);
    rebuild_scene_model_summaries(scene);
    if (!scene.area_render_scene->rebuild_dynamic_records(scene, true)) {
        scene.area_render_scene->rebuild(scene);
    }
    if (!refresh_scene_light_debug_geometry(scene)) {
        return {.status = ObjectVisualRefreshStatus::failed,
            .diagnostic = "Area light debug geometry refresh failed"};
    }
    return {.status = ObjectVisualRefreshStatus::success,
        .object_count = static_cast<uint32_t>(removed.size()),
        .removed_model_count = removal->removed_count,
        .added_model_count = static_cast<uint32_t>(added_models)};
}

static bool same_area_tile(const nw::AreaTile& lhs, const nw::AreaTile& rhs)
{
    return lhs.id == rhs.id && lhs.height == rhs.height && lhs.orientation == rhs.orientation
        && lhs.animloop1 == rhs.animloop1 && lhs.animloop2 == rhs.animloop2 && lhs.animloop3 == rhs.animloop3
        && lhs.mainlight1 == rhs.mainlight1 && lhs.mainlight2 == rhs.mainlight2
        && lhs.srclight1 == rhs.srclight1 && lhs.srclight2 == rhs.srclight2;
}

ObjectVisualRefreshResult synchronize_area_rows(
    PreviewScene& scene, PreviewRenderResources& resources, PreviewSceneLoadOptions options)
{
    const auto* area = nw::kernel::objects().get<nw::Area>(scene.root_object);
    if (!scene.is_area || !scene.area_render_scene || !area
        || scene.area_width != area->width || scene.area_height != area->height
        || scene.area_tiles.size() != area->tiles.size()) {
        return {.status = ObjectVisualRefreshStatus::invalid_input,
            .diagnostic = "Area synchronization requires unchanged area dimensions"};
    }
    try {
        auto current = area_object_handles(*area);
        if (std::adjacent_find(current.begin(), current.end()) != current.end()) {
            return {.status = ObjectVisualRefreshStatus::invalid_input,
                .diagnostic = "Area membership contains duplicate objects"};
        }
        std::vector<nw::ObjectHandle> added;
        std::set_difference(current.begin(), current.end(), scene.area_objects.begin(), scene.area_objects.end(),
            std::back_inserter(added));
        std::vector<nw::ObjectHandle> removed;
        std::set_difference(scene.area_objects.begin(), scene.area_objects.end(), current.begin(), current.end(),
            std::back_inserter(removed));
        // Detached placement previews are represented but not authored. A
        // cancelled preview may already have been destroyed in the kernel.
        const auto collect_detached = [&](nw::ObjectHandle object) {
            if (object.type != nw::ObjectType::invalid
                && !std::binary_search(current.begin(), current.end(), object)) {
                removed.push_back(object);
            }
        };
        for (const auto& row : scene.static_area_model_info) {
            collect_detached(row.object);
        }
        for (const auto& row : scene.debug_shape_object_ranges) {
            collect_detached(row.object);
        }
        removed.insert(removed.end(), added.begin(), added.end());
        std::sort(removed.begin(), removed.end());
        removed.erase(std::unique(removed.begin(), removed.end()), removed.end());
        std::vector<uint32_t> tiles;
        for (size_t index = 0; index < area->tiles.size(); ++index) {
            if (!same_area_tile(area->tiles[index], scene.area_tiles[index])) {
                tiles.push_back(static_cast<uint32_t>(index));
            }
        }
        if (!tiles.empty()) {
            auto refreshed = refresh_live_area_tiles(scene, resources, tiles);
            if (!refreshed.ok()) {
                return {.status = ObjectVisualRefreshStatus::failed, .diagnostic = std::move(refreshed.diagnostic)};
            }
        }
        ObjectVisualRefreshResult result{.status = ObjectVisualRefreshStatus::success};
        if (!removed.empty()) {
            result = replace_area_object_visuals(scene, resources, removed, added, options);
            if (!result.ok()) { return result; }
        }
        scene.area_objects = std::move(current);
        return result;
    } catch (const std::exception& ex) {
        return {.status = ObjectVisualRefreshStatus::failed, .diagnostic = ex.what()};
    }
}

ObjectVisualRefreshResult refresh_object_visuals(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    std::span<const nw::ObjectHandle> objects,
    PreviewSceneLoadOptions options)
{
    ObjectVisualRefreshResult result;
    if (objects.empty()) {
        result.diagnostic = "Object visual refresh batch is empty";
        return result;
    }
    if (objects.size() > std::numeric_limits<uint32_t>::max()
        || (!scene.is_area && (objects.size() != 1 || objects.front() != scene.root_object))
        || (scene.is_area && (!scene.area_render_scene || scene.root_object.type != nw::ObjectType::area))) {
        result.status = ObjectVisualRefreshStatus::invalid_input;
        result.diagnostic = "Object visual refresh scene input is invalid";
        return result;
    }

    std::optional<glm::mat4> object_file_placement;
    if (!scene.is_area) {
        // Area replacements read authored spatial state. Object-file previews
        // instead own a preview-local placement that a visual-only refresh
        // must retain.
        for (const auto handle : scene.static_model_instance_handles) {
            const bool attachment_child = std::ranges::any_of(
                scene.model_attachments,
                [handle](const auto& binding) {
                    return binding.child_instance_handle == handle;
                });
            const auto* instance = scene.model_instances.get(handle);
            if (!attachment_child && instance) {
                object_file_placement = instance->root_transform;
                break;
            }
        }
        if (!object_file_placement) { object_file_placement = glm::mat4{1.0f}; }
    }

    std::vector<nw::ObjectHandle> ordered{objects.begin(), objects.end()};
    std::sort(ordered.begin(), ordered.end());
    if (std::adjacent_find(ordered.begin(), ordered.end()) != ordered.end()) {
        result.status = ObjectVisualRefreshStatus::invalid_input;
        result.diagnostic = "Object visual refresh batch contains duplicate handles";
        return result;
    }

    if (scene.is_area) {
        return replace_area_object_visuals(scene, resources, objects, objects, options);
    }

    std::vector<std::unique_ptr<PreviewScene>> replacements;
    replacements.reserve(objects.size());
    std::vector<nw::ObjectType> replacement_kinds;
    replacement_kinds.reserve(objects.size());
    for (size_t i = 0; i < objects.size(); ++i) {
        const auto object = objects[i];
        std::unique_ptr<PreviewScene> replacement;
        nw::ObjectType kind = nw::ObjectType::invalid;
        switch (object.type) {
        case nw::ObjectType::creature: {
            auto* creature
                = nw::kernel::objects().get<nw::Creature>(object);
            if (creature) {
                replacement = load_area_creature_scene(resources, *creature,
                    fmt::format("visual refresh {}", i), options);
            }
            kind = nw::ObjectType::creature;
        } break;
        case nw::ObjectType::item: {
            auto* item = nw::kernel::objects().get<nw::Item>(object);
            if (item) {
                replacement = load_live_item_models(resources, *item, fmt::format("visual refresh {}", i));
            }
            kind = nw::ObjectType::item;
        } break;
        case nw::ObjectType::door:
        case nw::ObjectType::placeable:
        case nw::ObjectType::sound:
            replacement = build_live_object_scene(resources, object, "visual refresh", options);
            kind = object.type;
            break;
        default:
            result.status = ObjectVisualRefreshStatus::invalid_input;
            result.diagnostic
                = "Object visual refresh type is not supported";
            return result;
        }
        if (!replacement) {
            result.status = ObjectVisualRefreshStatus::failed;
            result.diagnostic = "Object visual refresh model construction failed";
            return result;
        }
        if (object_file_placement) {
            set_render_scene_root_placement(*replacement, *object_file_placement);
        }
        prime_scene_hold_animation(*replacement);
        replacements.push_back(std::move(replacement));
        replacement_kinds.push_back(kind);
    }

    auto debug = replace_area_debug_geometry(scene, objects, *replacements.front());
    if (!debug.ok()) { return debug; }

    auto removal = remove_object_model_rows(scene, objects);
    if (!removal) {
        result.status = ObjectVisualRefreshStatus::failed;
        result.diagnostic = "Object visual refresh could not isolate existing scene rows";
        return result;
    }

    const size_t replacement_model_count = replacements.front()->static_models.size();
    size_t added_models = 0;
    for (size_t i = 0; i < replacements.size(); ++i) {
        added_models += append_render_models(scene,
            *replacements[i],
            AreaRenderSourceInfo{
                .kind = replacement_kinds[i],
                .object = objects[i],
            });
    }

    if (objects.front().type == nw::ObjectType::placeable) {
        const auto* placeable = nw::kernel::objects().get<nw::Placeable>(objects.front());
        append_placeable_table_lights(scene, nw::Location{}, placeable_visual_state(*placeable), objects.front());
    }
    scene.active_object = objects.front();
    sync_model_instance_runtime_state(scene);
    refresh_scene_local_light_render_data(scene);
    if (!refresh_scene_light_debug_geometry(scene)) {
        return {.status = ObjectVisualRefreshStatus::failed,
            .diagnostic = "Object light debug geometry refresh failed"};
    }
    if (!scene.load_report.source.empty() || !scene.load_report.kind.empty()) {
        const std::string report_source = scene.load_report.source;
        const std::string report_kind = scene.load_report.kind;
        scene.rebuild_load_report(report_source, report_kind);
    }

    // This standalone batch replaces one root's entire model array. Transfer
    // source indices only when every model kept its position during append.
    if (added_models == replacement_model_count && scene.static_models.size() == replacement_model_count) {
        scene.model_palette_rows = std::move(replacements.front()->model_palette_rows);
        capture_object_palettes(scene);
    }

    result.status = ObjectVisualRefreshStatus::success;
    result.object_count = static_cast<uint32_t>(objects.size());
    result.removed_model_count = removal->removed_count;
    result.added_model_count = static_cast<uint32_t>(
        std::min<size_t>(added_models, std::numeric_limits<uint32_t>::max()));
    return result;
}

} // namespace nw::render::viewer
