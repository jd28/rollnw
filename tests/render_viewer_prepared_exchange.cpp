#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/model_asset.hpp>
#include <nw/render/viewer/preview_scene.hpp>
#include <nw/render/viewer/scene_debug.hpp>
#include <nw/render/viewer/session.hpp>

#include <gtest/gtest.h>

#include <glm/gtc/matrix_transform.hpp>

#include <limits>

namespace {
using namespace nw;
using namespace nw::render;
using namespace nw::render::viewer;

ObjectHandle owner(uint32_t id) { return ObjectHandle{ObjectID{id}, ObjectType::creature, 7}; }

std::shared_ptr<RenderModel> model()
{
    auto result = std::make_shared<RenderModel>();
    result->bounds = {{0, 0, 0}, {1, 1, 1}};
    result->materials.emplace_back();
    return result;
}
void append(PreviewScene& scene, ObjectHandle object, float x)
{
    scene.add(model());
    const auto index = uint32_t(scene.static_models.size() - 1);
    scene.static_area_model_info[index] = {.kind = object.type, .object = object};
    auto* instance = scene.static_model_instance(index);
    instance->root_transform = glm::translate(glm::mat4{1}, glm::vec3{x, 2, 3});
    instance->animation.time = x;
    instance->animation.playback_rate = 1.5f;
    ModelMaterialOverride color;
    color.material.plt_enabled = true;
    color.material.plt_colors0 = glm::uvec4{uint32_t(x)};
    instance->material_override_handles = {scene.material_overrides.create(color)};
}
std::unique_ptr<PreviewScene> detached(ObjectHandle object, int count, float x)
{
    auto result = std::make_unique<PreviewScene>();
    result->owns_root_object = false;
    result->external_object_identities = true;
    result->active_object = object;
    for (int i = 0; i < count; ++i) {
        append(*result, object, x + float(i));
    }
    sync_model_instance_runtime_state(*result);
    return result;
}
void attach(PreviewScene& scene, uint32_t child, uint32_t parent)
{
    scene.static_model_attachment_binding_indices[child] = uint32_t(scene.model_attachments.size());
    scene.model_attachments.push_back({.child_instance_handle = scene.static_model_instance_handles[child],
        .owner_instance_handle = scene.static_model_instance_handles[parent]});
}
std::unique_ptr<PreviewScene> area()
{
    auto result = detached(owner(40001), 0, 0);
    result->is_area = true;
    result->area_width = result->area_height = 1;
    result->area_objects = {owner(40001), owner(40002), owner(40003)};
    append(*result, ObjectHandle{}, 1);
    result->static_area_model_info[0] = {.kind = ObjectType::tile, .static_candidate = true};
    result->area_tile_model_indices = {0};
    append(*result, owner(40001), 10);
    append(*result, owner(40001), 11);
    attach(*result, 2, 1);
    append(*result, owner(40002), 20);
    result->area_render_scene = std::make_unique<AreaRenderScene>();
    sync_model_instance_runtime_state(*result);
    result->area_render_scene->rebuild(*result);
    return result;
}

TEST(PreparedVisualExchange, MembershipChangesRetainTilesSurvivorsAndSelection)
{
    auto original = area();
    original->active_object = owner(40002);
    const auto assets = original->static_models;
    const auto handles = original->static_model_instance_handles;
    const auto native_count = kernel::objects().object_count();
    std::array removed{owner(40001), owner(40003)};
    std::array inserted{detached(owner(40004), 2, 40), detached(owner(40005), 0, 0)};
    attach(*inserted[0], 1, 0);
    auto result = update_prepared_area_memberships(*original, removed, inserted);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(result.removed_model_count, 2);
    EXPECT_EQ(result.added_model_count, 2);
    EXPECT_EQ(original->area_objects, (std::vector{owner(40002), owner(40004), owner(40005)}));
    EXPECT_EQ(original->active_object, owner(40002));
    EXPECT_EQ(original->static_models[0], assets[0]);
    EXPECT_EQ(original->static_models[1], assets[3]);
    EXPECT_EQ(original->static_model_instance_handles[0], handles[0]);
    EXPECT_EQ(original->static_model_instance_handles[1], handles[3]);
    EXPECT_EQ(original->area_tile_model_indices, (std::vector<uint32_t>{0}));
    ASSERT_EQ(original->model_attachments.size(), 1);
    EXPECT_FALSE(inserted[0]);
    EXPECT_FALSE(inserted[1]);
    std::array selected{owner(40002)};
    result = update_prepared_area_memberships(*original, selected, {});
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(original->active_object, ObjectHandle{});
    EXPECT_EQ(kernel::objects().object_count(), native_count);
}

TEST(PreparedVisualExchange, AreaParticlesSurviveVisualAndMembershipChanges)
{
    auto original = area();
    const auto recipe = std::make_shared<SceneParticleDefinition>();
    auto& attached = original->particles.emplace_back(recipe);
    attached.owner_model_index = 1;
    attached.owner_instance_handle = original->static_model_instance_handles[1];
    original->particles.emplace_back(recipe).animation_time = 0.25f;

    // Replacing the actor transfers its emitter, leaving the world burst
    // in the area even when particle rows compact around it.
    std::array visuals{detached(owner(40001), 1, 30)};
    auto result = exchange_prepared_area_visuals(*original, visuals);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    ASSERT_EQ(visuals.front()->particles.size(), 1u);
    EXPECT_TRUE(visuals.front()->particles.front().owner_instance_handle.valid());
    ASSERT_EQ(original->particles.size(), 1u);
    const std::array removed{owner(40002)};
    std::array inserted{detached(owner(40004), 2, 40)};
    result = update_prepared_area_memberships(*original, removed, inserted);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    ASSERT_EQ(original->particles.size(), 1u);
    const auto& burst = original->particles.front();
    EXPECT_EQ(burst.owner_model_index, kInvalidModelInstanceIndex);
    EXPECT_EQ(burst.owner_instance_handle, ModelInstanceHandle{});
    EXPECT_EQ(burst.definition, recipe);
    EXPECT_EQ(burst.system.effect, &recipe->compiled.effect);
    EXPECT_EQ(burst.animation_time, 0.25f);
}

TEST(PreparedVisualExchange, InvalidMembershipBatchesPreserveBothSides)
{
    auto original = area();
    const auto assets = original->static_models;
    const auto members = original->area_objects;
    std::array inserted{detached(owner(40004), 1, 40)};
    std::array absent{owner(99999)};
    EXPECT_EQ(update_prepared_area_memberships(*original, absent, inserted).status, ObjectVisualRefreshStatus::invalid_input);
    std::array duplicates{owner(40001), owner(40001)};
    EXPECT_EQ(update_prepared_area_memberships(*original, duplicates, inserted).status, ObjectVisualRefreshStatus::invalid_input);
    std::array existing{detached(owner(40001), 1, 40)};
    std::array overlap{owner(40001)};
    EXPECT_EQ(update_prepared_area_memberships(*original, overlap, existing).status, ObjectVisualRefreshStatus::invalid_input);
    EXPECT_EQ(update_prepared_area_memberships(*original, {}, {}).status, ObjectVisualRefreshStatus::invalid_input);
    EXPECT_EQ(original->static_models, assets);
    EXPECT_EQ(original->area_objects, members);
    EXPECT_TRUE(inserted[0]);
    EXPECT_TRUE(existing[0]);
}

TEST(PreparedVisualExchange, BatchesRestoreAssetsInstancesMaterialsAttachmentsParticlesAndLights)
{
    auto original = area();
    const auto object_count = kernel::objects().object_count();
    const auto retained_assets = original->static_models;
    const auto tile_handle = original->static_model_instance_handles[0];
    auto definition = std::make_shared<SceneParticleDefinition>();
    auto& particle = original->particles.emplace_back(definition);
    particle.owner_model_index = 2;
    particle.owner_instance_handle = original->static_model_instance_handles[2];
    particle.animation_time = 12.5f;
    original->local_lights.push_back({.position = {10, 2, 3}, .radius = 4, .color = {1, 0, 0}, .base_radius = 4, .source = SceneLocalLightSource::authored_model, .model_index = 1});
    std::array visuals{detached(owner(40001), 1, 30), detached(owner(40002), 2, 40)};
    const auto incoming = visuals[0]->static_models[0];
    auto result = exchange_prepared_area_visuals(*original, visuals);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(result.object_count, 2);
    EXPECT_EQ(result.removed_model_count, 3);
    EXPECT_EQ(result.added_model_count, 3);
    EXPECT_EQ(original->static_model_instance_handles[0], tile_handle);
    EXPECT_EQ(original->static_models[0], retained_assets[0]);
    EXPECT_EQ(original->static_models[1], incoming);
    EXPECT_EQ(original->area_tile_model_indices, (std::vector<uint32_t>{0}));
    EXPECT_EQ(original->active_object, owner(40001));
    ASSERT_EQ(visuals[0]->static_models.size(), 2);
    EXPECT_EQ(visuals[0]->static_models[0], retained_assets[1]);
    ASSERT_EQ(visuals[0]->model_attachments.size(), 1);
    EXPECT_EQ(visuals[0]->model_attachments[0].owner_instance_handle, visuals[0]->static_model_instance_handles[0]);
    EXPECT_EQ(visuals[0]->model_attachments[0].child_instance_handle, visuals[0]->static_model_instance_handles[1]);
    EXPECT_EQ(visuals[0]->static_model_instance(0)->animation.time, 10);
    EXPECT_EQ(visuals[0]->static_model_instance(0)->animation.playback_rate, 1.5f);
    const auto* material = visuals[0]->material_overrides.get(visuals[0]->static_model_instance(0)->material_override_handles[0]);
    ASSERT_NE(material, nullptr);
    EXPECT_EQ(material->material.plt_colors0, glm::uvec4{10});
    ASSERT_EQ(visuals[0]->particles.size(), 1);
    EXPECT_EQ(visuals[0]->particles[0].definition, definition);
    EXPECT_EQ(visuals[0]->particles[0].animation_time, 12.5f);
    EXPECT_EQ(visuals[0]->particles[0].owner_model_index, 1);
    EXPECT_EQ(visuals[0]->particles[0].owner_instance_handle, visuals[0]->static_model_instance_handles[1]);
    ASSERT_EQ(visuals[0]->local_lights.size(), 1);
    EXPECT_EQ(visuals[0]->local_lights[0].model_index, 0);
    EXPECT_TRUE(original->particles.empty());
    EXPECT_TRUE(original->local_lights.empty());
    result = exchange_prepared_area_visuals(*original, visuals);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(original->static_models, retained_assets);
    EXPECT_EQ(original->static_model_instance_handles[0], tile_handle);
    ASSERT_EQ(original->particles.size(), 1);
    EXPECT_EQ(original->particles[0].definition, definition);
    EXPECT_EQ(original->particles[0].animation_time, 12.5f);
    EXPECT_EQ(original->particles[0].owner_model_index, 2);
    EXPECT_EQ(original->particles[0].owner_instance_handle, original->static_model_instance_handles[2]);
    ASSERT_EQ(original->local_lights.size(), 1);
    EXPECT_EQ(original->local_lights[0].model_index, 1);
    EXPECT_EQ(original->static_model_instance(1)->root_transform[3], glm::vec4(10, 2, 3, 1));
    EXPECT_EQ(kernel::objects().object_count(), object_count);
}

TEST(PreparedVisualExchange, SubsetAndGeometrylessMembersPreserveUnselectedRows)
{
    auto original = area();
    const auto untouched = original->static_models;
    const auto handles = original->static_model_instance_handles;
    std::array visuals{detached(owner(40003), 1, 50)};
    auto result = exchange_prepared_area_visuals(*original, visuals);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(result.removed_model_count, 0);
    EXPECT_EQ(result.added_model_count, 1);
    EXPECT_TRUE(visuals[0]->static_models.empty());
    result = exchange_prepared_area_visuals(*original, visuals);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(original->static_models, untouched);
    EXPECT_EQ(original->static_model_instance_handles, handles);
    EXPECT_EQ(visuals[0]->static_models.size(), 1);
}

TEST(PreparedVisualExchange, InvalidOwnershipColumnsAndClosuresPreserveBothSides)
{
    for (int invalid = 0; invalid < 18; ++invalid) {
        SCOPED_TRACE(invalid);
        auto original = area();
        std::array visuals{detached(owner(40001), 1, 30)};
        switch (invalid) {
        case 0:
            original->external_object_identities = false;
            break;
        case 1:
            visuals[0]->owns_root_object = true;
            break;
        case 2:
            visuals[0]->external_object_identities = false;
            break;
        case 3:
            visuals[0]->active_object = owner(40004);
            break;
        case 4:
            visuals[0]->static_model_instance_handles.clear();
            break;
        case 5:
            original->static_area_model_info[2].object = owner(40002);
            break;
        case 6:
            original->model_attachments[0].owner_instance_handle = {};
            break;
        case 7:
            visuals[0]->debug_shape_indices = {0};
            break;
        case 8:
            visuals[0]->local_lights.push_back({.model_index = 99});
            break;
        case 9:
            original->static_model_attachment_binding_indices[2] = 99;
            break;
        case 10:
            original->area_objects.push_back(owner(40001));
            break;
        case 11:
            visuals[0]->static_model_instance(0)->render_model_index = 99;
            break;
        case 12:
            visuals[0]->static_area_model_info[0].object = owner(40002);
            break;
        case 13:
            visuals[0]->debug_shape_selection_points.push_back({0, 0, 0});
            break;
        case 14:
            original->particles.emplace_back(std::make_shared<SceneParticleDefinition>()).owner_instance_handle = original->static_model_instance_handles[0];
            break;
        case 15:
            original->particles.emplace_back(std::make_shared<SceneParticleDefinition>()).owner_model_index = 0;
            break;
        case 16:
            original->particles.emplace_back(std::make_shared<SceneParticleDefinition>()).system.effect = nullptr;
            break;
        case 17:
            visuals[0]->particles.emplace_back(std::make_shared<SceneParticleDefinition>());
            break;
        }
        const auto before = original->static_models;
        const auto incoming = visuals[0]->static_models;
        const auto result = exchange_prepared_area_visuals(*original, visuals);
        EXPECT_EQ(result.status, ObjectVisualRefreshStatus::invalid_input) << result.diagnostic;
        EXPECT_FALSE(result.diagnostic.empty());
        EXPECT_EQ(original->static_models, before);
        EXPECT_EQ(visuals[0]->static_models, incoming);
    }
}

TEST(PreparedVisualExchange, MixedObjectModelsPreservePlacementMetadataAndRestore)
{
    auto original = area();
    const auto retained_handles = original->static_model_instance_handles;
    const std::array kinds{ObjectType::item, ObjectType::door, ObjectType::placeable, ObjectType::waypoint, ObjectType::sound};
    std::vector<std::unique_ptr<PreviewScene>> visuals;
    for (size_t i = 0; i < kinds.size(); ++i) {
        const ObjectHandle object{ObjectID{static_cast<uint32_t>(41000 + i)}, kinds[i], 7};
        original->area_objects.push_back(object);
        auto scene = detached(object, 1, 30 + static_cast<float>(i));
        if (kinds[i] == ObjectType::item) {
            scene->static_area_model_info[0].item_ground_rotation = 2;
            scene->static_area_model_info[0].item_ground_offset = 0.75f;
        }
        if (kinds[i] == ObjectType::placeable) {
            scene->local_lights.push_back({.position = {3, 4, 5}, .radius = 4, .color = {1, 0, 0}, .base_radius = 4, .source = SceneLocalLightSource::placeable_table, .object = object});
        }
        visuals.push_back(std::move(scene));
    }
    auto result = exchange_prepared_area_visuals(*original, visuals);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(result.added_model_count, kinds.size());
    for (size_t i = 0; i < kinds.size(); ++i) {
        const auto& row = original->static_area_model_info[retained_handles.size() + i];
        EXPECT_EQ(row.kind, kinds[i]);
        EXPECT_EQ(row.object, original->area_objects[3 + i]);
    }
    EXPECT_EQ(original->static_area_model_info[retained_handles.size()].item_ground_rotation, 2);
    EXPECT_FLOAT_EQ(original->static_area_model_info[retained_handles.size()].item_ground_offset, 0.75f);
    ASSERT_EQ(original->local_lights.size(), 1);
    EXPECT_EQ(original->local_lights[0].object, original->area_objects[5]);
    result = exchange_prepared_area_visuals(*original, visuals);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(original->static_model_instance_handles, retained_handles);
    EXPECT_EQ(visuals[0]->static_area_model_info[0].item_ground_rotation, 2);
    EXPECT_FLOAT_EQ(visuals[0]->static_area_model_info[0].item_ground_offset, 0.75f);
    EXPECT_TRUE(original->local_lights.empty());
    ASSERT_EQ(visuals[2]->local_lights.size(), 1);
    EXPECT_EQ(visuals[2]->local_lights[0].object, visuals[2]->active_object);
}

void overlay(PreviewScene& scene, ObjectHandle object, float x)
{
    const auto vertex = static_cast<uint32_t>(scene.debug_shape_vertices.size());
    const auto index = scene.debug_shape_indices.size();
    const auto point = static_cast<uint32_t>(scene.debug_shape_selection_points.size());
    const auto dot = static_cast<uint32_t>(scene.sound_debug_dot_instances.size());
    append_debug_triangle(scene, {x, 0, 0}, {x + 1, 0, 0}, {x, 1, 0}, {1, 0, 0, 1});
    const auto range = append_debug_shape_range(scene, DebugShapeCategory::trigger, index);
    scene.debug_shape_selection_points.insert(scene.debug_shape_selection_points.end(), {{x, 0, 0}, {x + 1, 0, 0}, {x, 1, 0}});
    scene.debug_shape_selection_ranges.push_back({.bounds = {{x, 0, 0}, {x + 1, 1, 0}}, .object = object, .debug_shape_range_index = range, .first_point = point, .point_count = 3, .category = DebugShapeCategory::trigger});
    scene.sound_debug_dot_instances.push_back({.center_radius = {x, 0, 0, 2}});
    scene.debug_shape_object_ranges.push_back({.object = object, .root_position = {x, 0, 0}, .first_vertex = vertex, .vertex_count = static_cast<uint32_t>(scene.debug_shape_vertices.size()) - vertex, .first_sound_dot = dot, .sound_dot_count = 1});
}

TEST(PreparedVisualExchange, OverlayBatchesRestorePickingAndDotsWithoutReplacingUnselectedModels)
{
    auto original = area();
    for (uint32_t i = 0; i < 3; ++i) {
        overlay(*original, owner(40001 + i), float(i));
    }
    const auto retained_model = original->static_model_instance_handles[3];
    std::array visuals{detached(owner(40001), 1, 30), detached(owner(40003), 0, 0)};
    overlay(*visuals[0], owner(40001), 10);
    overlay(*visuals[1], owner(40003), 20);
    const auto check = [](const PreviewScene& scene, ObjectHandle object, float x) {
        const auto range = std::ranges::find(scene.debug_shape_object_ranges, object, &DebugShapeObjectRange::object);
        ASSERT_NE(range, scene.debug_shape_object_ranges.end());
        EXPECT_EQ(scene.debug_shape_vertices[range->first_vertex].position.x, x);
        EXPECT_EQ(scene.sound_debug_dot_instances[range->first_sound_dot].center_radius.x, x);
        const auto pick = std::ranges::find(scene.debug_shape_selection_ranges, object, &DebugShapeSelectionRange::object);
        ASSERT_NE(pick, scene.debug_shape_selection_ranges.end());
        EXPECT_EQ(scene.debug_shape_selection_points[pick->first_point].x, x);
        EXPECT_EQ(pick->bounds.min.x, x);
        ASSERT_LT(pick->debug_shape_range_index, scene.debug_shape_ranges.size());
        const auto& draw = scene.debug_shape_ranges[pick->debug_shape_range_index];
        ASSERT_LE(draw.first_index + draw.index_count, scene.debug_shape_indices.size());
        for (size_t i = draw.first_index; i < draw.first_index + draw.index_count; ++i) {
            EXPECT_GE(scene.debug_shape_indices[i], range->first_vertex);
            EXPECT_LT(scene.debug_shape_indices[i], range->first_vertex + range->vertex_count);
        }
    };
    auto result = exchange_prepared_area_visuals(*original, visuals);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    check(*original, owner(40001), 10);
    check(*original, owner(40002), 1);
    check(*original, owner(40003), 20);
    check(*visuals[0], owner(40001), 0);
    check(*visuals[1], owner(40003), 2);
    EXPECT_NE(original->model_instances.get(retained_model), nullptr);
    result = exchange_prepared_area_visuals(*original, visuals);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    for (uint32_t i = 0; i < 3; ++i) {
        check(*original, owner(40001 + i), float(i));
    }
    EXPECT_NE(original->model_instances.get(retained_model), nullptr);
}

TEST(PreparedVisualExchange, InvalidLaterOverlayPreservesEntireBatch)
{
    for (int invalid = 0; invalid < 5; ++invalid) {
        SCOPED_TRACE(invalid);
        auto original = area();
        overlay(*original, owner(40001), 1);
        std::array visuals{detached(owner(40001), 1, 30), detached(owner(40002), 1, 40)};
        overlay(*visuals[0], owner(40001), 10);
        overlay(*visuals[1], owner(40002), 20);
        switch (invalid) {
        case 0:
            visuals[1]->debug_shape_indices[0] = UINT32_MAX;
            break;
        case 1:
            visuals[1]->debug_shape_selection_ranges[0].debug_shape_range_index = 500;
            break;
        case 2:
            visuals[1]->debug_shape_object_ranges[0].object = owner(40003);
            break;
        case 3:
            visuals[1]->debug_shape_ranges[0].selected_object = owner(40003);
            break;
        case 4:
            visuals[1]->sound_debug_dot_instances.emplace_back();
            break;
        }
        const auto before = original->static_models;
        const auto incoming = visuals[0]->static_models;
        const auto result = exchange_prepared_area_visuals(*original, visuals);
        EXPECT_EQ(result.status, ObjectVisualRefreshStatus::invalid_input) << result.diagnostic;
        EXPECT_EQ(original->static_models, before);
        EXPECT_EQ(visuals[0]->static_models, incoming);
        EXPECT_EQ(original->debug_shape_vertices[0].position.x, 1);
        EXPECT_EQ(visuals[0]->debug_shape_vertices[0].position.x, 10);
    }
}

TEST(PreparedVisualExchange, DuplicateExcessAndEmptyBatchesReject)
{
    auto original = area();
    std::array duplicates{detached(owner(40001), 1, 30), detached(owner(40001), 1, 40)};
    EXPECT_EQ(exchange_prepared_area_visuals(*original, duplicates).status, ObjectVisualRefreshStatus::invalid_input);
    std::vector<std::unique_ptr<PreviewScene>> excess(17);
    EXPECT_EQ(exchange_prepared_area_visuals(*original, excess).status, ObjectVisualRefreshStatus::invalid_input);
    EXPECT_EQ(exchange_prepared_area_visuals(*original, {}).status, ObjectVisualRefreshStatus::invalid_input);
}

TEST(PreparedVisualExchange, BatchPlacementRejectsAllBeforeApplyingInvalidTransforms)
{
    std::array visuals{detached(owner(40001), 1, 10), detached(owner(40002), 1, 20)};
    std::array<AreaObjectTransformInput, 2> transforms{};
    transforms[0].position = {7, 8, 9};
    transforms[1].scale.x = 0;
    auto result = place_prepared_creature_scenes(transforms, visuals);
    EXPECT_EQ(result.status, ObjectVisualRefreshStatus::invalid_input);
    EXPECT_EQ(visuals[0]->static_model_instance(0)->root_transform[3], glm::vec4(10, 2, 3, 1));
    transforms[1].scale.x = 1;
    transforms[1].position = {3, 2, 1};
    result = place_prepared_creature_scenes(transforms, visuals);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(visuals[0]->static_model_instance(0)->root_transform[3], glm::vec4(7, 8, 9, 1));
    EXPECT_EQ(visuals[1]->static_model_instance(0)->root_transform[3], glm::vec4(3, 2, 1, 1));
    transforms[1].position.x = std::numeric_limits<float>::infinity();
    EXPECT_EQ(place_prepared_creature_scenes(transforms, visuals).status, ObjectVisualRefreshStatus::invalid_input);
}

TEST(PreparedVisualExchange, ViewerPublicationsFenceRestorationAndRetainCameraSelectionAndArea)
{
    PreviewRenderResources resources{nullptr};
    ViewerSession viewer{resources};
    auto original = area();
    ASSERT_TRUE(viewer.install_prepared_area(original, "remote.are"));
    viewer.set_area_object_selection_enabled(true);
    ASSERT_TRUE(viewer.set_area_object_selection(owner(40001)));
    const auto generation = viewer.scene_generation();
    const auto position = viewer.camera().get_position();
    const auto target = viewer.camera().get_target();
    const auto before = viewer.scene()->static_models;
    std::array first{detached(owner(40001), 1, 30)};
    auto result = viewer.exchange_prepared_area_visuals(generation, 0, first);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(viewer.prepared_visual_publication(), 1);
    EXPECT_EQ(viewer.scene_generation(), generation);
    EXPECT_EQ(viewer.active_object(), owner(40001));
    EXPECT_EQ(viewer.local_active_object(), ObjectHandle{});
    EXPECT_EQ(viewer.camera().get_position(), position);
    EXPECT_EQ(viewer.camera().get_target(), target);
    std::array second{detached(owner(40001), 1, 40)};
    result = viewer.exchange_prepared_area_visuals(generation, 1, second);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    const auto newer = viewer.scene()->static_models;
    EXPECT_EQ(viewer.exchange_prepared_area_visuals(generation, 1, first).status, ObjectVisualRefreshStatus::invalid_input);
    EXPECT_EQ(viewer.scene()->static_models, newer);
    result = viewer.exchange_prepared_area_visuals(generation, 2, second);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    result = viewer.exchange_prepared_area_visuals(generation, 3, first);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(viewer.scene()->static_models.size(), before.size());
    EXPECT_EQ(viewer.scene()->static_models[0], before[0]);
    EXPECT_EQ(viewer.prepared_visual_publication(), 4);
    viewer.clear();
    EXPECT_EQ(viewer.exchange_prepared_area_visuals(generation, 4, first).status, ObjectVisualRefreshStatus::invalid_input);
    EXPECT_FALSE(viewer.scene());
}

TEST(PreparedVisualExchange, ViewerMembershipPublicationsPreserveCameraAndFenceOlderVisuals)
{
    PreviewRenderResources resources{nullptr};
    ViewerSession viewer{resources};
    auto original = area();
    ASSERT_TRUE(viewer.install_prepared_area(original, "remote.are"));
    viewer.set_area_object_selection_enabled(true);
    ASSERT_TRUE(viewer.set_area_object_selection(owner(40002)));
    const auto generation = viewer.scene_generation();
    const auto* scene = viewer.scene();
    const auto position = viewer.camera().get_position();
    const auto target = viewer.camera().get_target();
    std::array old_visual{detached(owner(40002), 1, 50)};
    std::array inserted{detached(owner(40004), 1, 40)};
    std::array removed{owner(40001)};
    EXPECT_EQ(viewer.update_prepared_area_memberships(generation + 1, 0, removed, inserted).status,
        ObjectVisualRefreshStatus::invalid_input);
    EXPECT_TRUE(inserted[0]);
    EXPECT_EQ(viewer.prepared_visual_publication(), 0);
    auto result = viewer.update_prepared_area_memberships(generation, 0, removed, inserted);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(viewer.prepared_visual_publication(), 1);
    EXPECT_EQ(viewer.scene(), scene);
    EXPECT_EQ(viewer.scene_generation(), generation);
    EXPECT_EQ(viewer.active_object(), owner(40002));
    EXPECT_EQ(viewer.camera().get_position(), position);
    EXPECT_EQ(viewer.camera().get_target(), target);
    EXPECT_EQ(viewer.exchange_prepared_area_visuals(generation, 0, old_visual).status,
        ObjectVisualRefreshStatus::invalid_input);
    EXPECT_EQ(viewer.update_prepared_area_memberships(generation, 0, removed, {}).status,
        ObjectVisualRefreshStatus::invalid_input);
    std::array selected{owner(40002)};
    result = viewer.update_prepared_area_memberships(generation, 1, selected, {});
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(viewer.active_object(), ObjectHandle{});
    EXPECT_EQ(viewer.prepared_visual_publication(), 2);
    EXPECT_EQ(viewer.scene(), scene);
    ASSERT_TRUE(viewer.set_area_object_selection(owner(40004)));
    viewer.clear();
    EXPECT_EQ(viewer.update_prepared_area_memberships(generation, 2, selected, {}).status,
        ObjectVisualRefreshStatus::invalid_input);
}

TEST(PreparedGalleryScenes, GridPreservesModelsAttachmentsMaterialsParticlesLightsAndWarnings)
{
    std::vector<std::unique_ptr<PreviewScene>> children;
    for (uint32_t i = 0; i < 3; ++i) {
        auto scene = detached(owner(50001 + i), i == 0 ? 2 : 1, 0);
        for (size_t j = 0; j < scene->static_models.size(); ++j) {
            scene->static_models[j]->bounds = {{0, 0, -1}, {2, 4, 3}};
            scene->static_model_instance(j)->root_transform = glm::mat4{1};
        }
        sync_model_instance_runtime_state(*scene);
        children.push_back(std::move(scene));
    }
    attach(*children[0], 1, 0);
    auto definition = std::make_shared<SceneParticleDefinition>();
    auto& particle = children[0]->particles.emplace_back(definition);
    particle.owner_model_index = 1;
    particle.owner_instance_handle = children[0]->static_model_instance_handles[1];
    particle.animation_time = 12.5f;
    children[1]->local_lights.push_back({.position = {1, 2, 3}, .radius = 4, .color = {1, 0, 0}, .base_radius = 4, .source = SceneLocalLightSource::authored_model, .model_index = 0});
    children[2]->source_load_events.push_back({PreviewLoadEventSeverity::warning, "test_missing_part", "Missing optional model"});
    const auto retained_model = children[0]->static_models[0];
    const auto native_count = kernel::objects().object_count();
    std::unique_ptr<PreviewScene> result;
    std::string error;
    ASSERT_TRUE(compose_creature_gallery_scenes(std::move(children), result, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    EXPECT_FALSE(result->owns_root_object || result->is_area);
    EXPECT_TRUE(result->external_object_identities);
    EXPECT_EQ(result->root_object, ObjectHandle{});
    ASSERT_EQ(result->static_models.size(), 4u);
    EXPECT_EQ(result->static_models[0], retained_model);
    const std::array translations{glm::vec3{-2.75f, 0.75f, 1}, glm::vec3{0.75f, 0.75f, 1}, glm::vec3{-2.75f, -4.75f, 1}};
    const std::array<size_t, 3> firsts{0, 2, 3};
    for (size_t i = 0; i < firsts.size(); ++i) {
        EXPECT_EQ(glm::vec3(result->static_model_instance(firsts[i])->root_transform[3]), translations[i]);
        EXPECT_EQ(result->static_area_model_info[firsts[i]].object, owner(uint32_t(50001 + i)));
    }
    const auto bounds = result->current_bounds();
    EXPECT_EQ(bounds.min, glm::vec3(-2.75f, -4.75f, 0));
    EXPECT_EQ(bounds.max, glm::vec3(2.75f, 4.75f, 4));
    ASSERT_EQ(result->model_attachments.size(), 1u);
    EXPECT_EQ(result->model_attachments[0].owner_instance_handle, result->static_model_instance_handles[0]);
    EXPECT_EQ(result->model_attachments[0].child_instance_handle, result->static_model_instance_handles[1]);
    const auto* material = result->material_overrides.get(result->static_model_instance(1)->material_override_handles[0]);
    ASSERT_NE(material, nullptr);
    EXPECT_EQ(material->material.plt_colors0, glm::uvec4(1));
    ASSERT_EQ(result->particles.size(), 1u);
    EXPECT_EQ(result->particles[0].definition, definition);
    EXPECT_EQ(result->particles[0].animation_time, 12.5f);
    EXPECT_EQ(result->particles[0].owner_model_index, 1u);
    EXPECT_EQ(result->particles[0].owner_instance_handle, result->static_model_instance_handles[1]);
    ASSERT_EQ(result->local_lights.size(), 1u);
    EXPECT_EQ(result->local_lights[0].model_index, 2u);
    EXPECT_EQ(result->local_lights[0].position, glm::vec3(1, 2, 3) + translations[1]);
    ASSERT_EQ(result->render_local_lights.size(), 1u);
    EXPECT_EQ(result->source_load_events.size(), 1u);
    EXPECT_EQ(result->load_report.events[0].category, "test_missing_part");
}

TEST(PreparedGalleryScenes, SingleChildIsCenteredAndGroundedThroughTheSameBatch)
{
    auto child = detached(owner(50001), 1, 0);
    child->static_models[0]->bounds = {{-4, -3, 2}, {2, 5, 7}};
    child->static_model_instance(0)->root_transform = glm::mat4{1};
    sync_model_instance_runtime_state(*child);
    std::vector<std::unique_ptr<PreviewScene>> children;
    children.push_back(std::move(child));
    std::unique_ptr<PreviewScene> result;
    std::string error;
    ASSERT_TRUE(compose_creature_gallery_scenes(std::move(children), result, error)) << error;
    EXPECT_EQ(result->current_bounds().min, glm::vec3(-3, -4, 0));
    EXPECT_EQ(result->current_bounds().max, glm::vec3(3, 4, 5));
    EXPECT_TRUE(result->playback_prepared);
}

TEST(PreparedGalleryScenes, InvalidChildrenAndBoundsPreserveOutput)
{
    auto result = std::make_unique<PreviewScene>();
    const auto* retained = result.get();
    std::string error;
    for (int mode = 0; mode < 10; ++mode) {
        SCOPED_TRACE(mode);
        std::vector<std::unique_ptr<PreviewScene>> children;
        children.push_back(detached(owner(50001), 1, 0));
        if (mode == 0) { children[0].reset(); }
        if (mode == 1) { children[0]->external_object_identities = false; }
        if (mode == 2) { children[0]->active_object.type = ObjectType::door; }
        if (mode == 3) { children.push_back(detached(owner(50001), 1, 0)); }
        if (mode == 4) { children[0]->static_model_attachment_binding_indices.clear(); }
        if (mode == 5) { children[0]->local_lights.push_back({.model_index = 5}); }
        if (mode == 6) { children[0]->static_models[0]->bounds.max.x = std::numeric_limits<float>::infinity(); }
        if (mode == 7) { children[0]->static_models[0]->bounds.min.z = 100; }
        if (mode == 8) {
            children[0]->static_models[0]->bounds.min.x = -std::numeric_limits<float>::max();
            children[0]->static_models[0]->bounds.max.x = std::numeric_limits<float>::max();
        }
        if (mode >= 6 && mode <= 8) { children[0]->static_model_instance(0)->current_bounds = children[0]->static_models[0]->bounds; }
        if (mode == 9) {
            for (uint32_t i = 1; i < 17; ++i) {
                children.push_back(detached(owner(50001 + i), 0, 0));
            }
        }
        EXPECT_FALSE(compose_creature_gallery_scenes(std::move(children), result, error)) << error;
        EXPECT_EQ(result.get(), retained);
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
    }
    ASSERT_TRUE(compose_creature_gallery_scenes({}, result, error)) << error;
    EXPECT_TRUE(result->static_models.empty());
}

TEST(PreparedGalleryScenes, PerChildHoldClipsSurviveViewerInstallation)
{
    std::vector<std::unique_ptr<PreviewScene>> children;
    for (uint32_t i = 0; i < 2; ++i) {
        auto child = detached(owner(50001 + i), 1, 0);
        child->static_model_instance(0)->root_transform = glm::mat4{1};
        child->static_models[0]->animations = {{.name = "default", .duration = 1}, {.name = "pause", .duration = 1}};
        child->hold_animation = i ? "default" : "pause";
        child->static_model_instance(0)->scene_animation_enabled = true;
        sync_model_instance_runtime_state(*child);
        children.push_back(std::move(child));
    }
    std::unique_ptr<PreviewScene> result;
    std::string error;
    ASSERT_TRUE(compose_creature_gallery_scenes(std::move(children), result, error)) << error;
    ASSERT_EQ(result->static_model_instance(0)->animation.clip, 1u);
    ASSERT_EQ(result->static_model_instance(1)->animation.clip, 0u);
    result->active_object = ObjectHandle{ObjectID{50000}, ObjectType::encounter, 7};
    const auto* installed = result.get();
    PreviewRenderResources resources{nullptr};
    ViewerSession viewer{resources};
    ASSERT_TRUE(viewer.install_prepared_object(result, "received gallery"));
    EXPECT_EQ(installed->static_model_instance(0)->animation.clip, 1u);
    EXPECT_EQ(installed->static_model_instance(1)->animation.clip, 0u);
    viewer.tick(16);
    EXPECT_EQ(viewer.local_active_object(), ObjectHandle{});
    viewer.clear();
}

} // namespace
