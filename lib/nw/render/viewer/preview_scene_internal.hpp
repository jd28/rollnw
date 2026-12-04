#pragma once

#include "preview_scene.hpp"

#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Waypoint.hpp>

#include <absl/container/flat_hash_map.h>
#include <glm/glm.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::render::viewer {

inline constexpr float k_sound_toolset_marker_scale = 0.25f;

struct AreaStaticModelCache {
    absl::flat_hash_map<nw::Resref, std::shared_ptr<nw::render::RenderModel>> models;
    size_t request_count = 0;
    size_t local_hit_count = 0;
    size_t retained_hit_count = 0;
    size_t import_count = 0;
    size_t failure_count = 0;
};

void add_preview_load_event(std::vector<PreviewLoadEvent>& events,
    PreviewLoadEventSeverity severity,
    std::string category,
    std::string message);
void append_preview_load_events(std::vector<PreviewLoadEvent>& target, std::vector<PreviewLoadEvent>& events);
nw::Location object_spatial_location(const nw::ObjectBase& object);
glm::mat4 area_object_render_placement_transform(
    nw::ObjectType type, nw::Location location, glm::vec3 scale);
glm::mat4 object_spatial_placement(const nw::ObjectBase& object);
glm::mat4 item_ground_transform(const AreaRenderSourceInfo& info);
void append_scene_load_events(PreviewScene& scene, std::vector<PreviewLoadEvent>& events);
void log_preview_warning_context();
void log_preview_error_context();

Bounds transform_bounds(const Bounds& bounds, const glm::mat4& transform);
void append_render_model_particle_systems(
    PreviewScene& scene,
    const std::shared_ptr<nw::render::RenderModel>& model,
    nw::render::ModelInstanceHandle owner_handle,
    uint32_t owner_model_index,
    std::string_view selected_animation_name);
bool render_model_contains_water(const nw::render::RenderModel& model) noexcept;
nw::render::ModelInstanceShadowSummary render_model_shadow_summary(const nw::render::RenderModel& model) noexcept;
nw::render::ModelInstanceShadowSummary render_model_shadow_summary(
    const nw::render::RenderModel& model,
    const Bounds& world_bounds) noexcept;
nw::render::ModelInstance make_common_render_model_instance(
    const nw::render::RenderModel& model, size_t model_index);

void capture_object_palettes(PreviewScene& scene);
bool add_dynamic_creature_scene_models(
    PreviewScene& scene,
    PreviewRenderResources& resources,
    const nw::ObjectVisualState* visual,
    std::string_view origin,
    PreviewSceneLoadOptions options,
    std::vector<PreviewLoadEvent>* load_events,
    const nw::CreatureModelBinding* prepared = nullptr);
bool add_item_visual_models(
    PreviewScene& scene, PreviewRenderResources& resources,
    const nw::ObjectVisualState* visual, std::string_view origin,
    ObjectVisualRenderMode render_mode = ObjectVisualRenderMode::game);
std::unique_ptr<PreviewScene> load_blueprint_model_scene(PreviewRenderResources& resources,
    std::string_view origin,
    std::string_view preview_type,
    std::string_view lookup_context,
    std::string_view model_resref,
    bool include_authored_lights);
std::shared_ptr<nw::render::RenderModel> load_area_static_model(
    AreaStaticModelCache& cache,
    PreviewRenderResources& resources,
    std::string_view model_resref,
    std::string_view origin);
uint32_t add_placed_render_model(
    PreviewScene& scene,
    std::shared_ptr<nw::render::RenderModel> model,
    const glm::mat4& placement);
uint32_t add_placed_render_model(
    PreviewScene& scene,
    std::unique_ptr<nw::render::RenderModel> model,
    const glm::mat4& placement);
void set_render_scene_root_placement(PreviewScene& scene, const glm::mat4& placement);
void move_render_model_runtime_state(
    PreviewScene& target,
    PreviewScene& source,
    uint32_t source_model_index,
    uint32_t target_model_index);
void append_render_model_attachment_bindings(
    PreviewScene& target,
    const PreviewScene& source,
    std::span<const uint32_t> model_index_map);
size_t append_render_models(
    PreviewScene& target,
    PreviewScene& source,
    AreaRenderSourceInfo area_info = {},
    bool include_authored_lights = true);
std::unique_ptr<PreviewScene> load_area_creature_scene(
    PreviewRenderResources& resources,
    nw::Creature& creature,
    std::string_view origin,
    PreviewSceneLoadOptions options);
std::vector<glm::mat4> gallery_placements(std::span<const Bounds> bounds);
std::unique_ptr<PreviewScene> load_area_placeable_scene(
    PreviewRenderResources& resources,
    nw::Placeable& placeable,
    std::string_view origin,
    PreviewSceneLoadOptions options);
void make_area_object_preview_translucent(PreviewScene& scene, float opacity);
std::unique_ptr<PreviewScene> load_live_item_models(
    PreviewRenderResources& resources,
    nw::Item& item,
    std::string_view origin);
bool place_item_visual_models(PreviewScene& scene, int32_t rotation,
    const glm::mat4& placement, std::string_view origin);
std::unique_ptr<PreviewScene> load_area_item_scene(
    PreviewRenderResources& resources,
    nw::Item& item,
    std::string_view origin);
std::unique_ptr<PreviewScene> load_live_door_scene(
    PreviewRenderResources& resources,
    nw::Door& door,
    const std::filesystem::path& source,
    bool include_authored_lights);
std::unique_ptr<PreviewScene> load_waypoint_visual_scene(
    PreviewRenderResources& resources, const PreparedHelperVisual& input, std::string_view origin,
    bool include_authored_lights);
std::unique_ptr<PreviewScene> load_live_waypoint_scene(
    PreviewRenderResources& resources, const nw::Waypoint& waypoint, const std::filesystem::path& path,
    bool include_authored_lights = true);
std::unique_ptr<PreviewScene> load_marker_visual_scene(
    PreviewRenderResources& resources, const PreparedHelperVisual& input,
    const glm::mat4& placement, bool external, std::string_view origin);
std::unique_ptr<PreviewScene> load_live_sound_scene(
    PreviewRenderResources& resources, const nw::Sound& sound, std::string_view origin);
std::unique_ptr<PreviewScene> load_live_store_scene(
    PreviewRenderResources& resources,
    const nw::Store& store,
    std::string_view origin);
bool scene_has_preview_model(const PreviewScene& scene) noexcept;
std::vector<nw::ObjectHandle> area_object_handles(const nw::Area& area);
void finish_standalone_model_scene(PreviewScene& scene, ObjectType type, std::string_view source);

} // namespace nw::render::viewer
