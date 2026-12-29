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
#include <nw/objects/AreaTileValidation.hpp>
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

using namespace std::string_view_literals;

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
                    && std::isfinite(area.weather.fog_clip_distance) && valid_weather_keys(area.weather_track),
                "Invalid prepared area dimensions or columns");
            for (size_t i = 0; i < area.tiles.size(); ++i) {
                const auto& tile = area.tiles[i];
                require(valid_area_tile_view(tile), "Invalid prepared tile");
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
            scene->weather_track.assign(area.weather_track.begin(), area.weather_track.end());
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
                if (tile.liquid) { apply_tile_liquid(*scene, index, tile.liquid); }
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
            refresh_water_shore(*scene, resources.gfx_context());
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
        const bool valid_owner = row.owner_model_index == kInvalidModelInstanceIndex
            ? scene.is_area && row.owner_instance_handle == ModelInstanceHandle{}
            : row.owner_model_index < scene.static_models.size()
                && scene.static_model_instance_handles[row.owner_model_index] == row.owner_instance_handle;
        require_with_context(valid_owner && row.definition && row.system.effect == &row.definition->compiled.effect,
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
        // World-space effects have no model index to remap. Keep them with
        // the other particle systems that stay in the source scene.
        const auto index = source.particles[read].owner_model_index;
        const auto next = index == kInvalidModelInstanceIndex ? kInvalidModelInstanceIndex : indices[index];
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
        if (!valid_area_tile_view(tile)
            || (!nw::area_tile_is_void(tile) && static_cast<size_t>(tile.id) >= source.tileset->tiles.size())) {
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
    bool shore_geometry_changed = topology_changed;
    bool liquids_changed = false;
    for (const auto& row : pending) {
        if (!row.model) { continue; }
        auto* instance = scene.static_model_instance(row.model_index);
        shore_geometry_changed |= instance->root_transform != row.placement;
        const bool replaced = scene.static_models[row.model_index] != row.model;
        if (replaced) {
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
        const auto previous = scene.area_tiles[row.tile_index].liquid;
        if (previous != row.tile.liquid || (replaced && row.tile.liquid)) {
            apply_tile_liquid(scene, row.model_index, row.tile.liquid);
            liquids_changed = true;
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
        records_rebuilt = !liquids_changed && light_refresh == SceneTileLightRefreshStatus::stable_rows
            ? scene.area_render_scene->rebuild_tile_records_with_stable_light_rows(
                  scene, model_indices, replaced_model_indices, changed_light_indices)
            : scene.area_render_scene->rebuild_tile_records(scene, model_indices);
    }
    if (!records_rebuilt) { scene.area_render_scene->rebuild(scene); }
    if (shore_geometry_changed || !replaced_model_indices.empty()) {
        refresh_water_shore(scene, resources.gfx_context());
    }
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
    return lhs == rhs;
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
