#include "model_renderer.hpp"

#include <nw/objects/Liquid.hpp>
#include <nw/render/liquid_color.hpp>
#include <nw/render/model_gpu_backend.hpp>
#include <nw/render/model_pipeline_desc.hpp>

#include <glm/gtc/matrix_inverse.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace nw::render {

namespace {

enum class RenderModelSkinMatrixSource : uint8_t {
    none,
    source_matrices,
    table_matrices,
    bind_pose_fallback,
    missing_table,
    invalid_table_index,
    invalid_table_range,
};

struct RenderModelSkinMatrices {
    std::span<const glm::mat4> matrices{};
    RenderModelSkinMatrixSource source = RenderModelSkinMatrixSource::none;
    bool available = false;
};

void add_saturating(uint32_t& target, size_t value) noexcept
{
    const uint64_t total = static_cast<uint64_t>(target) + static_cast<uint64_t>(value);
    target = total > std::numeric_limits<uint32_t>::max()
        ? std::numeric_limits<uint32_t>::max()
        : static_cast<uint32_t>(total);
}

void add_saturating(uint32_t& target, uint32_t value) noexcept
{
    add_saturating(target, static_cast<size_t>(value));
}

bool is_translucent_material(MaterialMode mode) noexcept
{
    return mode == MaterialMode::transparent || mode == MaterialMode::water;
}

RenderModelSkinMatrices source_skin_matrices_for_primitive(
    const ModelInstance* instance,
    uint32_t skin_index) noexcept
{
    if (!instance || skin_index >= instance->animation.skin_matrices.size()) {
        return {};
    }

    const auto& matrices = instance->animation.skin_matrices[skin_index];
    return RenderModelSkinMatrices{
        .matrices = std::span<const glm::mat4>{matrices.data(), matrices.size()},
        .source = RenderModelSkinMatrixSource::source_matrices,
        .available = true,
    };
}

RenderModelSkinMatrices prepared_surface_skin_matrices(
    const PreparedRenderModelSkinTable* skin_table,
    const PreparedModelSurfaceDraw& surface) noexcept
{
    if (!surface.skinned) {
        return {};
    }
    if (!skin_table) {
        return RenderModelSkinMatrices{.source = RenderModelSkinMatrixSource::missing_table};
    }
    if (surface.skin_table_index == kInvalidPreparedModelDrawIndex) {
        return RenderModelSkinMatrices{.source = RenderModelSkinMatrixSource::bind_pose_fallback};
    }
    if (surface.skin_table_index >= skin_table->ranges.size()) {
        return RenderModelSkinMatrices{.source = RenderModelSkinMatrixSource::invalid_table_index};
    }

    const auto& range = skin_table->ranges[surface.skin_table_index];
    if (range.source_skin_index != surface.skin_index
        || range.matrix_begin > skin_table->matrices.size()
        || range.matrix_count > skin_table->matrices.size() - range.matrix_begin) {
        return RenderModelSkinMatrices{.source = RenderModelSkinMatrixSource::invalid_table_range};
    }

    const auto* matrices = range.matrix_count == 0
        ? nullptr
        : skin_table->matrices.data() + range.matrix_begin;
    return RenderModelSkinMatrices{
        .matrices = std::span<const glm::mat4>{matrices, range.matrix_count},
        .source = RenderModelSkinMatrixSource::table_matrices,
        .available = true,
    };
}

const Material* prepared_surface_material(
    const RenderModel& model,
    const Primitive& primitive,
    const PreparedModelSurfaceDraw& surface,
    const ModelMaterialOverrideStore* material_overrides) noexcept
{
    if (surface.material_override.valid()) {
        if (!material_overrides) {
            return nullptr;
        }
        const auto* override = material_overrides->get(surface.material_override);
        return override ? &override->material : nullptr;
    }
    return primitive.material < model.materials.size() ? &model.materials[primitive.material] : nullptr;
}

bool prepared_shadow_surface_matches_model(
    const RenderModel& model,
    const PreparedModelSurfaceDraw& surface,
    const ModelMaterialOverrideStore* material_overrides) noexcept
{
    if (!surface.casts_shadow
        || surface.instance_source_index == kInvalidPreparedModelDrawIndex
        || surface.source_draw_index >= model.primitives.size()) {
        return false;
    }

    const auto& primitive = model.primitives[surface.source_draw_index];
    if (primitive.material >= model.materials.size()
        || surface.material_index != primitive.material
        || surface.skin_index != primitive.skin
        || surface.skinned != primitive.skinned) {
        return false;
    }

    const auto* material = prepared_surface_material(model, primitive, surface, material_overrides);
    return material
        && primitive.casts_shadow
        && prepared_model_surface_casts_shadow(surface.material_mode)
        && surface.material_mode == material->alpha_mode
        && surface.material_uses_fallback == material->material_uses_fallback
        && surface.material_payload == prepared_render_model_material_payload_kind(*material);
}

void add_prepared_render_model_skin_binding_stats(
    PreparedRenderModelSkinBindingStats& stats,
    RenderModelSkinMatrixSource source) noexcept
{
    switch (source) {
    case RenderModelSkinMatrixSource::none:
    case RenderModelSkinMatrixSource::source_matrices:
        break;
    case RenderModelSkinMatrixSource::table_matrices:
        add_saturating(stats.skinned_surface_count, 1u);
        add_saturating(stats.table_bound_surface_count, 1u);
        break;
    case RenderModelSkinMatrixSource::bind_pose_fallback:
        add_saturating(stats.skinned_surface_count, 1u);
        add_saturating(stats.bind_pose_fallback_surface_count, 1u);
        break;
    case RenderModelSkinMatrixSource::missing_table:
        add_saturating(stats.skinned_surface_count, 1u);
        add_saturating(stats.missing_table_surface_count, 1u);
        break;
    case RenderModelSkinMatrixSource::invalid_table_index:
        add_saturating(stats.skinned_surface_count, 1u);
        add_saturating(stats.invalid_table_index_surface_count, 1u);
        break;
    case RenderModelSkinMatrixSource::invalid_table_range:
        add_saturating(stats.skinned_surface_count, 1u);
        add_saturating(stats.invalid_table_range_surface_count, 1u);
        break;
    }
}

void apply_render_model_texture_constants(SurfaceConstants& surf, const Material& material) noexcept
{
    surf.plt_enabled = material.plt_enabled ? 1u : 0u;
    surf.plt_colors0 = material.plt_colors0;
    surf.plt_colors1 = material.plt_colors1;
    surf.plt_colors2 = material.plt_colors2;
    surf.uv_distortion = material.uv_distortion;
}

nw::gfx::StorageSpan plt_palette_storage(const ModelRenderContext& render_ctx,
    nw::gfx::StorageSpan fallback) noexcept
{
    if (!render_ctx.gpu || !render_ctx.gpu->plt_palette_buffer().valid()) {
        return fallback;
    }
    return nw::gfx::StorageSpan{render_ctx.gpu->plt_palette_buffer()};
}

void add_prepared_render_model_skin_binding_stats(
    PreparedRenderModelSkinBindingStats& target,
    const PreparedRenderModelSkinBindingStats& source) noexcept
{
    add_saturating(target.skinned_surface_count, source.skinned_surface_count);
    add_saturating(target.table_bound_surface_count, source.table_bound_surface_count);
    add_saturating(target.bind_pose_fallback_surface_count, source.bind_pose_fallback_surface_count);
    add_saturating(target.missing_table_surface_count, source.missing_table_surface_count);
    add_saturating(target.invalid_table_index_surface_count, source.invalid_table_index_surface_count);
    add_saturating(target.invalid_table_range_surface_count, source.invalid_table_range_surface_count);
}

glm::mat4 make_normal_matrix(const glm::mat4& model_matrix)
{
    return glm::mat4(glm::mat3(glm::transpose(glm::inverse(model_matrix))));
}

nw::gfx::Handle<nw::gfx::Pipeline> model_pipeline_for(
    const ModelRenderContext& render_ctx,
    ModelPipelineMeshKind mesh_kind,
    MaterialMode material,
    ModelPipelinePass pass = ModelPipelinePass::color,
    MaterialLightingModel lighting = MaterialLightingModel::pbr,
    nw::gfx::CullMode cull_mode = nw::gfx::CullMode::none)
{
    if (!render_ctx.gpu) {
        return {};
    }
    return render_ctx.gpu->pipeline({
        .mesh = mesh_kind,
        .material = material,
        .pass = pass,
        .lighting = lighting,
        .cull_mode = cull_mode,
    });
}

nw::gfx::CullMode model_view_cull_mode(const RenderContext& ctx)
{
    // Model indices are CCW viewed from their authored front. A positive-height
    // Vulkan viewport needs the camera's Y flip; an unflipped projection or a
    // reflected view reverses which framebuffer winding to reject.
    const float orientation = glm::determinant(glm::mat3{ctx.view})
        * (ctx.projection[0][0] * ctx.projection[1][1]
            - ctx.projection[0][1] * ctx.projection[1][0]);
    if (!std::isfinite(orientation) || orientation == 0.0f) {
        return nw::gfx::CullMode::none;
    }
    return orientation > 0.0f ? nw::gfx::CullMode::front : nw::gfx::CullMode::back;
}

nw::gfx::CullMode model_color_cull_mode(
    const Material& material, ModelTransformWinding winding, nw::gfx::CullMode view_cull_mode)
{
    if (!material.backface_culling || material.double_sided || material.alpha_mode == MaterialMode::water
        || view_cull_mode == nw::gfx::CullMode::none
        || (winding != ModelTransformWinding::regular && winding != ModelTransformWinding::mirrored)) {
        return nw::gfx::CullMode::none;
    }
    const bool reverse = (winding == ModelTransformWinding::mirrored) != (view_cull_mode == nw::gfx::CullMode::front);
    return reverse ? nw::gfx::CullMode::front : nw::gfx::CullMode::back;
}

nw::gfx::CullMode model_silhouette_cull_mode(
    const Material& material, ModelTransformWinding winding, nw::gfx::CullMode view_cull_mode)
{
    // NWN creature materials default to backface_culling = false; force front-face-only
    // culling in the blended silhouette pass so hidden back faces never double-blend.
    if (material.double_sided || material.alpha_mode == MaterialMode::water
        || view_cull_mode == nw::gfx::CullMode::none
        || (winding != ModelTransformWinding::regular && winding != ModelTransformWinding::mirrored)) {
        return nw::gfx::CullMode::none;
    }
    const bool reverse = (winding == ModelTransformWinding::mirrored) != (view_cull_mode == nw::gfx::CullMode::front);
    return reverse ? nw::gfx::CullMode::front : nw::gfx::CullMode::back;
}

ModelPipelinePass model_color_pass(RenderPassSelection pass) noexcept
{
    if (pass == RenderPassSelection::outline) { return ModelPipelinePass::outline; }
    if (pass == RenderPassSelection::silhouette) { return ModelPipelinePass::silhouette; }
    return ModelPipelinePass::color;
}

bool render_model_material_visible_in_pass(MaterialMode mode, RenderPassSelection pass) noexcept
{
    switch (pass) {
    case RenderPassSelection::outline:
        return mode != MaterialMode::water;
    case RenderPassSelection::opaque_cutout:
    case RenderPassSelection::silhouette:
        return mode == MaterialMode::opaque || mode == MaterialMode::cutout;
    case RenderPassSelection::water:
        return mode == MaterialMode::water;
    case RenderPassSelection::transparent:
        return mode == MaterialMode::transparent;
    case RenderPassSelection::all:
        return true;
    }
    return false;
}

bool fill_render_model_bones(
    std::array<glm::mat4, kModelMaxSkinBones>& bones,
    const RenderModel& model,
    const Primitive& prim,
    const RenderModelSkinMatrices& skin_matrices,
    uint32_t& bone_count)
{
    return build_model_primitive_skinning_matrices(
        bones,
        model,
        prim,
        skin_matrices.matrices,
        skin_matrices.available,
        bone_count);
}

Lighting render_model_lighting(const RenderContext& ctx)
{
    Lighting lighting = ctx.lighting;
    if (ctx.unlit_preview_key_light_enabled
        && glm::dot(lighting.ambient, lighting.ambient) < 1.0e-6f
        && lighting.key_intensity < 1.0e-4f
        && lighting.fill_intensity < 1.0e-4f
        && lighting.rim_intensity < 1.0e-4f) {
        lighting.key_direction = glm::normalize(glm::vec3{0.45f, -0.6f, 0.68f});
        lighting.key_color = glm::vec3{1.0f, 0.97f, 0.92f};
        lighting.key_intensity = 2.35f;
        lighting.fill_direction = glm::normalize(glm::vec3{-0.55f, -0.1f, 0.42f});
        lighting.fill_color = glm::vec3{0.42f, 0.48f, 0.58f};
        lighting.fill_intensity = 0.14f;
        lighting.rim_direction = glm::normalize(glm::vec3{0.0f, 0.92f, 0.35f});
        lighting.rim_color = glm::vec3{0.72f, 0.76f, 0.84f};
        lighting.rim_intensity = 0.06f;
        lighting.ambient = glm::vec3{0.008f, 0.010f, 0.012f};
    }
    return lighting;
}

SurfaceConstants make_render_model_surface_constants(
    const Material& material, const RenderContext& ctx, float fade_amount = 0.0f) noexcept
{
    SurfaceConstants surf{};
    surf.albedo = material.albedo;
    surf.roughness = material.roughness;
    surf.metallic = material.metallic;
    surf.specular_strength = material.specular_strength;
    surf.normal_scale = material.normal_scale;
    surf.occlusion_strength = material.occlusion_strength;
    surf.ibl_strength
        = ctx.static_pbr_ibl_strength * material.ibl_strength;
    surf.exposure
        = ctx.static_pbr_exposure * material.exposure;
    surf.fade_amount = std::isfinite(fade_amount) ? std::clamp(fade_amount, 0.0f, 1.0f) : 0.0f;
    surf.emissive = glm::vec4(material.emissive, 0.0f);
    // Water has no emissive map. Reuse that slot without enlarging every draw.
    if (material.alpha_mode == MaterialMode::water && valid_liquid(material.liquid)) {
        const auto word = material.liquid;
        surf.emissive.w = static_cast<float>(word & 15u);
        if (word & 8u) {
            surf.emissive = {linear_liquid_tint(word), surf.emissive.w};
        }
    }
    surf.albedo_index = material.albedo_index;
    surf.normal_index = material.normal_index;
    surf.surface_index = material.surface_index;
    surf.emissive_index = material.emissive_index;
    surf.alpha_mode = static_cast<uint32_t>(
        material.alpha_mode);
    surf.alpha_cutoff = material.alpha_cutoff;
    surf.double_sided = material.double_sided ? 1u : 0u;
    surf.color_key_threshold = material.color_key_threshold;
    apply_render_model_texture_constants(surf, material);
    return surf;
}

bool render_render_model_primitive(const ModelRenderContext& render_ctx, nw::gfx::CommandList* cmd,
    const RenderModel& model,
    const Primitive& prim,
    const Material& material,
    const RenderContext& ctx,
    nw::gfx::UniformSpan scene_uniforms,
    nw::gfx::StorageSpan dummy_storage,
    const ForwardPlusStorageBindings& forward_plus_bindings,
    const glm::mat4& world,
    const glm::mat4& normal_matrix,
    const RenderModelSkinMatrices& skin_matrices,
    ModelTransformWinding world_winding, nw::gfx::CullMode view_cull_mode,
    ModelPipelinePass pipeline_pass = ModelPipelinePass::color,
    float surface_fade_amount = 0.0f)
{
    const auto mesh_kind = prim.skinned ? ModelPipelineMeshKind::pbr_skinned : ModelPipelineMeshKind::pbr_static;
    const auto cull_mode_for = [&](ModelTransformWinding winding) {
        return pipeline_pass == ModelPipelinePass::silhouette
            ? model_silhouette_cull_mode(material, winding, view_cull_mode)
            : model_color_cull_mode(material, winding, view_cull_mode);
    };
    auto pipeline = model_pipeline_for(
        render_ctx,
        mesh_kind,
        material.alpha_mode,
        pipeline_pass,
        material.lighting_model,
        cull_mode_for(world_winding));
    uint32_t vertex_stride = sizeof(Vertex);
    nw::gfx::StorageSpan bone_span{};
    if (prim.skinned) {
        vertex_stride = sizeof(SkinnedVertex);
        if (!pipeline.valid() || prim.skin >= model.skins.size() || prim.node < 0
            || static_cast<size_t>(prim.node) >= model.nodes.size()) {
            return false;
        }

        std::array<glm::mat4, kModelMaxSkinBones> bones{};
        uint32_t bone_count = 0;
        if (!fill_render_model_bones(bones, model, prim, skin_matrices, bone_count)) {
            return false;
        }
        const bool needs_backface_cull = (pipeline_pass == ModelPipelinePass::silhouette
                                             || material.backface_culling)
            && !material.double_sided;
        if (needs_backface_cull) {
            // Skin matrices include inverse_mesh_transform, which can cancel a
            // reflected mesh bind transform. Mixed bone orientations cannot select
            // one cull state for the whole draw, so keep both sides in that case.
            auto bone_winding = model_transform_winding(bones[0]);
            for (uint32_t i = 1; i < bone_count; ++i) {
                if (model_transform_winding(bones[i]) != bone_winding) {
                    bone_winding = ModelTransformWinding::unknown;
                    break;
                }
            }
            if (bone_winding != ModelTransformWinding::regular) {
                const auto winding = bone_winding == ModelTransformWinding::mirrored
                        && world_winding != ModelTransformWinding::unknown
                    ? (world_winding == ModelTransformWinding::mirrored
                              ? ModelTransformWinding::regular
                              : ModelTransformWinding::mirrored)
                    : ModelTransformWinding::unknown;
                pipeline = model_pipeline_for(render_ctx, mesh_kind, material.alpha_mode,
                    pipeline_pass, material.lighting_model,
                    cull_mode_for(winding));
            }
        }
        bone_span = render_ctx.gpu->upload_bones(cmd, bones.data(), bone_count);
        if (!bone_span.buffer.valid()) {
            return false;
        }
    }
    if (!pipeline.valid()) {
        return false;
    }

    ModelDrawConstants draw{
        world, normal_matrix, make_render_model_surface_constants(material, ctx, surface_fade_amount)};
    // Solid outlines use the original eight offsets. A translucent halo
    // adds three more rings and lifts the actor's color in its normal draw.
    const auto edge = render_ctx.outline_color;
    uint32_t instances = 1;
    if (pipeline_pass == ModelPipelinePass::outline) {
        draw.surface.emissive = edge;
        instances = edge.a < 1.f ? 32u : 8u;
    } else if (edge.a < 1.f) {
        draw.surface.albedo *= glm::vec4{1.f + glm::vec3{edge} * 0.45f, 1.f};
    }

    auto draw_uniforms = nw::gfx::allocate_uniform_span(render_ctx.gfx, sizeof(ModelDrawConstants));
    if (!scene_uniforms.data || !draw_uniforms.data) {
        return false;
    }
    std::memcpy(draw_uniforms.data, &draw, sizeof(draw));

    nw::gfx::cmd_bind_pipeline(cmd, pipeline);
    if (pipeline_pass == ModelPipelinePass::silhouette) {
        nw::gfx::cmd_set_stencil_ref(cmd, kSilhouetteStencilRef);
    }
    nw::gfx::cmd_bind_vertex_buffer(cmd, prim.vertices, vertex_stride);
    nw::gfx::cmd_bind_index_buffer(cmd, prim.indices, prim.index_stride);
    nw::gfx::cmd_bind_resources(cmd, pipeline, scene_uniforms,
        plt_palette_storage(render_ctx, dummy_storage),
        bone_span.buffer.valid() ? bone_span : dummy_storage,
        forward_plus_bindings.cluster_headers,
        forward_plus_bindings.cluster_light_indices,
        forward_plus_bindings.lights,
        draw_uniforms);
    nw::gfx::cmd_draw_indexed(cmd, prim.index_count, instances);
    return true;
}

nw::gfx::StorageSpan upload_render_model_bones(const ModelRenderContext& render_ctx, nw::gfx::CommandList* cmd,
    const RenderModel& model, const Primitive& prim,
    const RenderModelSkinMatrices& skin_matrices)
{
    std::array<glm::mat4, kModelMaxSkinBones> bones{};
    uint32_t bone_count = 0;
    if (!fill_render_model_bones(bones, model, prim, skin_matrices, bone_count)) {
        return {};
    }
    return render_ctx.gpu->upload_bones(cmd, bones.data(), bone_count);
}

SurfaceConstants make_render_model_shadow_surface_constants(const Material& material) noexcept
{
    SurfaceConstants surf{};
    surf.albedo = material.albedo;
    surf.albedo_index = material.albedo_index;
    surf.alpha_mode = static_cast<uint32_t>(material.alpha_mode);
    surf.alpha_cutoff = material.alpha_cutoff;
    surf.double_sided = material.double_sided ? 1u : 0u;
    surf.color_key_threshold = material.color_key_threshold;
    apply_render_model_texture_constants(surf, material);
    return surf;
}

void apply_render_model_shadow_scene_constants(
    const ModelRenderContext& render_ctx,
    const RenderContext& ctx,
    SceneConstants& constants)
{
    if (ctx.shadow.enabled) {
        constants.scene_shadow_world_to_shadow = ctx.shadow.world_to_shadow;
        constants.scene_shadow_split_distances = glm::vec4(
            ctx.shadow.split_distances[0],
            ctx.shadow.split_distances[1],
            ctx.shadow.split_distances[2],
            0.0f);
        for (size_t i = 0; i < kShadowCascadeCount; ++i) {
            constants.scene_shadow_texture_indices[static_cast<glm::length_t>(i)]
                = nw::gfx::get_bindless_texture_index(render_ctx.gfx, ctx.shadow.depth_textures[i]);
        }
        constants.scene_shadow_strength = ctx.shadow.strength;
        constants.scene_shadow_debug_mode = ctx.shadow.debug_mode;
    }

    const auto& local_shadows = ctx.local_shadows;
    if (local_shadows.count == 0) {
        return;
    }

    const uint32_t count = std::min(local_shadows.count, kLocalShadowCount);
    for (uint32_t i = 0; i < count; ++i) {
        constants.scene_local_shadow_world_to_shadow[i] = local_shadows.world_to_shadow[i];
        constants.scene_local_shadow_texture_indices[static_cast<glm::length_t>(i)]
            = nw::gfx::get_bindless_texture_index(render_ctx.gfx, local_shadows.depth_textures[i]);
    }
    constants.scene_local_shadow_params = glm::vec4(
        local_shadows.strength, static_cast<float>(count), 0.0f, 0.0f);
}

nw::gfx::UniformSpan model_shadow_view_uniforms(const ModelRenderContext& render_ctx,
    const glm::mat4& light_view, const glm::mat4& light_projection)
{
    if (render_ctx.view_uniforms.buffer.valid()) {
        return render_ctx.view_uniforms;
    }
    SceneConstants view{};
    view.view = light_view;
    view.projection = light_projection;
    return prepare_render_model_view(render_ctx, view).view_uniforms;
}

void render_render_model_shadow_primitive(const ModelRenderContext& render_ctx, nw::gfx::CommandList* cmd,
    const RenderModel& model,
    const Primitive& prim,
    const Material& material,
    nw::gfx::UniformSpan scene_uniforms,
    nw::gfx::StorageSpan dummy_storage,
    const glm::mat4& world,
    const glm::mat4& normal_matrix,
    const RenderModelSkinMatrices& skin_matrices)
{
    if (!prim.vertices.valid() || !prim.indices.valid() || prim.index_count == 0
        || is_translucent_material(material.alpha_mode)) {
        return;
    }

    const auto mesh_kind = prim.skinned ? ModelPipelineMeshKind::pbr_skinned : ModelPipelineMeshKind::pbr_static;
    const auto pipeline = model_pipeline_for(
        render_ctx, mesh_kind, material.alpha_mode, ModelPipelinePass::shadow);
    if (!pipeline.valid()) {
        return;
    }

    uint32_t vertex_stride = sizeof(Vertex);
    nw::gfx::StorageSpan bone_span{};
    if (prim.skinned) {
        vertex_stride = sizeof(SkinnedVertex);
        bone_span = upload_render_model_bones(render_ctx, cmd, model, prim, skin_matrices);
        if (!bone_span.buffer.valid()) {
            return;
        }
    }

    const ModelDrawConstants draw{world, normal_matrix,
        make_render_model_shadow_surface_constants(material)};
    auto draw_uniforms = nw::gfx::allocate_uniform_span(render_ctx.gfx, sizeof(ModelDrawConstants));
    if (!scene_uniforms.data || !draw_uniforms.data) {
        return;
    }
    std::memcpy(draw_uniforms.data, &draw, sizeof(draw));

    nw::gfx::cmd_bind_pipeline(cmd, pipeline);
    nw::gfx::cmd_bind_vertex_buffer(cmd, prim.vertices, vertex_stride);
    nw::gfx::cmd_bind_index_buffer(cmd, prim.indices, prim.index_stride);
    nw::gfx::cmd_bind_resources(cmd, pipeline, scene_uniforms,
        dummy_storage,
        bone_span.buffer.valid() ? bone_span : dummy_storage,
        dummy_storage,
        dummy_storage,
        dummy_storage,
        draw_uniforms);
    nw::gfx::cmd_draw_indexed(cmd, prim.index_count);
}

void add_prepared_render_model_surface_submission_stats(
    PreparedRenderModelSurfaceSubmissionStats& stats,
    RenderPassSelection pass,
    uint32_t submitted_surface_count,
    uint32_t dropped_invalid_surface_count,
    const PreparedRenderModelSkinBindingStats& skin_bindings) noexcept
{
    add_saturating(stats.submitted_surface_count, submitted_surface_count);
    add_saturating(stats.dropped_invalid_surface_count, dropped_invalid_surface_count);
    add_prepared_render_model_skin_binding_stats(stats.skin_bindings, skin_bindings);
    if (submitted_surface_count == 0) {
        return;
    }

    add_saturating(stats.submitted_run_count, 1u);
    switch (pass) {
    case RenderPassSelection::opaque_cutout:
        add_saturating(stats.opaque_cutout_submitted_run_count, 1u);
        break;
    case RenderPassSelection::water:
        add_saturating(stats.water_submitted_run_count, 1u);
        break;
    case RenderPassSelection::transparent:
        add_saturating(stats.transparent_submitted_run_count, 1u);
        break;
    case RenderPassSelection::outline:
    case RenderPassSelection::silhouette:
        break;
    case RenderPassSelection::all:
        add_saturating(stats.all_submitted_run_count, 1u);
        break;
    }
}

// Narrows an instance-row span to the rows a batch actually draws, so the
// draw can use a zero base instance. SV_InstanceID must stay draw-local:
// DXC maps it to Vulkan's InstanceIndex (which includes firstInstance) while
// Slang subtracts BaseInstance to match D3D, so a non-zero base instance
// makes the shader's g_model_surface_instances[instance_id] lookup
// compiler-dependent. Selecting the rows through the storage binding keeps
// both compilers correct and costs nothing -- the backend already folds
// StorageSpan::offset into the descriptor's device address.
// Callers must have bounds-checked first_instance/instance_count against the
// span; the rows are 128-byte PreparedModelSurfaceInstance entries, so every
// offset stays well aligned.
nw::gfx::StorageSpan instance_rows_for_batch(
    const nw::gfx::StorageSpan& instance_storage,
    uint32_t first_instance,
    uint32_t instance_count) noexcept
{
    constexpr auto stride
        = static_cast<uint32_t>(sizeof(PreparedModelSurfaceInstance));
    return nw::gfx::StorageSpan{
        instance_storage.buffer,
        instance_storage.offset + first_instance * stride,
        instance_count * stride};
}

} // namespace

bool upload_render_model_views(const ModelRenderContext& render_ctx,
    std::span<const SceneConstants> views, std::span<nw::gfx::UniformSpan> outputs)
{
    std::fill(outputs.begin(), outputs.end(), nw::gfx::UniformSpan{});
    if (!render_ctx.gfx || !render_ctx.gpu || views.size() != outputs.size()) {
        return false;
    }
    bool uploaded = true;
    for (size_t i = 0; i < views.size(); ++i) {
        auto span = nw::gfx::allocate_uniform_span(render_ctx.gfx, sizeof(SceneConstants));
        if (!span.data) {
            uploaded = false;
            continue;
        }
        std::memcpy(span.data, &views[i], sizeof(SceneConstants));
        static_cast<SceneConstants*>(span.data)->scene_motion.x = static_cast<float>(render_ctx.gpu->water_wave_index());
        outputs[i] = span;
    }
    return uploaded;
}

ModelRenderContext prepare_render_model_view(
    const ModelRenderContext& render_ctx, const SceneConstants& view)
{
    ModelRenderContext result = render_ctx;
    if (!upload_render_model_views(render_ctx, {&view, 1}, {&result.view_uniforms, 1})) {
        return {render_ctx.gfx, render_ctx.gpu};
    }
    return result;
}

ModelRenderContext prepare_render_model_view(
    const ModelRenderContext& render_ctx, const RenderContext& view)
{
    if (!render_ctx.gfx || !render_ctx.gpu) {
        return {render_ctx.gfx, render_ctx.gpu};
    }
    SceneConstants constants = make_scene_constants(view, render_model_lighting(view));
    apply_render_model_shadow_scene_constants(render_ctx, view, constants);
    return prepare_render_model_view(render_ctx, constants);
}

void render_render_model_instances(const ModelRenderContext& render_ctx, nw::gfx::CommandList* cmd,
    const RenderModel& model, std::span<const glm::mat4> model_roots,
    const RenderContext& ctx, RenderPassSelection pass, float surface_fade_amount)
{
    if (!render_ctx.gfx || !render_ctx.gpu || !cmd || model.primitives.empty() || model_roots.empty()) {
        return;
    }
    const auto pbr_static_pipeline = model_pipeline_for(render_ctx, ModelPipelineMeshKind::pbr_static, MaterialMode::opaque);
    if (!pbr_static_pipeline.valid()) {
        return;
    }

    const auto scene_uniforms = render_ctx.view_uniforms.buffer.valid()
        ? render_ctx.view_uniforms
        : prepare_render_model_view(render_ctx, ctx).view_uniforms;
    // The common PBR shaders only read scene uniforms, bones, the forward+
    // storage buffers and draw uniforms. The dummy buffer owns unused slots
    // in the stable common descriptor layout.
    const nw::gfx::StorageSpan dummy_storage{render_ctx.gpu->dummy_storage_buffer()};
    const auto forward_plus_bindings = make_forward_plus_storage_bindings(ctx.forward_plus, dummy_storage);
    const auto view_cull_mode = model_view_cull_mode(ctx);
    const auto pipeline_pass = model_color_pass(pass);

    for (const auto& model_root : model_roots) {
        for (const auto& prim : model.primitives) {
            if (prim.material >= model.materials.size()) {
                continue;
            }
            const auto& material = model.materials[prim.material];
            if (!render_model_material_visible_in_pass(material.alpha_mode, pass)) {
                continue;
            }

            const RenderModelSkinMatrices primitive_skin_matrices = source_skin_matrices_for_primitive(
                nullptr,
                prim.skin);
            const glm::mat4 world = model_instance_primitive_world_transform(nullptr, model_root, prim);
            const glm::mat4 normal_matrix = make_normal_matrix(world);
            render_render_model_primitive(render_ctx, cmd, model, prim, material, ctx, scene_uniforms,
                dummy_storage, forward_plus_bindings, world, normal_matrix, primitive_skin_matrices,
                model_transform_winding(world), view_cull_mode, pipeline_pass, surface_fade_amount);
        }
    }
}

void collect_prepared_render_model_surface_packets(
    PreparedRenderModelSurfacePacketList& out,
    const RenderModel& model,
    std::span<const PreparedModelSurfaceDraw> surfaces,
    RenderPassSelection pass,
    const PreparedRenderModelSkinTable* skin_table,
    const ModelMaterialOverrideStore* material_overrides)
{
    out.clear();
    out.stats.input_surface_count = static_cast<uint32_t>(
        std::min<size_t>(surfaces.size(), std::numeric_limits<uint32_t>::max()));
    out.surface_indices.reserve(surfaces.size());

    for (size_t surface_index = 0; surface_index < surfaces.size(); ++surface_index) {
        const auto& surface = surfaces[surface_index];
        if (!render_model_material_visible_in_pass(surface.material_mode, pass)) {
            add_saturating(out.stats.pass_filtered_surface_count, 1u);
            continue;
        }

        add_saturating(out.stats.candidate_surface_count, 1u);

        if (surface_index > std::numeric_limits<uint32_t>::max()) {
            add_saturating(out.stats.invalid_surface_index_count, 1u);
            add_saturating(out.stats.invalid_surface_count, 1u);
            continue;
        }

        if (surface.instance_source_index == kInvalidPreparedModelDrawIndex) {
            add_saturating(out.stats.invalid_source_index_count, 1u);
            add_saturating(out.stats.invalid_surface_count, 1u);
            continue;
        }
        if (surface.source_draw_index >= model.primitives.size()) {
            add_saturating(out.stats.invalid_source_draw_index_count, 1u);
            add_saturating(out.stats.invalid_surface_count, 1u);
            continue;
        }

        const auto& primitive = model.primitives[surface.source_draw_index];
        if (primitive.material >= model.materials.size()) {
            add_saturating(out.stats.invalid_material_index_count, 1u);
            add_saturating(out.stats.invalid_surface_count, 1u);
            continue;
        }

        bool valid = true;
        if (surface.material_index != primitive.material
            || surface.skin_index != primitive.skin
            || surface.skinned != primitive.skinned) {
            add_saturating(out.stats.primitive_mismatch_count, 1u);
            valid = false;
        }

        const auto* material = prepared_surface_material(model, primitive, surface, material_overrides);
        if (!material) {
            add_saturating(out.stats.invalid_material_override_handle_count, 1u);
            valid = false;
        } else if (surface.material_mode != material->alpha_mode
            || surface.material_uses_fallback != material->material_uses_fallback
            || surface.material_payload != prepared_render_model_material_payload_kind(*material)) {
            add_saturating(out.stats.material_mismatch_count, 1u);
            valid = false;
        }

        if (!valid) {
            add_saturating(out.stats.invalid_surface_count, 1u);
            continue;
        }

        const auto skin_matrices = prepared_surface_skin_matrices(skin_table, surface);
        add_prepared_render_model_skin_binding_stats(out.stats.skin_bindings, skin_matrices.source);

        out.surface_indices.push_back(static_cast<uint32_t>(surface_index));
        add_saturating(out.stats.valid_surface_count, 1u);
    }
}

void render_prepared_render_model_surfaces(const ModelRenderContext& render_ctx, nw::gfx::CommandList* cmd,
    const RenderModel& model, std::span<const PreparedModelSurfaceDraw> surfaces,
    const RenderContext& ctx,
    RenderPassSelection pass, const PreparedRenderModelSkinTable* skin_table,
    const ModelMaterialOverrideStore* material_overrides,
    PreparedRenderModelSurfaceSubmissionStats* stats,
    PreparedRenderModelSurfacePacketList* packet_scratch,
    float surface_fade_amount)
{
    if (surfaces.empty()) {
        return;
    }

    PreparedRenderModelSurfacePacketList local_packets;
    auto& packets = packet_scratch ? *packet_scratch : local_packets;
    collect_prepared_render_model_surface_packets(packets, model, surfaces, pass, skin_table, material_overrides);

    if (!render_ctx.gfx || !render_ctx.gpu || !cmd || model.primitives.empty()
        || packets.surface_indices.empty()) {
        if (stats) {
            add_prepared_render_model_surface_submission_stats(
                *stats,
                pass,
                0u,
                packets.stats.invalid_surface_count,
                packets.stats.skin_bindings);
        }
        return;
    }

    const auto pbr_static_pipeline = model_pipeline_for(render_ctx, ModelPipelineMeshKind::pbr_static, MaterialMode::opaque);
    if (!pbr_static_pipeline.valid()) {
        if (stats) {
            add_prepared_render_model_surface_submission_stats(
                *stats,
                pass,
                0u,
                packets.stats.invalid_surface_count,
                packets.stats.skin_bindings);
        }
        return;
    }

    const auto scene_uniforms = render_ctx.view_uniforms.buffer.valid()
        ? render_ctx.view_uniforms
        : prepare_render_model_view(render_ctx, ctx).view_uniforms;
    const nw::gfx::StorageSpan dummy_storage{render_ctx.gpu->dummy_storage_buffer()};
    const auto forward_plus_bindings = make_forward_plus_storage_bindings(ctx.forward_plus, dummy_storage);
    const auto view_cull_mode = model_view_cull_mode(ctx);
    const auto pipeline_pass = model_color_pass(pass);

    uint32_t submitted_surface_count = 0;
    for (const uint32_t surface_index : packets.surface_indices) {
        const auto& surface = surfaces[surface_index];
        const auto& prim = model.primitives[surface.source_draw_index];
        const auto* material = prepared_surface_material(model, prim, surface, material_overrides);
        if (!material) {
            continue;
        }
        const RenderModelSkinMatrices skin_matrices = prepared_surface_skin_matrices(skin_table, surface);
        if (render_render_model_primitive(render_ctx, cmd, model, prim, *material, ctx, scene_uniforms,
                dummy_storage, forward_plus_bindings, surface.world, surface.normal_matrix, skin_matrices,
                surface.winding, view_cull_mode, pipeline_pass, surface_fade_amount)) {
            add_saturating(submitted_surface_count, 1u);
        }
    }

    if (stats) {
        add_prepared_render_model_surface_submission_stats(
            *stats,
            pass,
            submitted_surface_count,
            packets.stats.invalid_surface_count,
            packets.stats.skin_bindings);
    }
}

void render_prepared_render_model_surface_instances(
    const ModelRenderContext& render_ctx,
    nw::gfx::CommandList* cmd,
    const RenderModel& model,
    const PreparedModelSurfaceDraw& prototype,
    std::span<const PreparedModelSurfaceInstance> instances,
    const RenderContext& ctx,
    RenderPassSelection pass,
    const ModelMaterialOverrideStore* material_overrides,
    PreparedRenderModelSurfaceSubmissionStats* stats)
{
    const uint32_t logical_surface_count
        = static_cast<uint32_t>(std::min<size_t>(
            instances.size(),
            std::numeric_limits<uint32_t>::max()));
    const auto record_result = [&](uint32_t submitted,
                                   uint32_t invalid) {
        if (stats) {
            add_prepared_render_model_surface_submission_stats(
                *stats, pass, submitted, invalid, {});
        }
    };

    if (instances.empty()) {
        return;
    }
    if (instances.size() > std::numeric_limits<uint32_t>::max()
        || instances.size()
            > std::numeric_limits<uint32_t>::max()
                / sizeof(PreparedModelSurfaceInstance)
        || prototype.instance_source_index
            == kInvalidPreparedModelDrawIndex
        || prototype.source_draw_index
            >= model.primitives.size()
        || prototype.skinned
        || pass == RenderPassSelection::outline
        || pass == RenderPassSelection::silhouette
        || is_translucent_material(prototype.material_mode)
        || !render_model_material_visible_in_pass(
            prototype.material_mode, pass)) {
        record_result(0u, logical_surface_count);
        return;
    }
    if (!render_ctx.gfx || !render_ctx.gpu || !cmd) {
        record_result(0u, 0u);
        return;
    }

    const auto& primitive
        = model.primitives[prototype.source_draw_index];
    const auto* material = prepared_surface_material(
        model, primitive, prototype, material_overrides);
    if (!material || primitive.skinned
        || !primitive.vertices.valid()
        || !primitive.indices.valid()
        || primitive.index_count == 0u
        || primitive.material >= model.materials.size()
        || prototype.material_index != primitive.material
        || prototype.skin_index != primitive.skin
        || prototype.material_mode != material->alpha_mode
        || prototype.material_uses_fallback
            != material->material_uses_fallback
        || prototype.material_payload
            != prepared_render_model_material_payload_kind(
                *material)) {
        record_result(0u, logical_surface_count);
        return;
    }

    const auto pipeline = model_pipeline_for(render_ctx,
        ModelPipelineMeshKind::pbr_static_instanced,
        material->alpha_mode, ModelPipelinePass::color,
        material->lighting_model);
    if (!pipeline.valid()) {
        record_result(0u, 0u);
        return;
    }

    const uint32_t instance_bytes = static_cast<uint32_t>(
        instances.size()
        * sizeof(PreparedModelSurfaceInstance));
    const auto instance_storage
        = render_ctx.gpu->upload_frame_storage(cmd,
            instances.data(), instance_bytes, 64u);
    if (!instance_storage.buffer.valid()) {
        record_result(0u, 0u);
        return;
    }

    const auto view_ctx = render_ctx.view_uniforms.buffer.valid()
        ? render_ctx
        : prepare_render_model_view(render_ctx, ctx);
    const auto winding_at = [&](uint32_t index) {
        return !material->backface_culling || material->double_sided
            ? ModelTransformWinding::unknown
            : model_transform_winding(instances[index].root * primitive.transform);
    };
    for (uint32_t begin = 0; begin < logical_surface_count;) {
        const auto winding = winding_at(begin);
        uint32_t end = begin + 1;
        while (end < logical_surface_count && winding_at(end) == winding) {
            ++end;
        }
        render_prepared_render_model_surface_instances(
            view_ctx, cmd, model, prototype,
            instance_storage, begin, end - begin,
            ctx, pass, material_overrides, stats,
            PreparedModelSurfaceInstanceSpace::model_root, winding);
        begin = end;
    }
}

void render_prepared_render_model_surface_instances(
    const ModelRenderContext& render_ctx,
    nw::gfx::CommandList* cmd,
    const RenderModel& model,
    const PreparedModelSurfaceDraw& prototype,
    nw::gfx::StorageSpan instance_storage,
    uint32_t first_instance,
    uint32_t instance_count,
    const RenderContext& ctx,
    RenderPassSelection pass,
    const ModelMaterialOverrideStore* material_overrides,
    PreparedRenderModelSurfaceSubmissionStats* stats,
    PreparedModelSurfaceInstanceSpace space,
    ModelTransformWinding winding)
{
    const auto record_result = [&](uint32_t submitted,
                                   uint32_t invalid) {
        if (stats) {
            add_prepared_render_model_surface_submission_stats(
                *stats, pass, submitted, invalid, {});
        }
    };

    if (instance_count == 0u) {
        return;
    }
    const uint32_t storage_instance_count
        = instance_storage.size
        / sizeof(PreparedModelSurfaceInstance);
    if ((space != PreparedModelSurfaceInstanceSpace::model_root
            && space != PreparedModelSurfaceInstanceSpace::primitive_world)
        || !instance_storage.buffer.valid()
        || instance_storage.size
                % sizeof(PreparedModelSurfaceInstance)
            != 0u
        || first_instance > storage_instance_count
        || instance_count
            > storage_instance_count - first_instance
        || prototype.instance_source_index
            == kInvalidPreparedModelDrawIndex
        || prototype.source_draw_index
            >= model.primitives.size()
        || prototype.skinned
        || pass == RenderPassSelection::outline
        || pass == RenderPassSelection::silhouette
        || is_translucent_material(prototype.material_mode)
        || !render_model_material_visible_in_pass(
            prototype.material_mode, pass)) {
        record_result(0u, instance_count);
        return;
    }
    if (!render_ctx.gfx || !render_ctx.gpu || !cmd) {
        record_result(0u, 0u);
        return;
    }

    const auto& primitive
        = model.primitives[prototype.source_draw_index];
    const auto* material = prepared_surface_material(
        model, primitive, prototype, material_overrides);
    if (!material || primitive.skinned
        || (space == PreparedModelSurfaceInstanceSpace::primitive_world
            && primitive.deformer != kInvalidModelDeformerIndex)
        || !primitive.vertices.valid()
        || !primitive.indices.valid()
        || primitive.index_count == 0u
        || primitive.material >= model.materials.size()
        || prototype.material_index != primitive.material
        || prototype.skin_index != primitive.skin
        || prototype.material_mode != material->alpha_mode
        || prototype.material_uses_fallback
            != material->material_uses_fallback
        || prototype.material_payload
            != prepared_render_model_material_payload_kind(
                *material)) {
        record_result(0u, instance_count);
        return;
    }

    const auto pipeline = model_pipeline_for(render_ctx,
        ModelPipelineMeshKind::pbr_static_instanced,
        material->alpha_mode, ModelPipelinePass::color,
        material->lighting_model,
        model_color_cull_mode(*material, winding, model_view_cull_mode(ctx)));
    if (!pipeline.valid()) {
        record_result(0u, 0u);
        return;
    }

    const auto scene_uniforms = render_ctx.view_uniforms.buffer.valid()
        ? render_ctx.view_uniforms
        : prepare_render_model_view(render_ctx, ctx).view_uniforms;
    const ModelDrawConstants draw{
        .model = space == PreparedModelSurfaceInstanceSpace::model_root
            ? primitive.transform
            : glm::mat4{1.0f},
        .normal_matrix = space == PreparedModelSurfaceInstanceSpace::model_root
            ? make_normal_matrix(primitive.transform)
            : glm::mat4{1.0f},
        .surface = make_render_model_surface_constants(*material, ctx),
    };

    auto draw_uniforms = nw::gfx::allocate_uniform_span(
        render_ctx.gfx, sizeof(ModelDrawConstants));
    if (!scene_uniforms.data || !draw_uniforms.data) {
        record_result(0u, 0u);
        return;
    }
    std::memcpy(draw_uniforms.data, &draw, sizeof(draw));

    const nw::gfx::StorageSpan dummy_storage{
        render_ctx.gpu->dummy_storage_buffer()};
    const auto forward_plus_bindings
        = make_forward_plus_storage_bindings(
            ctx.forward_plus, dummy_storage);
    nw::gfx::cmd_bind_pipeline(cmd, pipeline);
    nw::gfx::cmd_bind_vertex_buffer(
        cmd, primitive.vertices, sizeof(Vertex));
    nw::gfx::cmd_bind_index_buffer(
        cmd, primitive.indices, primitive.index_stride);
    nw::gfx::cmd_bind_resources(cmd, pipeline,
        scene_uniforms,
        plt_palette_storage(render_ctx, dummy_storage),
        instance_rows_for_batch(
            instance_storage, first_instance, instance_count),
        forward_plus_bindings.cluster_headers,
        forward_plus_bindings.cluster_light_indices,
        forward_plus_bindings.lights,
        draw_uniforms);
    nw::gfx::cmd_draw_indexed(cmd,
        primitive.index_count, instance_count);
    record_result(instance_count, 0u);
}

bool render_prepared_render_model_shadow_surface_instances(
    const ModelRenderContext& render_ctx,
    nw::gfx::CommandList* cmd,
    const RenderModel& model,
    const PreparedModelSurfaceDraw& prototype,
    nw::gfx::StorageSpan instance_storage,
    uint32_t first_instance,
    uint32_t instance_count,
    const glm::mat4& light_view,
    const glm::mat4& light_projection,
    const ModelMaterialOverrideStore* material_overrides,
    PreparedModelSurfaceInstanceSpace space)
{
    if (instance_count == 0u
        || (space != PreparedModelSurfaceInstanceSpace::model_root
            && space != PreparedModelSurfaceInstanceSpace::primitive_world)
        || !instance_storage.buffer.valid()
        || instance_storage.size
                % sizeof(PreparedModelSurfaceInstance)
            != 0u) {
        return false;
    }

    const uint32_t storage_instance_count
        = instance_storage.size
        / sizeof(PreparedModelSurfaceInstance);
    if (first_instance > storage_instance_count
        || instance_count
            > storage_instance_count - first_instance
        || !render_ctx.gfx || !render_ctx.gpu || !cmd
        || prototype.skinned
        || !prepared_shadow_surface_matches_model(
            model, prototype, material_overrides)) {
        return false;
    }

    const auto& primitive
        = model.primitives[prototype.source_draw_index];
    const auto* material = prepared_surface_material(
        model, primitive, prototype, material_overrides);
    if (!material || primitive.skinned
        || (space == PreparedModelSurfaceInstanceSpace::primitive_world
            && primitive.deformer != kInvalidModelDeformerIndex)
        || !primitive.vertices.valid()
        || !primitive.indices.valid()
        || primitive.index_count == 0u
        || is_translucent_material(material->alpha_mode)) {
        return false;
    }

    const auto pipeline = model_pipeline_for(render_ctx,
        ModelPipelineMeshKind::pbr_static_instanced,
        material->alpha_mode, ModelPipelinePass::shadow);
    if (!pipeline.valid()) {
        return false;
    }

    const auto scene_uniforms = model_shadow_view_uniforms(render_ctx, light_view, light_projection);
    const ModelDrawConstants draw{
        .model = space == PreparedModelSurfaceInstanceSpace::model_root
            ? primitive.transform
            : glm::mat4{1.0f},
        .normal_matrix = space == PreparedModelSurfaceInstanceSpace::model_root
            ? make_normal_matrix(primitive.transform)
            : glm::mat4{1.0f},
        .surface = make_render_model_shadow_surface_constants(*material),
    };

    auto draw_uniforms = nw::gfx::allocate_uniform_span(
        render_ctx.gfx, sizeof(ModelDrawConstants));
    if (!scene_uniforms.data || !draw_uniforms.data) {
        return false;
    }
    std::memcpy(draw_uniforms.data, &draw, sizeof(draw));

    const nw::gfx::StorageSpan dummy_storage{
        render_ctx.gpu->dummy_storage_buffer()};
    nw::gfx::cmd_bind_pipeline(cmd, pipeline);
    nw::gfx::cmd_bind_vertex_buffer(
        cmd, primitive.vertices, sizeof(Vertex));
    nw::gfx::cmd_bind_index_buffer(
        cmd, primitive.indices, primitive.index_stride);
    nw::gfx::cmd_bind_resources(cmd, pipeline,
        scene_uniforms,
        dummy_storage,
        instance_rows_for_batch(
            instance_storage, first_instance, instance_count),
        dummy_storage,
        dummy_storage,
        dummy_storage,
        draw_uniforms);
    nw::gfx::cmd_draw_indexed(cmd,
        primitive.index_count, instance_count);
    return true;
}

void render_prepared_render_model_shadow_surfaces(const ModelRenderContext& render_ctx, nw::gfx::CommandList* cmd,
    const RenderModel& model, std::span<const PreparedModelSurfaceDraw> surfaces,
    uint32_t range_index, const glm::mat4& light_view, const glm::mat4& light_projection,
    const PreparedRenderModelSkinTable* skin_table,
    const ModelMaterialOverrideStore* material_overrides)
{
    if (!render_ctx.gfx || !render_ctx.gpu || !cmd || model.primitives.empty() || surfaces.empty()
        || range_index == kInvalidPreparedModelDrawIndex) {
        return;
    }

    const auto scene_uniforms = model_shadow_view_uniforms(render_ctx, light_view, light_projection);
    const nw::gfx::StorageSpan dummy_storage{render_ctx.gpu->dummy_storage_buffer()};

    for (const auto& surface : surfaces) {
        if (surface.range_index != range_index) {
            continue;
        }
        if (!prepared_shadow_surface_matches_model(model, surface, material_overrides)) {
            continue;
        }

        const auto& prim = model.primitives[surface.source_draw_index];
        const auto* material = prepared_surface_material(model, prim, surface, material_overrides);
        if (!material) {
            continue;
        }
        const RenderModelSkinMatrices skin_matrices = prepared_surface_skin_matrices(skin_table, surface);
        render_render_model_shadow_primitive(render_ctx, cmd, model, prim, *material, scene_uniforms,
            dummy_storage, surface.world, surface.normal_matrix, skin_matrices);
    }
}

} // namespace nw::render
