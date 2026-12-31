#include <nw/render/viewer/preview_model_animation.hpp>
#include <nw/render/viewer/preview_model_draws.hpp>
#include <nw/render/viewer/preview_scene.hpp>

#include <nw/model/Mdl.hpp>
#include <nw/render/nwn/model_loader.hpp>
#include <nw/render/nwn/nwn_animation.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

namespace {

std::string resolve_test_data_path(std::string_view path)
{
    const std::array candidates{
        std::filesystem::path{path},
        std::filesystem::path{"tests"} / std::filesystem::path{path},
    };
    for (const auto& candidate : candidates) {
        if (std::filesystem::exists(candidate)) {
            return candidate.string();
        }
    }
    return std::string{path};
}

std::unique_ptr<nw::render::RenderModel> make_two_clip_render_model(std::string name)
{
    nw::render::Skeleton skeleton;
    skeleton.joints.push_back(nw::render::Joint{
        .name = "root",
        .parent = -1,
        .node = 0,
        .bind_local = {},
        .root_correction = glm::mat4{1.0f},
        .inverse_bind_matrix = glm::mat4{1.0f},
    });
    nw::render::build_eval_order(skeleton);

    nw::render::AnimationClip x_clip;
    x_clip.name = "x";
    x_clip.duration = 1.0f;
    x_clip.skeleton = 0;
    x_clip.tracks.resize(1);
    x_clip.tracks[0].translations = {
        {.time = 0.0f, .value = glm::vec3{0.0f, 0.0f, 0.0f}},
        {.time = 1.0f, .value = glm::vec3{2.0f, 0.0f, 0.0f}},
    };

    nw::render::AnimationClip unnamed_clip;
    unnamed_clip.duration = 1.0f;
    unnamed_clip.skeleton = 0;
    unnamed_clip.tracks.resize(1);
    unnamed_clip.tracks[0].translations = {
        {.time = 0.0f, .value = glm::vec3{0.0f, 0.0f, 0.0f}},
        {.time = 1.0f, .value = glm::vec3{0.0f, 4.0f, 0.0f}},
    };

    auto model = std::make_unique<nw::render::RenderModel>();
    model->name = std::move(name);
    model->skeletons.push_back(std::move(skeleton));
    model->animations.push_back(std::move(x_clip));
    model->animations.push_back(std::move(unnamed_clip));
    model->skins.push_back(nw::render::Skin{
        .joints = {0},
        .inverse_bind_matrices = {glm::mat4{1.0f}},
    });
    return model;
}

nw::render::ParticleEffectDef make_named_particle_effect(std::string name)
{
    nw::render::ParticleEffectDef effect;
    effect.name = std::move(name);
    effect.materials.push_back(nw::render::ParticleMaterialDef{});

    nw::render::ParticleEmitterDef emitter;
    emitter.render.material = 0;
    emitter.max_particles = 8;
    emitter.emission.rate = 8.0f;
    emitter.initial.lifetime = {1.0f, 1.0f};
    emitter.initial.size_x = {1.0f, 1.0f};
    emitter.initial.size_y = {1.0f, 1.0f};
    effect.emitters.push_back(std::move(emitter));
    return effect;
}

void add_animation_particle_effect(
    nw::render::RenderModel& model,
    std::string animation,
    std::string effect_name)
{
    model.particle_systems.push_back(nw::render::ModelAssetParticleSystem{
        .name = effect_name,
        .animation_name = std::move(animation),
        .effect = make_named_particle_effect(std::move(effect_name)),
        .animation_length = 1.0f,
    });
}

bool scene_has_particle_effect(
    const nw::render::viewer::PreviewScene& scene,
    std::string_view name)
{
    return std::any_of(scene.particles.begin(), scene.particles.end(),
        [name](const auto& particles) {
            return particles.definition->import.effect.name == name;
        });
}

std::unique_ptr<nw::render::RenderModel> make_render_model_with_invalid_clip(std::string name)
{
    auto model = make_two_clip_render_model(std::move(name));
    if (!model || model->animations.size() < 2) {
        return model;
    }

    auto& invalid_clip = model->animations[1];
    invalid_clip.name = "invalid";
    invalid_clip.duration = 0.0f;
    invalid_clip.tracks[0].translations = {
        {.time = 1.0f, .value = glm::vec3{0.0f, 4.0f, 0.0f}},
    };
    return model;
}

std::unique_ptr<nw::render::RenderModel> make_nwn_animation_render_model(std::string_view path)
{
    nw::model::Mdl mdl{resolve_test_data_path(path)};
    if (!mdl.valid()) {
        return {};
    }

    auto result = nw::render::nwn::import_nwn_model_asset(mdl);
    if (!result.asset) {
        return {};
    }

    const auto& asset = *result.asset;
    auto model = std::make_unique<nw::render::RenderModel>();
    model->name = asset.name;
    model->materials = asset.materials;
    model->nodes = asset.nodes;
    model->primitives.reserve(asset.primitives.size());
    for (const auto& source : asset.primitives) {
        nw::render::Primitive primitive{};
        primitive.vertex_count = static_cast<uint32_t>(std::min<size_t>(
            source.vertex_count(), std::numeric_limits<uint32_t>::max()));
        primitive.index_count = static_cast<uint32_t>(std::min<size_t>(
            source.index_count(), std::numeric_limits<uint32_t>::max()));
        primitive.material = source.material;
        primitive.skin = source.skin;
        primitive.deformer = source.deformer;
        primitive.node = source.node;
        primitive.skinned = source.skinned;
        primitive.casts_shadow = source.casts_shadow;
        primitive.transform = source.transform;
        primitive.bounds = source.bounds;
        model->primitives.push_back(primitive);
    }
    model->skins = asset.skins;
    model->skeletons = asset.skeletons;
    model->animations = asset.animations;
    model->bounds = asset.bounds;
    model->shadow = asset.shadow;
    return model;
}

std::unique_ptr<nw::render::RenderModel> make_static_socket_render_model(
    std::string name,
    glm::vec3 node_translation,
    std::string socket_name,
    glm::mat4 socket_bind_transform = glm::mat4{1.0f})
{
    auto model = std::make_unique<nw::render::RenderModel>();
    model->name = std::move(name);
    model->nodes.push_back(nw::render::Node{
        .parent = -1,
        .world_transform = glm::translate(glm::mat4{1.0f}, node_translation),
    });
    model->sockets.push_back(nw::render::ModelSocket{
        .source_node_index = 0u,
        .bind_transform = socket_bind_transform,
        .name = std::move(socket_name),
    });
    model->bounds = nw::render::Bounds{
        .min = {0.0f, 0.0f, 0.0f},
        .max = {1.0f, 1.0f, 1.0f},
    };
    return model;
}

float max_abs_matrix_delta(const glm::mat4& lhs, const glm::mat4& rhs) noexcept
{
    float result = 0.0f;
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            result = std::max(result, std::abs(lhs[column][row] - rhs[column][row]));
        }
    }
    return result;
}

} // namespace

TEST(PreviewModelAnimation, DisabledAnimationPublishesStaticNodeWorldTransforms)
{
    namespace viewer = nw::render::viewer;

    auto model = std::make_unique<nw::render::RenderModel>();
    model->name = "static_nodes";
    model->nodes.push_back(nw::render::Node{
        .parent = -1,
        .world_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{1.0f, 2.0f, 3.0f}),
    });
    model->nodes.push_back(nw::render::Node{
        .parent = 0,
        .world_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{4.0f, 5.0f, 6.0f}),
    });

    viewer::PreviewScene scene;
    scene.add(std::move(model));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->root_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{10.0f, 20.0f, 30.0f});
    instance->animation.enabled = false;

    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    const auto stats = viewer::sample_render_model_animations(samples, scene);

    EXPECT_EQ(samples.size(), size_t{1});
    EXPECT_EQ(stats.input_count, size_t{1});
    EXPECT_EQ(stats.disabled_count, size_t{1});
    EXPECT_EQ(stats.sampled_count, size_t{0});
    EXPECT_TRUE(instance->animation.skin_matrices.empty());
    ASSERT_EQ(instance->attachment_node_world_transforms.size(), size_t{2});
    ASSERT_EQ(instance->attachment_node_transform_valid.size(), size_t{2});
    EXPECT_EQ(instance->attachment_node_transform_valid[0], 1u);
    EXPECT_EQ(instance->attachment_node_transform_valid[1], 1u);

    glm::mat4 node0{1.0f};
    glm::mat4 node1{1.0f};
    ASSERT_TRUE(nw::render::model_instance_node_world_transform(*instance, 0, node0));
    ASSERT_TRUE(nw::render::model_instance_node_world_transform(*instance, 1, node1));
    EXPECT_LT(max_abs_matrix_delta(
                  node0,
                  instance->root_transform * scene.static_models[0]->nodes[0].world_transform),
        1.0e-5f);
    EXPECT_LT(max_abs_matrix_delta(
                  node1,
                  instance->root_transform * scene.static_models[0]->nodes[1].world_transform),
        1.0e-5f);
}

TEST(PreviewModelAnimation, RenderModelAttachmentBindingDrivesCommonRoot)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.add(make_static_socket_render_model("owner", glm::vec3{2.0f, 3.0f, 4.0f}, "hand"));
    scene.add_attached(
        make_static_socket_render_model(
            "child",
            glm::vec3{0.0f, 0.0f, 0.0f},
            "grip",
            glm::translate(glm::mat4{1.0f}, glm::vec3{1.0f, 0.0f, 0.0f})),
        0u,
        "hand",
        "grip");

    ASSERT_EQ(scene.static_models.size(), size_t{2});
    ASSERT_EQ(scene.model_attachments.size(), size_t{1});
    const auto& binding = scene.model_attachments.front();
    EXPECT_EQ(binding.child_instance_handle, scene.static_model_instance_handles[1]);
    EXPECT_EQ(binding.owner_instance_handle, scene.static_model_instance_handles[0]);
    const auto* bound_child = scene.model_instances.get(binding.child_instance_handle);
    ASSERT_NE(bound_child, nullptr);
    EXPECT_EQ(bound_child->render_model_index, 1u);
    const auto* bound_owner = scene.model_instances.get(binding.owner_instance_handle);
    ASSERT_NE(bound_owner, nullptr);
    EXPECT_EQ(bound_owner->render_model_index, 0u);
    EXPECT_NE(binding.owner_socket_index, nw::render::kInvalidModelNodeIndex);
    EXPECT_NE(binding.child_source_socket_index, nw::render::kInvalidModelNodeIndex);

    scene.static_models[0]->sockets.front().name = "renamed_owner_after_binding";
    scene.static_models[1]->sockets.front().name = "renamed_child_after_binding";
    const auto sync_stats = viewer::sync_model_instance_runtime_state(scene);
    EXPECT_EQ(sync_stats.render_model_count, 2u);
    EXPECT_EQ(sync_stats.render_model_attachment_binding_count, 1u);
    EXPECT_EQ(sync_stats.render_model_attachment_root_resolved_count, 1u);
    EXPECT_EQ(sync_stats.render_model_attachment_root_failed_count, 0u);

    const auto* child_instance = scene.static_model_instance(1);
    ASSERT_NE(child_instance, nullptr);
    EXPECT_NEAR(child_instance->root_transform[3].x, 1.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->root_transform[3].y, 3.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->root_transform[3].z, 4.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->current_bounds.min.x, 1.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->current_bounds.min.y, 3.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->current_bounds.min.z, 4.0f, 1.0e-5f);

    glm::mat4 child_node_world{1.0f};
    ASSERT_TRUE(nw::render::model_instance_node_world_transform(*child_instance, 0, child_node_world));
    EXPECT_LT(max_abs_matrix_delta(child_node_world, child_instance->root_transform), 1.0e-5f);
}

TEST(PreviewModelAnimation, SampleThenSyncMovesAttachmentToCurrentOwnerSocket)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    auto owner = make_two_clip_render_model("animated_owner");
    owner->nodes.push_back(nw::render::Node{.parent = -1});
    owner->sockets.push_back(nw::render::ModelSocket{
        .source_node_index = 0u,
        .bind_transform = glm::mat4{1.0f},
        .name = "hand",
    });
    scene.add(std::move(owner));
    scene.add_attached(
        make_static_socket_render_model("child", glm::vec3{0.0f}, "grip"),
        0u,
        "hand");

    viewer::rebuild_render_model_animation_instances(scene, 0u, 0.5f);
    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    const auto sample_stats = viewer::sample_render_model_animations(samples, scene);
    constexpr std::array<uint32_t, 1> changed_roots{0u};
    const auto sync_stats = viewer::sync_model_instance_runtime_state(scene, changed_roots);

    EXPECT_EQ(sample_stats.sampled_count, 1u);
    EXPECT_EQ(sync_stats.render_model_count, 2u);
    EXPECT_EQ(sync_stats.render_model_attachment_root_resolved_count, 1u);
    const auto* child = scene.static_model_instance(1u);
    ASSERT_NE(child, nullptr);
    EXPECT_NEAR(child->root_transform[3].x, 1.0f, 5.0e-4f);
}

TEST(PreviewModelAnimation, RenderModelAttachmentBindingUsesRootWithoutChildSocket)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.add(make_static_socket_render_model("owner", glm::vec3{2.0f, 3.0f, 4.0f}, "tail"));
    scene.add_attached(
        make_static_socket_render_model(
            "child",
            glm::vec3{0.0f, 0.0f, 0.0f},
            "grip",
            glm::translate(glm::mat4{1.0f}, glm::vec3{1.0f, 0.0f, 0.0f})),
        0u,
        "tail",
        "tail");

    ASSERT_EQ(scene.model_attachments.size(), size_t{1});
    EXPECT_EQ(scene.model_attachments.front().child_source_socket_index, nw::render::kInvalidModelNodeIndex);

    const auto sync_stats = viewer::sync_model_instance_runtime_state(scene);
    EXPECT_EQ(sync_stats.render_model_attachment_binding_count, 1u);
    EXPECT_EQ(sync_stats.render_model_attachment_root_resolved_count, 1u);
    EXPECT_EQ(sync_stats.render_model_attachment_root_failed_count, 0u);

    const auto* child_instance = scene.static_model_instance(1);
    ASSERT_NE(child_instance, nullptr);
    EXPECT_NEAR(child_instance->root_transform[3].x, 2.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->root_transform[3].y, 3.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->root_transform[3].z, 4.0f, 1.0e-5f);
}

TEST(PreviewModelAnimation, RenderModelAttachmentBindingAppliesChildLocalScale)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.add(make_static_socket_render_model("owner", glm::vec3{2.0f, 3.0f, 4.0f}, "hand"));
    scene.add_attached(
        make_static_socket_render_model("child", glm::vec3{0.0f, 0.0f, 0.0f}, "grip"),
        0u,
        "hand",
        {},
        2.0f);

    ASSERT_EQ(scene.model_attachments.size(), size_t{1});
    EXPECT_FLOAT_EQ(scene.model_attachments.front().child_local_scale, 2.0f);

    const auto sync_stats = viewer::sync_model_instance_runtime_state(scene);
    EXPECT_EQ(sync_stats.render_model_attachment_binding_count, 1u);
    EXPECT_EQ(sync_stats.render_model_attachment_root_resolved_count, 1u);
    EXPECT_EQ(sync_stats.render_model_attachment_root_failed_count, 0u);

    const auto* child_instance = scene.static_model_instance(1);
    ASSERT_NE(child_instance, nullptr);
    EXPECT_NEAR(child_instance->root_transform[0][0], 2.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->root_transform[1][1], 2.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->root_transform[2][2], 2.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->root_transform[3].x, 2.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->root_transform[3].y, 3.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->root_transform[3].z, 4.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->current_bounds.min.x, 2.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->current_bounds.min.y, 3.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->current_bounds.min.z, 4.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->current_bounds.max.x, 4.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->current_bounds.max.y, 5.0f, 1.0e-5f);
    EXPECT_NEAR(child_instance->current_bounds.max.z, 6.0f, 1.0e-5f);
}

TEST(PreviewModelAnimation, RenderModelAttachmentBindingDropsStaleOwnerHandle)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.add(make_static_socket_render_model("owner", glm::vec3{2.0f, 3.0f, 4.0f}, "hand"));
    scene.add_attached(make_static_socket_render_model("child", glm::vec3{0.0f, 0.0f, 0.0f}, "grip"),
        0u,
        "hand");

    ASSERT_EQ(scene.model_attachments.size(), size_t{1});
    auto* child_instance = scene.static_model_instance(1);
    ASSERT_NE(child_instance, nullptr);
    child_instance->root_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{9.0f, 8.0f, 7.0f});
    const glm::mat4 preserved_root = child_instance->root_transform;

    scene.model_instances.destroy(scene.static_model_instance_handles[0]);
    const auto sync_stats = viewer::sync_model_instance_runtime_state(scene);
    EXPECT_EQ(sync_stats.render_model_count, 1u);
    EXPECT_EQ(sync_stats.render_model_attachment_binding_count, 1u);
    EXPECT_EQ(sync_stats.render_model_attachment_root_resolved_count, 0u);
    EXPECT_EQ(sync_stats.render_model_attachment_root_failed_count, 1u);

    child_instance = scene.static_model_instance(1);
    ASSERT_NE(child_instance, nullptr);
    EXPECT_LT(max_abs_matrix_delta(child_instance->root_transform, preserved_root), 1.0e-5f);
    EXPECT_EQ(scene.static_model_instance(0), nullptr);
}

TEST(PreviewModelAnimation, CollectsNamesAndSamplesSceneRenderModelInstances)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.add(make_two_clip_render_model("first"));
    scene.add(make_two_clip_render_model("second"));

    ASSERT_EQ(scene.static_model_instance_handles.size(), 2u);
    ASSERT_TRUE(viewer::supports_render_model_animations(scene));

    const auto names = viewer::collect_render_model_animation_names(*scene.static_models[0]);
    ASSERT_EQ(names.size(), 2u);
    EXPECT_EQ(names[0], "x");
    EXPECT_EQ(names[1], "clip 1");

    viewer::rebuild_render_model_animation_instances(scene, 1, -2.0f);
    auto* first = scene.model_instances.get(scene.static_model_instance_handles[0]);
    auto* second = scene.model_instances.get(scene.static_model_instance_handles[1]);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_EQ(scene.static_model_instance(0), first);
    EXPECT_EQ(std::as_const(scene).static_model_instance(1), second);
    EXPECT_EQ(scene.static_model_instance(2), nullptr);
    EXPECT_TRUE(first->animation.enabled);
    EXPECT_TRUE(second->animation.enabled);
    EXPECT_TRUE(first->animation.backend);
    EXPECT_TRUE(second->animation.backend);
    EXPECT_EQ(first->animation.clip, 1u);
    EXPECT_EQ(second->animation.clip, 1u);
    EXPECT_FLOAT_EQ(first->animation.time, 0.0f);
    EXPECT_FLOAT_EQ(second->animation.time, 0.0f);

    first->animation.time = 0.25f;
    second->animation.time = 0.5f;
    viewer::advance_render_model_animation_times(scene, 0.25f);
    EXPECT_FLOAT_EQ(first->animation.time, 0.5f);
    EXPECT_FLOAT_EQ(second->animation.time, 0.75f);
    viewer::advance_render_model_animation_times(scene, -1.0f);
    EXPECT_FLOAT_EQ(first->animation.time, 0.5f);
    EXPECT_FLOAT_EQ(second->animation.time, 0.75f);

    viewer::set_render_model_animation_clip(scene, 3, 1.0f);
    EXPECT_EQ(first->animation.clip, 3u);
    EXPECT_EQ(second->animation.clip, 3u);
    EXPECT_FLOAT_EQ(first->animation.time, 1.0f);
    EXPECT_FLOAT_EQ(second->animation.time, 1.0f);

    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    const auto stats = viewer::sample_render_model_animations(samples, scene);
    EXPECT_EQ(samples.size(), size_t{2});
    EXPECT_EQ(stats.input_count, size_t{2});
    EXPECT_EQ(stats.sampled_count, size_t{2});
    EXPECT_FALSE(first->animation.skin_matrices.empty());
    EXPECT_FALSE(second->animation.skin_matrices.empty());
}

TEST(PreviewModelAnimation, BootstrapSampleProducesSkinMatricesWithoutTick)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.add(make_two_clip_render_model("session"));

    viewer::rebuild_render_model_animation_instances(scene, 0, 0.0f);

    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    const auto stats = viewer::sample_render_model_animations(samples, scene);

    ASSERT_EQ(samples.size(), size_t{1});
    EXPECT_EQ(stats.input_count, size_t{1});
    EXPECT_EQ(stats.sampled_count, size_t{1});
    const auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_FALSE(instance->animation.skin_matrices.empty());
}

TEST(PreviewModelAnimation, InvalidRenderModelClipDoesNotDisableValidClip)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.add(make_render_model_with_invalid_clip("partial"));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->animation = {};

    ASSERT_TRUE(viewer::set_render_model_animation_clip_by_name(scene, "x", 0.5f));
    ASSERT_TRUE(instance->animation.enabled);
    ASSERT_TRUE(instance->animation.backend);

    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    const auto stats = viewer::sample_render_model_animations(samples, scene);
    EXPECT_EQ(stats.input_count, size_t{1});
    EXPECT_EQ(stats.sampled_count, size_t{1});

    glm::mat4 node_world{1.0f};
    ASSERT_TRUE(nw::render::model_instance_node_world_transform(*instance, 0, node_world));
    EXPECT_NEAR(node_world[3].x, 1.0f, 5.0e-4f);
}

TEST(PreviewModelAnimation, SelectsRenderModelAnimationByName)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene scene;
    scene.add(make_two_clip_render_model("static"));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->animation = {};
    instance->animation.playback_rate = -1.0f;

    EXPECT_FALSE(viewer::set_render_model_animation_clip_by_name(scene, "missing", 1.0f));
    EXPECT_TRUE(viewer::set_render_model_animation_clip_by_name(scene, "x", -1.0f));

    EXPECT_TRUE(instance->animation.enabled);
    EXPECT_TRUE(instance->animation.backend);
    EXPECT_EQ(instance->animation.clip, 0u);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.0f);
    EXPECT_FLOAT_EQ(instance->animation.playback_rate, 1.0f);

    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    const auto stats = viewer::sample_render_model_animations(samples, scene);
    EXPECT_EQ(stats.input_count, size_t{1});
    EXPECT_EQ(stats.sampled_count, size_t{1});
}

TEST(PreviewModelAnimation, SamplesNwnModelAssetAnimationByNameThroughSceneBridge)
{
    namespace viewer = nw::render::viewer;

    auto model = make_nwn_animation_render_model("test_data/user/development/c_bodak.mdl");
    ASSERT_TRUE(model);
    const auto walk_clip = std::find_if(model->animations.begin(), model->animations.end(), [](const auto& clip) {
        return clip.name == "walk";
    });
    ASSERT_NE(walk_clip, model->animations.end());

    viewer::PreviewScene scene;
    scene.add(std::move(model));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->animation = {};

    EXPECT_TRUE(viewer::set_render_model_animation_clip_by_name(scene, "walk", 0.25f));
    EXPECT_TRUE(instance->animation.enabled);
    EXPECT_TRUE(instance->animation.backend);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.25f);

    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    const auto stats = viewer::sample_render_model_animations(samples, scene);
    EXPECT_EQ(stats.input_count, size_t{1});
    EXPECT_EQ(stats.sampled_count, size_t{1});
    EXPECT_FALSE(instance->attachment_node_world_transforms.empty());
    EXPECT_EQ(instance->attachment_node_world_transforms.size(), instance->attachment_node_transform_valid.size());

    size_t valid_node_transform_count = 0;
    for (const auto valid : instance->attachment_node_transform_valid) {
        valid_node_transform_count += valid != 0u ? 1u : 0u;
    }
    EXPECT_GT(valid_node_transform_count, 0u);

    const auto sampled_primitive = std::find_if(
        scene.static_models.front()->primitives.begin(),
        scene.static_models.front()->primitives.end(),
        [&](const nw::render::Primitive& primitive) {
            glm::mat4 sampled_world{1.0f};
            if (!nw::render::model_instance_node_world_transform(*instance, primitive.node, sampled_world)) {
                return false;
            }
            const glm::mat4 static_world = instance->root_transform * primitive.transform;
            return max_abs_matrix_delta(sampled_world, static_world) > 1.0e-4f;
        });
    ASSERT_NE(sampled_primitive, scene.static_models.front()->primitives.end());

    glm::mat4 sampled_node_world{1.0f};
    ASSERT_TRUE(nw::render::model_instance_node_world_transform(*instance, sampled_primitive->node, sampled_node_world));
    const glm::mat4 draw_world = nw::render::model_instance_primitive_world_transform(
        instance,
        instance->root_transform,
        *sampled_primitive);
    EXPECT_LT(max_abs_matrix_delta(draw_world, sampled_node_world), 1.0e-5f);
}

TEST(PreviewModelAnimation, SamplesNwnSkinnedModelAssetAnimationThroughCommonInstance)
{
    namespace viewer = nw::render::viewer;

    auto model = make_nwn_animation_render_model("test_data/user/development/c_mindflayer.mdl");
    ASSERT_TRUE(model);
    const auto clip_it = std::find_if(model->animations.begin(), model->animations.end(), [](const auto& clip) {
        return clip.name == "cpause1";
    });
    ASSERT_NE(clip_it, model->animations.end());

    const auto skinned_primitive = std::find_if(model->primitives.begin(), model->primitives.end(), [](const auto& primitive) {
        return primitive.skinned;
    });
    ASSERT_NE(skinned_primitive, model->primitives.end());
    ASSERT_LT(skinned_primitive->skin, model->skins.size());
    const uint32_t skin_index = skinned_primitive->skin;

    viewer::PreviewScene scene;
    scene.add(std::move(model));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->animation = {};

    EXPECT_TRUE(viewer::set_render_model_animation_clip_by_name(scene, "cpause1", 0.0f));
    EXPECT_TRUE(instance->animation.enabled);
    EXPECT_TRUE(instance->animation.backend);

    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    auto stats = viewer::sample_render_model_animations(samples, scene);
    EXPECT_EQ(stats.input_count, size_t{1});
    EXPECT_EQ(stats.sampled_count, size_t{1});
    ASSERT_LT(skin_index, instance->animation.skin_matrices.size());
    ASSERT_FALSE(instance->animation.skin_matrices[skin_index].empty());
    const auto first_matrices = instance->animation.skin_matrices[skin_index];

    viewer::set_render_model_animation_time(scene, 1.13333f);
    stats = viewer::sample_render_model_animations(samples, scene);
    EXPECT_EQ(stats.input_count, size_t{1});
    EXPECT_EQ(stats.sampled_count, size_t{1});
    ASSERT_LT(skin_index, instance->animation.skin_matrices.size());
    ASSERT_EQ(instance->animation.skin_matrices[skin_index].size(), first_matrices.size());

    float max_delta = 0.0f;
    for (size_t i = 0; i < first_matrices.size(); ++i) {
        max_delta = std::max(
            max_delta,
            max_abs_matrix_delta(first_matrices[i], instance->animation.skin_matrices[skin_index][i]));
    }
    EXPECT_GT(max_delta, 1.0e-4f);
}

TEST(PreviewModelAnimation, NwnSkinnedModelAssetPreparedSurfacesUseSampledSkinMatrices)
{
    namespace viewer = nw::render::viewer;

    auto model = make_nwn_animation_render_model("test_data/user/development/c_mindflayer.mdl");
    ASSERT_TRUE(model);
    ASSERT_TRUE(std::any_of(model->primitives.begin(), model->primitives.end(), [](const auto& primitive) {
        return primitive.skinned;
    }));

    viewer::PreviewScene scene;
    scene.add(std::move(model));

    EXPECT_TRUE(viewer::set_render_model_animation_clip_by_name(scene, "cpause1", 0.0f));
    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    const auto sample_stats = viewer::sample_render_model_animations(samples, scene);
    EXPECT_EQ(sample_stats.input_count, size_t{1});
    EXPECT_EQ(sample_stats.sampled_count, size_t{1});

    viewer::PreviewPreparedModelDraws prepared;
    nw::render::PreparedModelSurfaceDrawList surfaces;
    viewer::collect_prepared_model_surface_draws(prepared, surfaces, scene);

    EXPECT_GT(surfaces.stats.render_model_draw_count, 0u);
    const auto& skin_table = surfaces.render_model_skins.stats;
    EXPECT_GT(skin_table.render_model_skinned_surface_count, 0u);
    EXPECT_EQ(skin_table.assigned_surface_count, skin_table.render_model_skinned_surface_count);
    EXPECT_GT(skin_table.table_entry_count, 0u);
    EXPECT_GT(skin_table.matrix_count, 0u);
    EXPECT_EQ(skin_table.bind_pose_fallback_surface_count, 0u);
    EXPECT_EQ(skin_table.invalid_skin_index_count, 0u);
    EXPECT_EQ(skin_table.invalid_matrix_range_count, 0u);

    const auto runtime_report = viewer::build_preview_runtime_model_reports(scene, &surfaces);
    ASSERT_EQ(runtime_report.models.size(), size_t{1});
    EXPECT_GT(runtime_report.models[0].skin_matrix_row_count, size_t{0});
    EXPECT_TRUE(runtime_report.prepared_skin_table_available);
    EXPECT_EQ(runtime_report.prepared_skin_table_stats.assigned_surface_count,
        skin_table.assigned_surface_count);
}

TEST(PreviewModelAnimation, RuntimeReportCountsRenderModelAnimationAndParticles)
{
    namespace viewer = nw::render::viewer;

    auto model = make_two_clip_render_model("runtime_report");
    model->primitives.push_back(nw::render::Primitive{
        .vertex_count = 3,
        .index_count = 3,
        .skin = 0,
        .skinned = true,
        .casts_shadow = true,
    });

    nw::render::ParticleEffectDef effect;
    effect.materials.push_back(nw::render::ParticleMaterialDef{});
    nw::render::ParticleEmitterDef emitter;
    emitter.render.material = 0;
    emitter.max_particles = 8;
    emitter.emission.rate = 8.0f;
    emitter.initial.lifetime = {1.0f, 1.0f};
    emitter.initial.size_x = {1.0f, 1.0f};
    emitter.initial.size_y = {1.0f, 1.0f};
    effect.emitters.push_back(std::move(emitter));
    model->particle_systems.push_back(nw::render::ModelAssetParticleSystem{
        .name = "runtime_report_fx",
        .animation_name = "x",
        .effect = std::move(effect),
        .effect_events = {{.time = 0.0f, .burst_count = 1u}},
        .animation_length = 1.0f,
    });

    viewer::PreviewScene scene;
    scene.add(std::move(model));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_TRUE(viewer::set_render_model_animation_clip_by_name(scene, "x", 0.5f));

    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    const auto stats = viewer::sample_render_model_animations(samples, scene);
    EXPECT_EQ(stats.input_count, size_t{1});
    EXPECT_EQ(stats.sampled_count, size_t{1});

    const auto report = viewer::build_preview_runtime_model_reports(scene);
    EXPECT_EQ(report.render_model_count, size_t{1});
    EXPECT_EQ(report.skinned_model_count, size_t{1});
    EXPECT_EQ(report.animated_model_count, size_t{1});
    EXPECT_EQ(report.animation_enabled_model_count, size_t{1});
    EXPECT_EQ(report.animation_backend_ready_model_count, size_t{1});
    EXPECT_EQ(report.scene_particle_system_count, size_t{1});
    EXPECT_EQ(report.scene_particle_emitter_count, size_t{1});
    ASSERT_EQ(report.models.size(), size_t{1});

    const auto& runtime = report.models[0];
    EXPECT_EQ(runtime.owner, "runtime_report");
    EXPECT_TRUE(runtime.instance_handle_valid);
    EXPECT_TRUE(runtime.instance_present);
    EXPECT_EQ(runtime.primitive_count, size_t{1});
    EXPECT_EQ(runtime.skinned_primitive_count, size_t{1});
    EXPECT_EQ(runtime.skin_count, size_t{1});
    EXPECT_EQ(runtime.skeleton_count, size_t{1});
    EXPECT_EQ(runtime.animation_count, size_t{2});
    EXPECT_EQ(runtime.selected_clip_index, 0u);
    EXPECT_EQ(runtime.selected_clip_name, "x");
    EXPECT_NEAR(runtime.clip_time, 0.5f, 1.0e-5f);
    EXPECT_TRUE(runtime.animation_enabled);
    EXPECT_TRUE(runtime.animation_backend_ready);
    EXPECT_EQ(runtime.skin_matrix_table_count, size_t{1});
    EXPECT_EQ(runtime.skin_matrix_row_count, size_t{1});
    EXPECT_EQ(runtime.particle_system_count, size_t{1});
    EXPECT_EQ(runtime.scene_particle_system_count, size_t{1});
    EXPECT_EQ(runtime.scene_particle_emitter_count, size_t{1});
    EXPECT_EQ(runtime.scene_particle_max_particles_total, 8u);
    EXPECT_EQ(runtime.scene_particle_event_count, size_t{1});
}

TEST(PreviewModelAnimation, SelectsFirstAvailableRenderModelAnimationName)
{
    namespace viewer = nw::render::viewer;
    using namespace std::string_view_literals;

    viewer::PreviewScene scene;
    scene.add(make_two_clip_render_model("static"));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->animation = {};

    constexpr std::array candidates{"missing"sv, "x"sv};
    EXPECT_EQ(viewer::find_first_render_model_animation_clip_name(scene, candidates), "x"sv);
    EXPECT_TRUE(viewer::set_render_model_animation_clip_by_first_name(scene, candidates, 0.5f));

    EXPECT_TRUE(instance->animation.enabled);
    EXPECT_TRUE(instance->animation.backend);
    EXPECT_EQ(instance->animation.clip, 0u);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.5f);

    constexpr std::array no_matches{"missing"sv, ""sv};
    EXPECT_TRUE(viewer::find_first_render_model_animation_clip_name(scene, no_matches).empty());
    EXPECT_FALSE(viewer::set_render_model_animation_clip_by_first_name(scene, no_matches, 1.0f));
    EXPECT_EQ(instance->animation.clip, 0u);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.5f);
}

TEST(PreviewModelAnimation, CreatureTurnsSelectAuthoredOrReversedBodyClips)
{
    namespace viewer = nw::render::viewer;

    auto fallback_model = make_two_clip_render_model("turn_fallback");
    fallback_model->animations[0].name = "cturnr";
    fallback_model->animations[1].name = "chturnl";
    auto authored_model = make_two_clip_render_model("authored_left_turn");
    authored_model->animations[0].name = "cturnr";
    authored_model->animations[1].name = "ccturnl";

    constexpr nw::ObjectHandle fallback_owner{
        .id = nw::ObjectID{1},
        .type = nw::ObjectType::creature,
        .version = 1,
    };
    constexpr nw::ObjectHandle authored_owner{
        .id = nw::ObjectID{2},
        .type = nw::ObjectType::creature,
        .version = 1,
    };
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.add(std::move(fallback_model));
    scene.add(std::move(authored_model));
    scene.static_area_model_info[0] = {
        .kind = nw::ObjectType::creature,
        .object = fallback_owner,
    };
    scene.static_area_model_info[1] = {
        .kind = nw::ObjectType::creature,
        .object = authored_owner,
    };

    const std::array left_inputs{
        viewer::AreaCreatureAnimationInput{
            .owner = fallback_owner,
            .locomotion = viewer::AreaCreatureLocomotion::turning_left,
        },
        viewer::AreaCreatureAnimationInput{
            .owner = authored_owner,
            .locomotion = viewer::AreaCreatureLocomotion::turning_left,
        },
    };
    const auto left_stats = viewer::update_area_creature_animations(scene, left_inputs);
    EXPECT_EQ(left_stats.changed_model_count, 2u);

    auto* fallback_instance = scene.static_model_instance(0);
    const auto* authored_instance = scene.static_model_instance(1);
    ASSERT_NE(fallback_instance, nullptr);
    ASSERT_NE(authored_instance, nullptr);
    EXPECT_EQ(fallback_instance->animation.clip, 0u);
    EXPECT_FLOAT_EQ(fallback_instance->animation.playback_rate, -1.0f);
    EXPECT_FLOAT_EQ(fallback_instance->animation.time, 1.0f);
    EXPECT_EQ(authored_instance->animation.clip, 1u);
    EXPECT_FLOAT_EQ(authored_instance->animation.playback_rate, 1.0f);
    EXPECT_FLOAT_EQ(authored_instance->animation.time, 0.0f);

    viewer::advance_render_model_animation_times(scene, 0.25f);
    EXPECT_FLOAT_EQ(fallback_instance->animation.time, 0.75f);

    const std::array right_inputs{viewer::AreaCreatureAnimationInput{
        .owner = fallback_owner,
        .locomotion = viewer::AreaCreatureLocomotion::turning_right,
    }};
    const auto right_stats = viewer::update_area_creature_animations(scene, right_inputs);
    EXPECT_EQ(right_stats.changed_model_count, 1u);
    EXPECT_EQ(fallback_instance->animation.clip, 0u);
    EXPECT_FLOAT_EQ(fallback_instance->animation.playback_rate, 1.0f);
    EXPECT_FLOAT_EQ(fallback_instance->animation.time, 0.0f);

    const auto repeated_right_stats = viewer::update_area_creature_animations(scene, right_inputs);
    EXPECT_EQ(repeated_right_stats.changed_model_count, 0u);
}

TEST(PreviewModelAnimation, DefaultDoorHoldReusesPoseBetweenTransitions)
{
    namespace viewer = nw::render::viewer;
    auto model = make_two_clip_render_model("door_hold");
    model->animations[0].name = "closed";
    model->animations[0].tracks[0].translations[1].value = glm::vec3{0.0f};
    model->animations[1].name = "opening1";
    model->animations[1].tracks[0].translations[1].value = glm::vec3{2.0f, 0.0f, 0.0f};
    auto opened = model->animations[1];
    opened.name = "opened1";
    opened.tracks[0].translations[0].value = opened.tracks[0].translations[1].value;
    auto closing = model->animations[1];
    closing.name = "closing1";
    std::swap(closing.tracks[0].translations[0].value, closing.tracks[0].translations[1].value);
    model->animations.push_back(std::move(opened));
    model->animations.push_back(std::move(closing));

    constexpr nw::ObjectHandle door{.id = nw::ObjectID{14}, .type = nw::ObjectType::door, .version = 1};
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.add(std::move(model));
    scene.static_area_model_info[0] = {.kind = nw::ObjectType::door, .object = door};
    ASSERT_TRUE(viewer::prime_scene_hold_animation(scene));
    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    ASSERT_EQ(viewer::sample_render_model_animations(samples, scene).sampled_count, 1u);
    // Repeated identical keys deliberately exercise a clip that isn't covered
    // by the single-key constant-pose optimization.
    EXPECT_FALSE(instance->animation.published_inputs.constant_pose);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.0f);
    EXPECT_FLOAT_EQ(instance->animation.playback_rate, 0.0f);
    EXPECT_FALSE(instance->animation.looping);
    viewer::advance_render_model_animation_times(scene, 0.25f);
    EXPECT_EQ(viewer::sample_render_model_animations(samples, scene).reused_count, 1u);

    for (const auto state : {viewer::AreaDoorAnimationState::open1, viewer::AreaDoorAnimationState::closed}) {
        std::array inputs{viewer::AreaDoorAnimationInput{
            .owner = door, .state = state, .phase = viewer::AreaDoorAnimationPhase::transition}};
        ASSERT_EQ(viewer::update_area_door_animations(scene, inputs).changed_model_count, 1u);
        viewer::advance_render_model_animation_times(scene, 0.5f);
        EXPECT_EQ(viewer::sample_render_model_animations(samples, scene).reused_count, 0u);
        EXPECT_NEAR(instance->animation.pose.local[0].translation.x, 1.0f, 1.0e-3f);
        inputs[0].phase = viewer::AreaDoorAnimationPhase::hold;
        EXPECT_EQ(viewer::update_area_door_animations(scene, inputs).changed_model_count, 0u);
        viewer::advance_render_model_animation_times(scene, 0.5f);
        ASSERT_EQ(viewer::update_area_door_animations(scene, inputs).changed_model_count, 1u);
        EXPECT_EQ(viewer::sample_render_model_animations(samples, scene).reused_count, 0u);
        const auto held_pose = instance->animation.pose.local[0].translation;
        EXPECT_FLOAT_EQ(held_pose.x, state == viewer::AreaDoorAnimationState::open1 ? 2.0f : 0.0f);
        viewer::advance_render_model_animation_times(scene, 0.25f);
        EXPECT_EQ(viewer::sample_render_model_animations(samples, scene).reused_count, 1u);
        EXPECT_EQ(instance->animation.pose.local[0].translation, held_pose);
    }
}

TEST(PreviewModelAnimation, StandaloneDoorDefaultHoldsButExplicitClipPlays)
{
    namespace viewer = nw::render::viewer;
    auto model = make_two_clip_render_model("standalone_door");
    model->animations[0].name = "closed";
    model->animations[1].name = "opening1";
    viewer::PreviewScene scene;
    scene.root_object = nw::ObjectHandle{.id = nw::ObjectID{15}, .type = nw::ObjectType::door, .version = 1};
    scene.add(std::move(model));
    ASSERT_TRUE(viewer::prime_scene_hold_animation(scene));
    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    viewer::advance_render_model_animation_times(scene, 0.25f);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.0f);
    EXPECT_FLOAT_EQ(instance->animation.playback_rate, 0.0f);
    ASSERT_TRUE(viewer::set_render_model_animation_clip_by_name(scene, "opening1", 0.0f));
    viewer::advance_render_model_animation_times(scene, 0.25f);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.25f);
}

TEST(PreviewModelAnimation, DoorAnimationLeaseUpdatesEveryJoinedRowAndRestoresState)
{
    namespace viewer = nw::render::viewer;

    auto first = make_two_clip_render_model("joined_door_first");
    first->animations[0].name = "opening1";
    first->animations[1].name = "opened1";
    auto second = make_two_clip_render_model("joined_door_second");
    second->animations[0].name = "opening1";
    second->animations[1].name = "opened1";

    constexpr nw::ObjectHandle door{
        .id = nw::ObjectID{11},
        .type = nw::ObjectType::door,
        .version = 1,
    };
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.add(std::move(first));
    scene.add(std::move(second));
    for (auto& info : scene.static_area_model_info) {
        info = {
            .kind = nw::ObjectType::door,
            .object = door,
        };
    }

    std::array<uint32_t, 2> original_clip{};
    std::array<float, 2> original_time{};
    for (size_t index = 0; index < 2; ++index) {
        auto* instance = scene.static_model_instance(index);
        ASSERT_NE(instance, nullptr);
        instance->animation.clip = static_cast<uint32_t>(index);
        instance->animation.time = 0.25f + static_cast<float>(index);
        instance->animation.playback_rate = -0.5f;
        instance->animation.looping = true;
        instance->animation.enabled = false;
        instance->scene_animation_enabled = false;
        instance->animation.pose.local.resize(1);
        instance->animation.pose.local[0].translation
            = glm::vec3{static_cast<float>(index + 1), 2.0f, 3.0f};
        instance->attachment_node_transform_valid = {1u, 0u};
        original_clip[index] = instance->animation.clip;
        original_time[index] = instance->animation.time;
    }

    const std::array hold_inputs{viewer::AreaDoorAnimationInput{
        .owner = door,
        .state = viewer::AreaDoorAnimationState::open1,
        .phase = viewer::AreaDoorAnimationPhase::hold,
    }};
    const std::array transition_inputs{viewer::AreaDoorAnimationInput{
        .owner = door,
        .state = viewer::AreaDoorAnimationState::open1,
        .phase = viewer::AreaDoorAnimationPhase::transition,
    }};

    viewer::AreaDoorAnimationLease lease;
    for (size_t cycle = 0; cycle < 100; ++cycle) {
        const auto begin = viewer::begin_area_door_animation_lease(
            scene, hold_inputs, lease);
        ASSERT_EQ(begin.rejected_input_count, 0u);
        ASSERT_EQ(begin.matched_model_count, 2u);
        ASSERT_EQ(lease.rows.size(), 2u);
        EXPECT_GE(lease.rows.capacity(), 2u);

        const auto transition = viewer::update_area_door_animations(
            scene, transition_inputs);
        EXPECT_EQ(transition.changed_model_count, 2u);
        for (size_t index = 0; index < 2; ++index) {
            const auto* instance = scene.static_model_instance(index);
            ASSERT_NE(instance, nullptr);
            EXPECT_EQ(instance->animation.clip, 0u);
            EXPECT_FLOAT_EQ(instance->animation.time, 0.0f);
            EXPECT_FALSE(instance->animation.looping);
        }

        viewer::advance_render_model_animation_times(scene, 1.0f);
        const auto held = viewer::update_area_door_animations(
            scene, hold_inputs);
        EXPECT_EQ(held.changed_model_count, 2u);
        for (size_t index = 0; index < 2; ++index) {
            const auto* instance = scene.static_model_instance(index);
            ASSERT_NE(instance, nullptr);
            EXPECT_EQ(instance->animation.clip, 1u);
            EXPECT_FLOAT_EQ(instance->animation.playback_rate, 0.0f);
        }

        ASSERT_TRUE(viewer::restore_area_door_animation_lease(scene, lease));
        EXPECT_FALSE(lease.active);
        for (size_t index = 0; index < 2; ++index) {
            const auto* instance = scene.static_model_instance(index);
            ASSERT_NE(instance, nullptr);
            EXPECT_EQ(instance->animation.clip, original_clip[index]);
            EXPECT_FLOAT_EQ(instance->animation.time, original_time[index]);
            EXPECT_FLOAT_EQ(instance->animation.playback_rate, -0.5f);
            EXPECT_TRUE(instance->animation.looping);
            EXPECT_FALSE(instance->animation.enabled);
            EXPECT_FALSE(instance->scene_animation_enabled);
            ASSERT_EQ(instance->animation.pose.local.size(), 1u);
            EXPECT_EQ(instance->animation.pose.local[0].translation,
                glm::vec3(static_cast<float>(index + 1), 2.0f, 3.0f));
            EXPECT_EQ(instance->attachment_node_transform_valid,
                (std::vector<uint8_t>{1u, 0u}));
            EXPECT_FALSE(instance->animation.backend);
        }
    }
}

TEST(PreviewModelAnimation, ContainerReversesAndHoldsWithoutDedicatedPose)
{
    namespace viewer = nw::render::viewer;
    auto model = make_two_clip_render_model("container");
    model->animations[0].name = "close2open";
    model->animations[1].name = "open2close";
    model->animations[1].duration = 2.f;
    constexpr nw::ObjectHandle chest{nw::ObjectID{12}, nw::ObjectType::placeable, 1};
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.add(std::move(model));
    scene.static_area_model_info[0] = {.kind = chest.type, .object = chest};
    const auto* instance = scene.static_model_instance(0);
    ASSERT_TRUE(instance);
    using State = viewer::AreaDoorAnimationState;
    using Phase = viewer::AreaDoorAnimationPhase;
    const auto apply = [&](State state, Phase phase) {
        const viewer::AreaDoorAnimationInput input{chest, state, phase};
        return viewer::update_area_door_animations(scene, {&input, 1});
    };
    EXPECT_EQ(apply(State::open2, Phase::transition).rejected_input_count, 1u);
    ASSERT_EQ(apply(State::open1, Phase::transition).changed_model_count, 1u);
    viewer::advance_render_model_animation_times(scene, 0.25f);
    EXPECT_EQ(apply(State::open1, Phase::hold).playing_transition_count, 1u);
    ASSERT_EQ(apply(State::closed, Phase::transition).changed_model_count, 1u);
    EXPECT_FLOAT_EQ(instance->animation.time, 1.5f);
    viewer::advance_render_model_animation_times(scene, 0.6f);
    EXPECT_EQ(apply(State::closed, Phase::hold).frozen_transition_count, 1u);
    EXPECT_FLOAT_EQ(instance->animation.time, 2.f);
    EXPECT_FLOAT_EQ(instance->animation.playback_rate, 0.f);
}

TEST(PreviewModelAnimation, DoorMissingHoldFreezesCompletedTransition)
{
    namespace viewer = nw::render::viewer;

    auto model = make_two_clip_render_model("door_without_hold");
    model->animations[0].name = "opening1";
    model->animations[1].name = "unrelated";
    constexpr nw::ObjectHandle door{
        .id = nw::ObjectID{12},
        .type = nw::ObjectType::door,
        .version = 1,
    };
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.add(std::move(model));
    scene.static_area_model_info[0] = {
        .kind = nw::ObjectType::door,
        .object = door,
    };

    const std::array transition{viewer::AreaDoorAnimationInput{
        .owner = door,
        .state = viewer::AreaDoorAnimationState::open1,
        .phase = viewer::AreaDoorAnimationPhase::transition,
    }};
    ASSERT_EQ(viewer::update_area_door_animations(scene, transition)
                  .changed_model_count,
        1u);
    viewer::advance_render_model_animation_times(scene, 2.0f);

    auto hold = transition;
    hold[0].phase = viewer::AreaDoorAnimationPhase::hold;
    const auto stats = viewer::update_area_door_animations(scene, hold);
    EXPECT_EQ(stats.frozen_transition_count, 1u);
    const auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_EQ(instance->animation.clip, 0u);
    EXPECT_FLOAT_EQ(instance->animation.time, 1.0f);
    EXPECT_FLOAT_EQ(instance->animation.playback_rate, 0.0f);
    EXPECT_FALSE(instance->animation.looping);
}

TEST(PreviewModelAnimation, DoorAnimationSwitchesParticlePayloadAndRestoresState)
{
    namespace viewer = nw::render::viewer;

    auto door_model = make_two_clip_render_model("particle_door");
    door_model->animations[0].name = "closed";
    door_model->animations[1].name = "opening1";
    auto opened = door_model->animations[1];
    opened.name = "opened1";
    door_model->animations.push_back(std::move(opened));
    add_animation_particle_effect(*door_model, "closed", "closed_fx");
    add_animation_particle_effect(*door_model, "opening1", "opening_fx");
    add_animation_particle_effect(*door_model, "opened1", "opened_fx");

    auto unrelated = make_static_socket_render_model(
        "unrelated_particle_owner", glm::vec3{}, "root");
    unrelated->particle_systems.push_back(nw::render::ModelAssetParticleSystem{
        .name = "unrelated_fx",
        .effect = make_named_particle_effect("unrelated_fx"),
    });

    constexpr nw::ObjectHandle door{
        .id = nw::ObjectID{14},
        .type = nw::ObjectType::door,
        .version = 1,
    };
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.add(std::move(door_model));
    scene.add(std::move(unrelated));
    scene.static_area_model_info[0] = {
        .kind = nw::ObjectType::door,
        .object = door,
    };
    ASSERT_TRUE(scene_has_particle_effect(scene, "closed_fx"));
    ASSERT_TRUE(scene_has_particle_effect(scene, "unrelated_fx"));
    scene.particles[0].animation_time = 0.375f;

    const std::array closed{viewer::AreaDoorAnimationInput{
        .owner = door,
        .state = viewer::AreaDoorAnimationState::closed,
        .phase = viewer::AreaDoorAnimationPhase::hold,
    }};
    viewer::AreaDoorAnimationLease lease;
    ASSERT_EQ(viewer::begin_area_door_animation_lease(scene, closed, lease)
                  .rejected_input_count,
        0u);
    ASSERT_TRUE(lease.active);
    EXPECT_TRUE(scene_has_particle_effect(scene, "closed_fx"));
    EXPECT_TRUE(scene_has_particle_effect(scene, "unrelated_fx"));

    const std::array opening{viewer::AreaDoorAnimationInput{
        .owner = door,
        .state = viewer::AreaDoorAnimationState::open1,
        .phase = viewer::AreaDoorAnimationPhase::transition,
    }};
    ASSERT_EQ(viewer::update_area_door_animations(scene, opening)
                  .changed_model_count,
        1u);
    EXPECT_FALSE(scene_has_particle_effect(scene, "closed_fx"));
    EXPECT_TRUE(scene_has_particle_effect(scene, "opening_fx"));
    EXPECT_TRUE(scene_has_particle_effect(scene, "unrelated_fx"));

    viewer::advance_render_model_animation_times(scene, 2.0f);
    auto opened_inputs = opening;
    opened_inputs[0].phase = viewer::AreaDoorAnimationPhase::hold;
    ASSERT_EQ(viewer::update_area_door_animations(scene, opened_inputs)
                  .changed_model_count,
        1u);
    EXPECT_FALSE(scene_has_particle_effect(scene, "opening_fx"));
    EXPECT_TRUE(scene_has_particle_effect(scene, "opened_fx"));
    EXPECT_TRUE(scene_has_particle_effect(scene, "unrelated_fx"));

    ASSERT_TRUE(viewer::restore_area_door_animation_lease(scene, lease));
    ASSERT_FALSE(lease.active);
    ASSERT_EQ(scene.particles.size(), 2u);
    EXPECT_EQ(scene.particles[0].definition->import.effect.name, "closed_fx");
    EXPECT_FLOAT_EQ(scene.particles[0].animation_time, 0.375f);
    EXPECT_EQ(scene.particles[1].definition->import.effect.name, "unrelated_fx");
}

TEST(PreviewModelAnimation, DoorZeroDurationHoldSamplesAuthoredPose)
{
    namespace viewer = nw::render::viewer;

    auto model = make_two_clip_render_model("zero_duration_door_hold");
    model->animations[0].name = "opening1";
    auto& hold = model->animations[1];
    hold.name = "opened1";
    hold.duration = 0.0f;
    hold.tracks[0].translations = {
        {.time = 0.0f, .value = glm::vec3{3.0f, 0.0f, 0.0f}},
    };
    constexpr nw::ObjectHandle door{
        .id = nw::ObjectID{13},
        .type = nw::ObjectType::door,
        .version = 1,
    };
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.add(std::move(model));
    scene.static_area_model_info[0] = {
        .kind = nw::ObjectType::door,
        .object = door,
    };
    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->animation.enabled = false;

    const std::array input{viewer::AreaDoorAnimationInput{
        .owner = door,
        .state = viewer::AreaDoorAnimationState::open1,
        .phase = viewer::AreaDoorAnimationPhase::hold,
    }};
    const auto update = viewer::update_area_door_animations(scene, input);
    ASSERT_EQ(update.changed_model_count, 1u)
        << "matched=" << update.matched_model_count
        << " missing=" << update.missing_clip_count
        << " rejected=" << update.rejected_input_count;

    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    const auto stats = viewer::sample_render_model_animations(samples, scene);
    EXPECT_EQ(stats.sampled_count, 1u);
    ASSERT_EQ(instance->animation.pose.local.size(), 1u);
    EXPECT_FLOAT_EQ(instance->animation.pose.local[0].translation.x, 3.0f);

    viewer::advance_render_model_animation_times(scene, 1.0f);
    EXPECT_EQ(viewer::sample_render_model_animations(samples, scene).reused_count, 1u);
    EXPECT_FALSE(samples[0].updated);
    instance->root_transform = glm::translate(glm::mat4{1.0f}, glm::vec3{10.0f, 0.0f, 0.0f});
    EXPECT_EQ(viewer::sample_render_model_animations(samples, scene).reused_count, 0u);
    EXPECT_FLOAT_EQ(instance->attachment_node_world_transforms[0][3].x, 13.0f);
    const auto held_nodes = instance->attachment_node_world_transforms;
    const auto held_skin = instance->animation.skin_matrices;

    auto transition = input;
    transition[0].phase = viewer::AreaDoorAnimationPhase::transition;
    viewer::AreaDoorAnimationLease lease;
    ASSERT_EQ(viewer::begin_area_door_animation_lease(scene, transition, lease).changed_model_count, 1u);
    EXPECT_EQ(viewer::sample_render_model_animations(samples, scene).reused_count, 0u);
    EXPECT_NE(instance->attachment_node_world_transforms, held_nodes);
    ASSERT_TRUE(viewer::restore_area_door_animation_lease(scene, lease));
    EXPECT_FALSE(instance->animation.published_inputs.valid);
    EXPECT_EQ(instance->attachment_node_world_transforms, held_nodes);
    EXPECT_EQ(viewer::sample_render_model_animations(samples, scene).reused_count, 0u);
    EXPECT_EQ(instance->attachment_node_world_transforms, held_nodes);
    EXPECT_EQ(instance->animation.skin_matrices, held_skin);
    EXPECT_EQ(viewer::sample_render_model_animations(samples, scene).reused_count, 1u);
}

TEST(PreviewModelAnimation, DefaultRenderModelAnimationFallsBackToFirstClip)
{
    namespace viewer = nw::render::viewer;
    using namespace std::string_view_literals;

    viewer::PreviewScene scene;
    scene.add(make_two_clip_render_model("static"));

    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    instance->animation = {};

    constexpr std::array no_matches{"missing"sv, ""sv};
    EXPECT_TRUE(viewer::set_default_render_model_animation_clip(scene, no_matches, 0.75f));

    EXPECT_TRUE(instance->animation.enabled);
    EXPECT_TRUE(instance->animation.backend);
    EXPECT_EQ(instance->animation.clip, 0u);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.75f);
}

TEST(PreviewModelAnimation, PrimeSceneHoldAnimationSelectsHoldClipPerAreaModel)
{
    namespace viewer = nw::render::viewer;
    using namespace std::string_view_literals;

    auto cpause_model = make_two_clip_render_model("cpause");
    cpause_model->animations[0].name = "walk";
    cpause_model->animations[1].name = "cpause1";
    auto pause_model = make_two_clip_render_model("pause");
    pause_model->animations[0].name = "walk";
    pause_model->animations[1].name = "pause1";

    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.add(std::move(cpause_model));
    scene.add(std::move(pause_model));

    ASSERT_TRUE(viewer::prime_scene_hold_animation(scene));
    const auto* cpause_instance = scene.static_model_instance(0);
    const auto* pause_instance = scene.static_model_instance(1);
    ASSERT_NE(cpause_instance, nullptr);
    ASSERT_NE(pause_instance, nullptr);
    EXPECT_EQ(cpause_instance->animation.clip, 1u);
    EXPECT_EQ(pause_instance->animation.clip, 1u);
    EXPECT_FLOAT_EQ(cpause_instance->animation.time, 0.033f);
    EXPECT_FLOAT_EQ(pause_instance->animation.time, 0.033f);
}

TEST(PreviewModelAnimation, ExplicitHoldAnimationDoesNotFallbackToAnotherClip)
{
    namespace viewer = nw::render::viewer;

    auto model = make_two_clip_render_model("explicit_hold");
    model->animations[0].name = "pause1";
    model->animations[1].name = "walk";

    viewer::PreviewScene scene;
    scene.hold_animation = "default";
    scene.add(std::move(model));

    ASSERT_FALSE(viewer::prime_scene_hold_animation(scene));
    const auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_FALSE(instance->animation.enabled);
    EXPECT_FALSE(instance->animation.backend);
}

TEST(PreviewModelAnimation, ExplicitHoldAnimationSelectsTheNamedClip)
{
    namespace viewer = nw::render::viewer;

    auto model = make_two_clip_render_model("explicit_hold");
    model->animations[0].name = "default";
    model->animations[1].name = "walk";

    viewer::PreviewScene scene;
    scene.hold_animation = "default";
    scene.add(std::move(model));

    ASSERT_TRUE(viewer::prime_scene_hold_animation(scene));
    const auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_TRUE(instance->animation.enabled);
    EXPECT_EQ(instance->animation.clip, 0u);
}

TEST(PreviewModelAnimation, SampleCollectionSkipsInvalidSceneOwnedHandles)
{
    namespace viewer = nw::render::viewer;

    viewer::PreviewScene stale_scene;
    stale_scene.add(make_two_clip_render_model("stale"));
    ASSERT_EQ(stale_scene.static_model_instance_handles.size(), 1u);
    stale_scene.model_instances.destroy(stale_scene.static_model_instance_handles[0]);

    std::vector<nw::render::ModelInstanceAnimationSample> samples;
    viewer::collect_render_model_animation_samples(samples, stale_scene);
    EXPECT_TRUE(samples.empty());
    EXPECT_EQ(stale_scene.static_model_instance(0), nullptr);

    viewer::PreviewScene mismatch_scene;
    mismatch_scene.add(make_two_clip_render_model("mismatch"));
    ASSERT_EQ(mismatch_scene.static_model_instance_handles.size(), 1u);
    auto* instance = mismatch_scene.model_instances.get(mismatch_scene.static_model_instance_handles[0]);
    ASSERT_NE(instance, nullptr);
    instance->render_model_index = 99;

    viewer::collect_render_model_animation_samples(samples, mismatch_scene);
    EXPECT_TRUE(samples.empty());
    EXPECT_EQ(mismatch_scene.static_model_instance(0), nullptr);
}

TEST(PreviewModelAnimation, GrabUsesSimulationTimeAndRestoresLocomotion)
{
    namespace viewer = nw::render::viewer;
    auto model = make_two_clip_render_model("pickup");
    model->animations[0].name = "getlow";
    model->animations[0].duration = 0.5f;
    model->animations[1].name = "walk";
    const nw::ObjectHandle owner{.id = nw::ObjectID{1}, .type = nw::ObjectType::creature, .version = 1};
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.add(std::move(model));
    scene.static_area_model_info[0] = {.kind = nw::ObjectType::creature, .object = owner};
    std::array inputs{viewer::AreaCreatureAnimationInput{.owner = owner,
        .locomotion = viewer::AreaCreatureLocomotion::walking_forward,
        .action_time = 0.25f,
        .action = viewer::AreaCreatureActionAnimation::pickup}};
    ASSERT_EQ(viewer::update_area_creature_animations(scene, inputs).changed_model_count, 1u);
    auto* instance = scene.static_model_instance(0);
    ASSERT_NE(instance, nullptr);
    EXPECT_EQ(instance->animation.clip, 0u);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.25f);
    EXPECT_FALSE(instance->animation.looping);
    viewer::advance_render_model_animation_times(scene, 5.0f);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.25f);
    EXPECT_EQ(viewer::update_area_creature_animations(scene, inputs).changed_model_count, 0u);
    inputs[0].action_time = 10.0f;
    viewer::update_area_creature_animations(scene, inputs);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.5f);
    inputs[0].action = viewer::AreaCreatureActionAnimation::none;
    viewer::update_area_creature_animations(scene, inputs);
    EXPECT_EQ(instance->animation.clip, 1u);
    EXPECT_FLOAT_EQ(instance->animation.playback_rate, 1.0f);
    EXPECT_FLOAT_EQ(instance->animation.time, 0.0f);
    EXPECT_TRUE(instance->animation.looping);
    inputs[0].action_time = -1.0f;
    EXPECT_EQ(viewer::update_area_creature_animations(scene, inputs).rejected_input_count, 1u);
    EXPECT_EQ(instance->animation.clip, 1u);
}

TEST(PreviewModelAnimation, CombatClipsSampleConfirmedActionTimeAndRestoreIdle)
{
    namespace viewer = nw::render::viewer;
    using Action = viewer::AreaCreatureActionAnimation;
    const nw::ObjectHandle owner{.id = nw::ObjectID{1}, .type = nw::ObjectType::creature, .version = 1};
    for (const auto& [action, name] : {std::pair{Action::swing, "nwslashr"}, {Action::swing, "ca1slashr"},
             {Action::dodge, "cdodgelr"}, {Action::flinch, "damages"}}) {
        viewer::PreviewScene scene;
        scene.is_area = true;
        auto model = make_two_clip_render_model("combat");
        model->animations[0].name = name;
        model->animations[0].duration = 0.5f;
        model->animations[1].name = "cpause1";
        scene.add(std::move(model));
        scene.static_area_model_info[0] = {.kind = nw::ObjectType::creature, .object = owner};
        std::array inputs{viewer::AreaCreatureAnimationInput{.owner = owner, .action_time = 0.2f, .action = action}};
        ASSERT_EQ(viewer::update_area_creature_animations(scene, inputs).missing_clip_count, 0u);
        auto* instance = scene.static_model_instance(0);
        ASSERT_NE(instance, nullptr);
        EXPECT_EQ(instance->animation.clip, 0u);
        EXPECT_FLOAT_EQ(instance->animation.time, 0.2f);
        EXPECT_FALSE(instance->animation.looping);
        inputs[0].action = Action::none;
        viewer::update_area_creature_animations(scene, inputs);
        EXPECT_EQ(instance->animation.clip, 1u);
        EXPECT_TRUE(instance->animation.looping);
    }
}

TEST(PreviewModelAnimation, SpellGestureSurvivesBothBlendsAndFallsBackForMissingClips)
{
    namespace viewer = nw::render::viewer;
    using Action = viewer::AreaCreatureActionAnimation;
    const nw::ObjectHandle owner{.id = nw::ObjectID{1}, .type = nw::ObjectType::creature};
    viewer::PreviewScene scene;
    scene.is_area = true;
    auto model = make_two_clip_render_model("caster");
    model->animations[0].name = "conjure1";
    model->animations[1].name = "castout";
    for (const auto name : {"conjure2", "castup", "pause1"}) {
        auto clip = model->animations[0];
        clip.name = name;
        model->animations.push_back(std::move(clip));
    }
    scene.add(std::move(model));
    scene.static_area_model_info[0] = {.kind = nw::ObjectType::creature, .object = owner};
    auto& recipe = scene.cast_recipes[100];
    recipe.conjure_fraction = 0.6f;
    recipe.conjure_clip = "conjure2";
    recipe.cast_clip = "castup";
    viewer::AreaCreatureAnimationInput input{.owner = owner, .action_time = 0.1f, .action = Action::conjure, .action_duration = 1.f, .cast_key = 100};
    const auto& animation = scene.static_model_instance(0)->animation;
    const auto apply = [&] {
        EXPECT_EQ(viewer::update_area_creature_animations(scene, {&input, 1}).missing_clip_count, 0u);
        return animation.clip;
    };
    EXPECT_EQ(apply(), 2u);
    input.action = Action::cast;
    EXPECT_EQ(apply(), 3u);
    EXPECT_EQ(animation.overlay.clip, 2u);
    recipe.conjure_fraction = 0.f;
    EXPECT_EQ(apply(), 3u);
    EXPECT_EQ(animation.overlay.clip, UINT32_MAX);
    input = {.owner = owner};
    scene.casts.push_back({owner, 100, 1.f, 1.f, true, 0.f});
    EXPECT_EQ(apply(), 4u);
    EXPECT_EQ(animation.overlay.clip, 3u);
    recipe.cast_clip = "unavailable";
    EXPECT_EQ(apply(), 4u);
    EXPECT_EQ(animation.overlay.clip, 1u);
}

TEST(PreviewModelAnimation, MainHandAndDeathUseProfileClipsAndRetainTheLastPose)
{
    namespace viewer = nw::render::viewer;
    using Action = viewer::AreaCreatureActionAnimation;
    using Loc = viewer::AreaCreatureLocomotion;
    const nw::ObjectHandle owner{.id = nw::ObjectID{1}, .type = nw::ObjectType::creature, .version = 1};
    viewer::PreviewScene scene;
    scene.is_area = true;
    auto model = make_two_clip_render_model("combat");
    model->animations[0].name = "nwslashr";
    model->animations[1].name = "1hslashr";
    for (const auto name : {"1hreadyr", "nwreadyr", "kdbckdie", "deadbck", "pause1"}) {
        auto clip = model->animations[0];
        clip.name = name;
        model->animations.push_back(std::move(clip));
    }
    scene.add(std::move(model));
    auto& info = scene.static_area_model_info[0];
    info = {.kind = nw::ObjectType::creature, .object = owner, .main_hand_occupied = true};
    auto& state = scene.static_model_instance(0)->animation;
    viewer::AreaCreatureAnimationInput input{.owner = owner, .action_time = 0.5f, .action = Action::swing, .combat_ready = true};
    const auto apply = [&] {
        EXPECT_EQ(viewer::update_area_creature_animations(scene, {&input, 1}).missing_clip_count, 0u);
        return state.clip;
    };
    EXPECT_EQ(apply(), 1u);
    input.action = Action::none;
    EXPECT_EQ(apply(), 2u);
    EXPECT_TRUE(state.looping);
    viewer::advance_render_model_animation_times(scene, 0.25f);
    EXPECT_EQ(apply(), 2u);
    EXPECT_FLOAT_EQ(state.time, 0.25f);
    input.alternate_guard = true;
    EXPECT_EQ(apply(), 2u); // No alternate stance on this rig.
    EXPECT_FLOAT_EQ(state.time, 0.25f);
    info.main_hand_occupied = false;
    EXPECT_EQ(apply(), 3u);
    input.action = Action::swing;
    EXPECT_EQ(apply(), 0u);
    input.action = Action::fall;
    input.locomotion = Loc::dead;
    EXPECT_EQ(apply(), 4u);
    EXPECT_FLOAT_EQ(state.time, 0.5f);
    EXPECT_FALSE(state.looping);
    input.action = Action::none;
    EXPECT_EQ(apply(), 5u);
    viewer::advance_render_model_animation_times(scene, 6.0f);
    EXPECT_EQ(apply(), 5u);
    EXPECT_FLOAT_EQ(state.time, 0.0f);
    EXPECT_FALSE(state.looping);
    input.locomotion = Loc::idle;
    input.combat_ready = false;
    EXPECT_EQ(apply(), 6u);
    EXPECT_TRUE(state.looping);
}

TEST(PreviewModelAnimation, CorpseWithoutHoldUsesTheFinalFallFrame)
{
    namespace viewer = nw::render::viewer;
    const nw::ObjectHandle owner{.id = nw::ObjectID{1}, .type = nw::ObjectType::creature, .version = 1};
    viewer::PreviewScene scene;
    scene.is_area = true;
    auto model = make_two_clip_render_model("without_hold");
    model->animations[0].name = "pause1";
    model->animations[1].name = "ckdbckdie";
    model->animations[1].duration = 0.75f;
    scene.add(std::move(model));
    scene.static_area_model_info[0] = {.kind = nw::ObjectType::creature, .object = owner};
    const viewer::AreaCreatureAnimationInput input{.owner = owner, .locomotion = viewer::AreaCreatureLocomotion::dead};
    EXPECT_EQ(viewer::update_area_creature_animations(scene, {&input, 1}).missing_clip_count, 0u);
    const auto& state = scene.static_model_instance(0)->animation;
    EXPECT_EQ(state.clip, 1u);
    EXPECT_FLOAT_EQ(state.time, 0.75f);
    EXPECT_FALSE(state.looping);
    EXPECT_EQ(viewer::update_area_creature_animations(scene, {&input, 1}).changed_model_count, 0u);
}

TEST(PreviewModelAnimation, MissingActionClipsPreserveTheirFallbackPolicy)
{
    namespace viewer = nw::render::viewer;
    auto model = make_two_clip_render_model("no_pickup");
    model->animations[0].name = "walk";
    model->animations[1].name = "pause1";
    const nw::ObjectHandle owner{.id = nw::ObjectID{1}, .type = nw::ObjectType::creature, .version = 1};
    viewer::PreviewScene scene;
    scene.is_area = true;
    scene.add(std::move(model));
    scene.static_area_model_info[0] = {.kind = nw::ObjectType::creature, .object = owner};
    for (const auto action : {viewer::AreaCreatureActionAnimation::pickup,
             viewer::AreaCreatureActionAnimation::draw_right, viewer::AreaCreatureActionAnimation::draw_left,
             viewer::AreaCreatureActionAnimation::drink, viewer::AreaCreatureActionAnimation::swing, viewer::AreaCreatureActionAnimation::dodge,
             viewer::AreaCreatureActionAnimation::flinch}) {
        const std::array inputs{viewer::AreaCreatureAnimationInput{.owner = owner,
            .locomotion = viewer::AreaCreatureLocomotion::walking_forward,
            .action = action}};
        const auto result = viewer::update_area_creature_animations(scene, inputs);
        EXPECT_EQ(result.missing_clip_count, 1u);
        EXPECT_EQ(scene.static_model_instance(0)->animation.clip,
            action == viewer::AreaCreatureActionAnimation::pickup ? 1u : 0u);
    }
}

TEST(PreviewModelAnimation, ItemOverlaysKeepBaseAnimationTime)
{
    namespace viewer = nw::render::viewer;
    using Action = viewer::AreaCreatureActionAnimation;
    using Loc = viewer::AreaCreatureLocomotion;
    for (const auto& [action, name] : {std::pair{Action::draw_right, "drwright"}, {Action::draw_left, "drwleft"}, {Action::drink, "drink"}}) {
        auto model = make_two_clip_render_model("equipment");
        model->animations[0].name = name;
        model->animations[0].duration = 0.666667f;
        model->animations[1].name = "walk";
        const nw::ObjectHandle owner{.id = nw::ObjectID{1}, .type = nw::ObjectType::creature, .version = 1};
        viewer::PreviewScene scene;
        scene.is_area = true;
        scene.add(std::move(model));
        scene.static_area_model_info[0] = {.kind = nw::ObjectType::creature, .object = owner};
        std::array inputs{viewer::AreaCreatureAnimationInput{.owner = owner, .locomotion = Loc::walking_forward, .action_time = 0.3f}};
        ASSERT_EQ(viewer::update_area_creature_animations(scene, inputs).changed_model_count, 1u);
        viewer::advance_render_model_animation_times(scene, 0.25f);
        inputs[0].action = action;
        ASSERT_EQ(viewer::update_area_creature_animations(scene, inputs).changed_model_count, 1u);
        auto* instance = scene.static_model_instance(0);
        ASSERT_NE(instance, nullptr);
        EXPECT_EQ(instance->animation.clip, 1u);
        EXPECT_EQ(instance->animation.overlay.clip, 0u);
        EXPECT_FLOAT_EQ(instance->animation.overlay.time, 0.3f);
        EXPECT_TRUE(instance->animation.looping);
        EXPECT_FLOAT_EQ(instance->animation.time, 0.25f);
        viewer::advance_render_model_animation_times(scene, 4.75f);
        EXPECT_FLOAT_EQ(instance->animation.time, 5.0f);
        EXPECT_FLOAT_EQ(instance->animation.overlay.time, 0.3f);
        inputs[0].action_time = 0.1f;
        viewer::update_area_creature_animations(scene, inputs);
        EXPECT_FLOAT_EQ(instance->animation.overlay.time, 0.1f);
        EXPECT_FLOAT_EQ(instance->animation.time, 5.0f);
        inputs[0].action = viewer::AreaCreatureActionAnimation::none;
        viewer::update_area_creature_animations(scene, inputs);
        EXPECT_EQ(instance->animation.clip, 1u);
        EXPECT_EQ(instance->animation.overlay.clip, UINT32_MAX);
        EXPECT_FLOAT_EQ(instance->animation.time, 5.0f);
        EXPECT_TRUE(instance->animation.looping);
        inputs[0].action = static_cast<viewer::AreaCreatureActionAnimation>(255);
        EXPECT_EQ(viewer::update_area_creature_animations(scene, inputs).rejected_input_count, 1u);
    }
}

TEST(PreviewModelAnimation, AnimationRootMasksKeyedSiblingsOnlyDuringOverlay)
{
    using namespace nw::render;
    // Storage order differs from hierarchy order, including a child before its parent.
    RenderModel model;
    auto& rig = model.skeletons.emplace_back();
    rig.joints = {{.name = "Root"}, {.name = "Hand", .parent = 3},
        {.name = "Leg", .parent = 0}, {.name = "Torso", .parent = 0}};
    build_eval_order(rig);
    nw::model::Animation source{"partial"};
    source.anim_root = "tOrSo";
    source.length = 1.0f;
    auto& clip = model.animations.emplace_back(nwn::build_nwn_clip(source, rig, 0, 1.0f));
    for (auto& track : clip.tracks) {
        track.translations.push_back({0.0f, glm::vec3{1.0f}});
    }
    for (const auto kind : {AnimationBackendKind::custom, AnimationBackendKind::ozz}) {
        auto backend = make_render_model_animation_backend(model, kind);
        ASSERT_TRUE(backend);
        Pose pose;
        pose.local.resize(rig.joints.size());
        ASSERT_TRUE(backend->sample(0, 0, pose, false, AnimationSampleMode::overlay));
        EXPECT_EQ(pose.local[0].translation, glm::vec3{0.0f});
        EXPECT_EQ(pose.local[1].translation, glm::vec3{1.0f});
        EXPECT_EQ(pose.local[2].translation, glm::vec3{0.0f});
        EXPECT_EQ(pose.local[3].translation, glm::vec3{1.0f});
        ASSERT_TRUE(backend->sample(0, 0, pose, false));
        for (const auto& joint : pose.local) {
            EXPECT_EQ(joint.translation, glm::vec3{1.0f});
        }
    }
    for (const auto root : {"", "missing"}) {
        source.anim_root = root;
        const auto imported = nwn::build_nwn_clip(source, rig, 0, 1.0f);
        for (const auto& track : imported.tracks) {
            EXPECT_EQ(track.overlay_enabled, source.anim_root.empty());
        }
    }
}

TEST(PreviewModelAnimation, NwnItemOverlaysPreserveUnkeyedBaseChannels)
{
    using namespace nw::render;
    nw::model::Mdl mdl{std::filesystem::path{resolve_test_data_path("test_data/user/development/a_ba.mdl")}};
    ASSERT_TRUE(mdl.valid());
    std::vector<int32_t> source_nodes;
    RenderModel model;
    model.skeletons.push_back(nwn::build_nwn_skeleton(mdl, source_nodes));
    for (const auto name : {"pause1", "walk", "drwright", "drwleft", "drink"}) {
        const auto* clip = mdl.model.find_animation(name);
        ASSERT_NE(clip, nullptr);
        model.animations.push_back(nwn::build_nwn_clip(*clip, model.skeletons[0], 0, 1.0f));
    }
    for (const auto backend : {AnimationBackendKind::custom, AnimationBackendKind::ozz}) {
        ModelInstance instance;
        instance.animation.enabled = true;
        instance.animation.backend = make_render_model_animation_backend(model, backend);
        ASSERT_TRUE(instance.animation.backend);
        for (uint32_t base = 0; base < 2; ++base) {
            for (uint32_t overlay = 2; overlay < model.animations.size(); ++overlay) {
                for (const float time : {0.1f, 0.3f, 0.6f}) {
                    SCOPED_TRACE(::testing::Message() << base << '/' << overlay << '/' << time);
                    instance.animation.clip = base;
                    instance.animation.time = time + 0.17f;
                    instance.animation.overlay = {overlay, time};
                    Pose base_pose, action_pose;
                    ASSERT_TRUE(instance.animation.backend->sample(base, instance.animation.time, base_pose));
                    ASSERT_TRUE(instance.animation.backend->sample(overlay, time, action_pose, false));
                    ASSERT_TRUE(sample_model_instance_animation(instance, model));
                    size_t unkeyed_joints = 0;
                    size_t keyed_rotations = 0;
                    for (size_t joint = 0; joint < model.skeletons[0].joints.size(); ++joint) {
                        const auto& track = model.animations[overlay].tracks[joint];
                        const auto& actual = instance.animation.pose.local[joint];
                        const auto& lower = base_pose.local[joint];
                        const auto& upper = action_pose.local[joint];
                        EXPECT_EQ(actual.translation, track.translations.empty() ? lower.translation : upper.translation);
                        EXPECT_EQ(actual.rotation, track.rotations.empty() ? lower.rotation : upper.rotation);
                        EXPECT_EQ(actual.scale, track.scales.empty() ? lower.scale : upper.scale);
                        keyed_rotations += !track.rotations.empty();
                        unkeyed_joints += track.translations.empty() && track.rotations.empty() && track.scales.empty();
                    }
                    EXPECT_GT(unkeyed_joints, 0u);
                    EXPECT_GT(keyed_rotations, 0u);
                }
            }
        }
    }
}
