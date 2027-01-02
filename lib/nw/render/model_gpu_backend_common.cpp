#include <nw/render/model_gpu_backend.hpp>

#include <nw/formats/Plt.hpp>
#include <nw/gfx/gfx.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/render/model_pipeline_desc.hpp>
#include <nw/resources/ResourceManager.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nw::render {

namespace {

// A periodic wave field shared by every water draw. Integer wave vectors
// close at the texture edges. Sum in linear space so the mip chain averages
// signed slopes, height and fine crest detail, not unit normals.
nw::gfx::Handle<nw::gfx::Texture> create_water_waves(nw::gfx::Context* ctx)
{
    constexpr int size = 128;
    std::array<float, size> sine{};
    for (int i = 0; i < size; ++i) {
        sine[i] = std::sin(float(i) * (6.283185307f / size));
    }
    std::vector<glm::vec4> waves(size * size, glm::vec4{0});
    for (int i = 0; i < 48; ++i) {
        const float angle = 2.39996323f * float(i);
        const int frequency = 4 + (i * 11 % 17);
        const int kx = static_cast<int>(std::round(float(frequency) * std::cos(angle)));
        const int ky = static_cast<int>(std::round(float(frequency) * std::sin(angle)));
        const float inv_length = 1.0f / std::sqrt(float(kx * kx + ky * ky));
        const float amplitude = 0.042f * inv_length;
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const int phase = (x * kx + y * ky + i * i * 17) & (size - 1);
                const float slope = amplitude * sine[(phase + size / 4) & (size - 1)];
                const float height = sine[phase];
                waves[y * size + x] += glm::vec4{float(kx) * slope, float(ky) * slope,
                    7.0f * amplitude * height, frequency >= 12 ? 0.045f * height : 0.0f};
            }
        }
    }
    std::vector<glm::u8vec4> pixels(waves.size());
    std::transform(waves.begin(), waves.end(), pixels.begin(), [](glm::vec4 wave) {
        return glm::u8vec4(glm::clamp(wave + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
    });
    auto texture = nw::gfx::create_texture(ctx, {.width = size, .height = size, .mip_levels = 8, .format = nw::gfx::Fmt::RGBA8});
    if (texture.valid() && !nw::gfx::upload_texture_rgba8(ctx, texture, pixels.data(), pixels.size() * sizeof(pixels[0]))) {
        nw::gfx::destroy_texture(ctx, texture);
        return {};
    }
    return texture;
}

bool create_zero_storage_buffer(nw::gfx::Context* ctx, nw::gfx::Handle<nw::gfx::Buffer>& out)
{
    nw::gfx::BufferDesc desc{};
    // Must be at least one element of the largest storage buffer struct bound
    // through this fallback slot (ModelSurfaceInstance = 128B, ForwardPlusLightData = 48B)
    // so Metal's API validation layer accepts unused fallback bindings.
    desc.size = 256;
    desc.usage = nw::gfx::BufferUsage::Storage;
    desc.cpu_visible = true;

    out = nw::gfx::create_buffer(ctx, desc);
    if (!out.valid()) {
        LOG_F(ERROR, "Failed to create dummy model storage buffer");
        return false;
    }

    void* mapped = nw::gfx::map_buffer(out);
    if (!mapped) {
        LOG_F(ERROR, "Failed to map dummy model storage buffer");
        nw::gfx::destroy_buffer(out);
        out = {};
        return false;
    }

    std::memset(mapped, 0, desc.size);
    nw::gfx::unmap_buffer(out);
    return true;
}

uint32_t pack_rgba8(const uint8_t* src, uint32_t channels)
{
    const uint32_t r = channels > 0 ? src[0] : 0;
    const uint32_t g = channels > 1 ? src[1] : 0;
    const uint32_t b = channels > 2 ? src[2] : 0;
    const uint32_t a = channels > 3 ? src[3] : 255;
    return r | (g << 8u) | (b << 16u) | (a << 24u);
}

bool create_plt_palette_buffer(nw::gfx::Context* ctx, nw::gfx::Handle<nw::gfx::Buffer>& out)
{
    constexpr uint32_t max_palette_width = 256;
    constexpr uint32_t max_palette_height = 176;
    constexpr size_t pixels_per_layer = static_cast<size_t>(max_palette_width) * max_palette_height;

    struct GpuPltPaletteLayer {
        std::array<uint32_t, 4> dimensions{};
        std::array<uint32_t, pixels_per_layer> colors{};
    };

    static_assert(offsetof(GpuPltPaletteLayer, colors) == sizeof(uint32_t) * 4);
    static_assert(sizeof(GpuPltPaletteLayer) == (4 + pixels_per_layer) * sizeof(uint32_t));

    std::vector<GpuPltPaletteLayer> layers(nw::plt_layer_size);

    for (uint32_t layer = 0; layer < nw::plt_layer_size; ++layer) {
        auto* img = nw::kernel::resman().palette_texture(static_cast<nw::PltLayer>(layer));
        if (!img || !img->valid() || img->channels() < 3) {
            LOG_F(ERROR, "Failed to load palette texture for PLT layer {}", layer);
            return false;
        }
        if (img->width() == 0 || img->width() > max_palette_width
            || img->height() == 0 || img->height() > max_palette_height) {
            LOG_F(ERROR, "PLT palette layer {} has unsupported dimensions {}x{} (max {}x{})",
                layer,
                img->width(),
                img->height(),
                max_palette_width,
                max_palette_height);
            return false;
        }

        auto& gpu_layer = layers[layer];
        gpu_layer.dimensions[0] = img->width();
        gpu_layer.dimensions[1] = img->height();

        const uint8_t* src = img->data();
        const uint32_t channels = img->channels();
        for (uint32_t y = 0; y < img->height(); ++y) {
            for (uint32_t x = 0; x < img->width(); ++x) {
                const size_t src_index = (static_cast<size_t>(y) * img->width() + x) * channels;
                const size_t dst_index = static_cast<size_t>(y) * max_palette_width + x;
                gpu_layer.colors[dst_index] = pack_rgba8(src + src_index, channels);
            }
        }
    }

    nw::gfx::BufferDesc desc{};
    desc.size = layers.size() * sizeof(GpuPltPaletteLayer);
    desc.usage = nw::gfx::BufferUsage::Storage;
    desc.cpu_visible = true;
    out = nw::gfx::create_buffer(ctx, desc);
    if (!out.valid()) {
        LOG_F(ERROR, "Failed to create PLT palette storage buffer");
        return false;
    }

    void* mapped = nw::gfx::map_buffer(out);
    if (!mapped) {
        LOG_F(ERROR, "Failed to map PLT palette storage buffer");
        nw::gfx::destroy_buffer(out);
        out = {};
        return false;
    }

    std::memcpy(mapped, layers.data(), desc.size);
    nw::gfx::unmap_buffer(out);
    return true;
}

} // namespace

ModelGpuBackend::~ModelGpuBackend()
{
    destroy_common_frame_storage();
    destroy_common_gpu_resources();
}

void ModelGpuBackend::destroy_common_frame_storage()
{
    for (auto& arena : bone_arenas_) {
        arena.destroy();
    }
    for (auto& arena : frame_storage_arenas_) {
        arena.destroy();
    }
}

void ModelGpuBackend::destroy_common_gpu_resources()
{
    if (dummy_storage_buffer_.valid()) { nw::gfx::destroy_buffer(dummy_storage_buffer_); }
    if (plt_palette_buffer_.valid()) { nw::gfx::destroy_buffer(plt_palette_buffer_); }
    pipeline_cache_.destroy();
    if (water_waves_.valid()) { nw::gfx::destroy_texture(ctx_, water_waves_); }
    if (default_albedo_.valid()) { nw::gfx::destroy_texture(ctx_, default_albedo_); }
    if (fallback_texture_.valid()) { nw::gfx::destroy_texture(ctx_, fallback_texture_); }
    if (fallback_normal_.valid()) { nw::gfx::destroy_texture(ctx_, fallback_normal_); }
    if (fallback_surface_.valid()) { nw::gfx::destroy_texture(ctx_, fallback_surface_); }
    if (fallback_emissive_.valid()) { nw::gfx::destroy_texture(ctx_, fallback_emissive_); }
}

nw::gfx::Handle<nw::gfx::Pipeline> ModelGpuBackend::create_pipeline_slot(PipelineSlot slot, const nw::gfx::PipelineDesc& desc)
{
    for (size_t cull = 0; cull < cull_mode_count; ++cull) {
        auto variant = desc;
        // Open meshes remain two-sided occluders; water keeps its existing path.
        variant.cull_mode = desc.has_color_attachment && slot != PipelineSlot::static_water
            ? static_cast<nw::gfx::CullMode>(cull)
            : nw::gfx::CullMode::none;
        pipelines_[static_cast<size_t>(slot) * cull_mode_count + cull]
            = pipeline_cache_.get_or_create(variant);
    }
    return pipeline(slot, nw::gfx::CullMode::none);
}

nw::gfx::Handle<nw::gfx::Pipeline> ModelGpuBackend::pipeline(ModelPipelineKey key) const
{
    if (static_cast<size_t>(key.cull_mode) >= cull_mode_count) {
        return {};
    }
    const bool translucent = key.material == MaterialMode::transparent || key.material == MaterialMode::water;

    switch (key.pass) {
    case ModelPipelinePass::shadow:
        switch (key.mesh) {
        case ModelPipelineMeshKind::pbr_static:
            return key.material == MaterialMode::cutout ? pipeline(PipelineSlot::pbr_static_shadow_cutout, key.cull_mode) : pipeline(PipelineSlot::pbr_static_shadow, key.cull_mode);
        case ModelPipelineMeshKind::pbr_static_instanced:
            return key.material == MaterialMode::cutout
                ? pipeline(PipelineSlot::pbr_static_instanced_shadow_cutout, key.cull_mode)
                : pipeline(PipelineSlot::pbr_static_instanced_shadow, key.cull_mode);
        case ModelPipelineMeshKind::pbr_skinned:
            return key.material == MaterialMode::cutout ? pipeline(PipelineSlot::pbr_skinned_shadow_cutout, key.cull_mode) : pipeline(PipelineSlot::pbr_skinned_shadow, key.cull_mode);
        }
        return {};
    case ModelPipelinePass::outline:
        if (key.material == MaterialMode::water || key.mesh == ModelPipelineMeshKind::pbr_static_instanced) { return {}; }
        return pipeline(key.mesh == ModelPipelineMeshKind::pbr_skinned
                ? PipelineSlot::skinned_outline
                : PipelineSlot::static_outline,
            key.cull_mode);
    case ModelPipelinePass::silhouette:
        if (translucent) {
            return {};
        }
        switch (key.mesh) {
        case ModelPipelineMeshKind::pbr_static:
            return pipeline(PipelineSlot::pbr_static_silhouette, key.cull_mode);
        case ModelPipelineMeshKind::pbr_static_instanced:
            return {};
        case ModelPipelineMeshKind::pbr_skinned:
            return pipeline(PipelineSlot::pbr_skinned_silhouette, key.cull_mode);
        }
        return {};
    case ModelPipelinePass::color:
        if (key.material == MaterialMode::water) {
            return key.mesh == ModelPipelineMeshKind::pbr_static
                ? pipeline(PipelineSlot::static_water, key.cull_mode)
                : nw::gfx::Handle<nw::gfx::Pipeline>{};
        }
        if (key.lighting == MaterialLightingModel::nwn_diffuse) {
            switch (key.mesh) {
            case ModelPipelineMeshKind::pbr_static:
                if (translucent) {
                    return pipeline(PipelineSlot::nwn_static_transparent, key.cull_mode);
                }
                return key.material == MaterialMode::cutout
                    ? pipeline(PipelineSlot::nwn_static_cutout, key.cull_mode)
                    : pipeline(PipelineSlot::nwn_static_opaque, key.cull_mode);
            case ModelPipelineMeshKind::pbr_static_instanced:
                if (translucent) {
                    return {};
                }
                return key.material == MaterialMode::cutout
                    ? pipeline(PipelineSlot::nwn_static_instanced_cutout, key.cull_mode)
                    : pipeline(PipelineSlot::nwn_static_instanced_opaque, key.cull_mode);
            case ModelPipelineMeshKind::pbr_skinned:
                if (translucent) {
                    return pipeline(PipelineSlot::nwn_skinned_transparent, key.cull_mode);
                }
                return key.material == MaterialMode::cutout
                    ? pipeline(PipelineSlot::nwn_skinned_cutout, key.cull_mode)
                    : pipeline(PipelineSlot::nwn_skinned_opaque, key.cull_mode);
            }
            return {};
        }
        switch (key.mesh) {
        case ModelPipelineMeshKind::pbr_static:
            if (translucent) {
                return pipeline(PipelineSlot::pbr_static_transparent, key.cull_mode);
            }
            return key.material == MaterialMode::cutout ? pipeline(PipelineSlot::pbr_static_cutout, key.cull_mode) : pipeline(PipelineSlot::pbr_static_opaque, key.cull_mode);
        case ModelPipelineMeshKind::pbr_static_instanced:
            if (translucent) {
                return {};
            }
            return key.material == MaterialMode::cutout
                ? pipeline(PipelineSlot::pbr_static_instanced_cutout, key.cull_mode)
                : pipeline(PipelineSlot::pbr_static_instanced_opaque, key.cull_mode);
        case ModelPipelineMeshKind::pbr_skinned:
            if (translucent) {
                return pipeline(PipelineSlot::pbr_skinned_transparent, key.cull_mode);
            }
            return key.material == MaterialMode::cutout ? pipeline(PipelineSlot::pbr_skinned_cutout, key.cull_mode) : pipeline(PipelineSlot::pbr_skinned_opaque, key.cull_mode);
        }
        return {};
    }

    return {};
}

bool ModelGpuBackend::initialize_common_storage_resources()
{
    return create_zero_storage_buffer(ctx_, dummy_storage_buffer_)
        && create_plt_palette_buffer(ctx_, plt_palette_buffer_);
}

bool ModelGpuBackend::initialize_render_model_pbr_resources(nw::render::ShaderProvider& shader_provider)
{
    auto vs_pbr = shader_provider.get_shader("render_pbr_static.vs.hlsl");
    auto vs_pbr_instanced = shader_provider.get_shader("render_pbr_static_instanced.vs.hlsl");
    auto vs_pbr_skinned = shader_provider.get_shader("render_pbr_skinned.vs.hlsl");
    auto ps_pbr = shader_provider.get_shader("render_pbr_static.ps.hlsl");
    auto ps_nwn = shader_provider.get_shader("render_nwn_static.ps.hlsl");
    auto vs_water = shader_provider.get_shader("render_water.vs.hlsl");
    auto ps_water = shader_provider.get_shader("render_water.ps.hlsl");
    auto ps_pbr_shadow = shader_provider.get_shader("render_pbr_shadow.ps.hlsl");
    auto ps_silhouette = shader_provider.get_shader("render_silhouette.ps.hlsl");
    auto vs_outline = shader_provider.get_shader("render_outline.vs.hlsl");
    auto vs_outline_skinned = shader_provider.get_shader("render_outline_skinned.vs.hlsl");
    auto ps_outline = shader_provider.get_shader("render_outline.ps.hlsl");
    // Every shipped model pass is required. Missing passes would silently drop
    // geometry or shadows; there is no rendering fallback for these failures.
    const std::array shaders{vs_pbr, vs_pbr_instanced, vs_pbr_skinned,
        ps_pbr, ps_nwn, vs_water, ps_water, ps_pbr_shadow, ps_silhouette, vs_outline, vs_outline_skinned, ps_outline};
    if (std::any_of(shaders.begin(), shaders.end(), [](auto shader) { return !shader.valid(); })) {
        LOG_F(ERROR, "Failed to load required model shaders");
        return false;
    }

    const auto pbr_desc = nw::render::make_pbr_static_pipeline_desc(vs_pbr, ps_pbr);
    create_pipeline_slot(PipelineSlot::pbr_static_opaque, pbr_desc);
    create_pipeline_slot(PipelineSlot::pbr_static_cutout, pbr_desc);
    const auto pbr_transparent_desc = nw::render::make_transparent_pipeline_desc(pbr_desc);
    create_pipeline_slot(PipelineSlot::pbr_static_transparent, pbr_transparent_desc);

    const auto pbr_instanced_desc = nw::render::make_shader_variant_pipeline_desc(pbr_desc, vs_pbr_instanced, ps_pbr);
    create_pipeline_slot(PipelineSlot::pbr_static_instanced_opaque, pbr_instanced_desc);
    create_pipeline_slot(PipelineSlot::pbr_static_instanced_cutout, pbr_instanced_desc);
    const auto water_desc = nw::render::make_shader_variant_pipeline_desc(pbr_transparent_desc, vs_water, ps_water);
    create_pipeline_slot(PipelineSlot::static_water, water_desc);

    const auto pbr_shadow_desc = nw::render::make_pbr_shadow_pipeline_desc(pbr_desc, ps_pbr_shadow);
    create_pipeline_slot(PipelineSlot::pbr_static_shadow, pbr_shadow_desc);
    create_pipeline_slot(PipelineSlot::pbr_static_shadow_cutout, pbr_shadow_desc);
    const auto pbr_instanced_shadow_desc = nw::render::make_shader_variant_pipeline_desc(pbr_shadow_desc, vs_pbr_instanced, ps_pbr_shadow);
    create_pipeline_slot(PipelineSlot::pbr_static_instanced_shadow, pbr_instanced_shadow_desc);
    create_pipeline_slot(PipelineSlot::pbr_static_instanced_shadow_cutout, pbr_instanced_shadow_desc);

    const auto pbr_skinned_desc = nw::render::make_pbr_skinned_pipeline_desc(pbr_desc, vs_pbr_skinned);
    create_pipeline_slot(PipelineSlot::pbr_skinned_opaque, pbr_skinned_desc);
    create_pipeline_slot(PipelineSlot::pbr_skinned_cutout, pbr_skinned_desc);
    const auto pbr_skinned_transparent_desc = nw::render::make_transparent_pipeline_desc(pbr_skinned_desc);
    create_pipeline_slot(PipelineSlot::pbr_skinned_transparent, pbr_skinned_transparent_desc);
    const auto pbr_skinned_shadow_desc = nw::render::make_pbr_shadow_pipeline_desc(pbr_skinned_desc, ps_pbr_shadow);
    create_pipeline_slot(PipelineSlot::pbr_skinned_shadow, pbr_skinned_shadow_desc);
    create_pipeline_slot(PipelineSlot::pbr_skinned_shadow_cutout, pbr_skinned_shadow_desc);

    const auto pbr_static_silhouette_desc = nw::render::make_silhouette_pipeline_desc(pbr_desc, ps_silhouette);
    create_pipeline_slot(PipelineSlot::pbr_static_silhouette, pbr_static_silhouette_desc);
    const auto pbr_skinned_silhouette_desc = nw::render::make_silhouette_pipeline_desc(pbr_skinned_desc, ps_silhouette);
    create_pipeline_slot(PipelineSlot::pbr_skinned_silhouette, pbr_skinned_silhouette_desc);

    const auto outline = make_transparent_pipeline_desc(make_pbr_static_pipeline_desc(vs_outline, ps_outline));
    create_pipeline_slot(PipelineSlot::static_outline, outline);
    create_pipeline_slot(PipelineSlot::skinned_outline, make_pbr_skinned_pipeline_desc(outline, vs_outline_skinned));

    const auto nwn_desc = nw::render::make_shader_variant_pipeline_desc(pbr_desc, vs_pbr, ps_nwn);
    create_pipeline_slot(PipelineSlot::nwn_static_opaque, nwn_desc);
    create_pipeline_slot(PipelineSlot::nwn_static_cutout, nwn_desc);
    const auto nwn_transparent_desc = nw::render::make_transparent_pipeline_desc(nwn_desc);
    create_pipeline_slot(PipelineSlot::nwn_static_transparent, nwn_transparent_desc);
    const auto nwn_instanced_desc = nw::render::make_shader_variant_pipeline_desc(nwn_desc, vs_pbr_instanced, ps_nwn);
    create_pipeline_slot(PipelineSlot::nwn_static_instanced_opaque, nwn_instanced_desc);
    create_pipeline_slot(PipelineSlot::nwn_static_instanced_cutout, nwn_instanced_desc);
    const auto nwn_skinned_desc = nw::render::make_pbr_skinned_pipeline_desc(nwn_desc, vs_pbr_skinned);
    create_pipeline_slot(PipelineSlot::nwn_skinned_opaque, nwn_skinned_desc);
    create_pipeline_slot(PipelineSlot::nwn_skinned_cutout, nwn_skinned_desc);
    const auto nwn_skinned_transparent_desc = nw::render::make_transparent_pipeline_desc(nwn_skinned_desc);
    create_pipeline_slot(PipelineSlot::nwn_skinned_transparent, nwn_skinned_transparent_desc);

    for (size_t slot = 0; slot < pipelines_.size(); ++slot) {
        if (!pipelines_[slot].valid()) {
            LOG_F(ERROR, "Failed to create required model pipeline slot {}", slot);
            return false;
        }
    }
    return true;
}

bool ModelGpuBackend::initialize(nw::render::ShaderProvider& shader_provider)
{
    if (!initialize_common_storage_resources()) {
        return false;
    }
    if (!initialize_render_model_pbr_resources(shader_provider)) {
        return false;
    }

    initialize_shared_fallback_textures();
    water_waves_ = create_water_waves(ctx_);
    water_wave_index_ = nw::gfx::get_bindless_texture_index(ctx_, water_waves_);
    if (!nw::gfx::bindless_texture_index_valid(water_wave_index_)) {
        LOG_F(WARNING, "Water wave texture unavailable, using swell alone");
    }
    return true;
}

void ModelGpuBackend::initialize_shared_fallback_textures()
{
    const std::array<std::array<uint8_t, 4>, 4> solid_pixels{{
        {255, 255, 255, 255},
        {128, 128, 255, 255},
        {kModelSurfaceNeutralOcclusion, kModelSurfaceNeutralRoughness, kModelSurfaceNeutralMetallic, kModelSurfaceNeutralAlpha},
        {0, 0, 0, 255},
    }};
    constexpr uint32_t size = 16;
    std::array<uint8_t, size * size * 4> missing_pixels{};
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            const bool magenta = ((x / 4) + (y / 4)) % 2 == 0;
            const size_t offset = (static_cast<size_t>(y) * size + x) * 4;
            missing_pixels[offset] = missing_pixels[offset + 2] = magenta ? 255 : 0;
            missing_pixels[offset + 3] = 255;
        }
    }
    const std::array formats{nw::gfx::Fmt::RGBA8Srgb, nw::gfx::Fmt::RGBA8,
        nw::gfx::Fmt::RGBA8, nw::gfx::Fmt::RGBA8Srgb, nw::gfx::Fmt::RGBA8Srgb};
    std::array<nw::gfx::Handle<nw::gfx::Texture>, 5> textures;
    std::array<nw::gfx::TextureMipData, 5> mips;
    std::array<nw::gfx::TextureUpload, 5> uploads;
    size_t count = 0;
    for (size_t i = 0; i < textures.size(); ++i) {
        const bool missing = i == solid_pixels.size();
        const uint32_t extent = missing ? size : 1u;
        textures[i] = nw::gfx::create_texture(ctx_, {.width = extent, .height = extent, .format = formats[i]});
        if (!textures[i].valid()) { continue; }
        mips[count] = {missing ? missing_pixels.data() : solid_pixels[i].data(),
            missing ? missing_pixels.size() : solid_pixels[i].size(), extent, extent};
        uploads[count] = {textures[i], {&mips[count], 1}};
        ++count;
    }
    // Preserve best-effort allocation. A rejected upload leaves no apparently
    // usable texture behind; callers already handle invalid fallback indices.
    if (!nw::gfx::upload_textures(ctx_, std::span{uploads}.first(count))) {
        for (auto& texture : textures) {
            nw::gfx::destroy_texture(ctx_, texture);
            texture = {};
        }
        LOG_F(ERROR, "Failed to upload shared model fallback textures");
    }
    default_albedo_ = textures[0];
    fallback_normal_ = textures[1];
    fallback_surface_ = textures[2];
    fallback_emissive_ = textures[3];
    fallback_texture_ = textures[4];
}

nw::gfx::BindlessTextureIndex ModelGpuBackend::fallback_albedo_index() const
{
    return nw::gfx::get_bindless_texture_index(ctx_, default_albedo_);
}

nw::gfx::BindlessTextureIndex ModelGpuBackend::missing_albedo_index() const
{
    return nw::gfx::get_bindless_texture_index(ctx_, fallback_texture_);
}

nw::gfx::BindlessTextureIndex ModelGpuBackend::fallback_normal_index() const
{
    return nw::gfx::get_bindless_texture_index(ctx_, fallback_normal_);
}

nw::gfx::BindlessTextureIndex ModelGpuBackend::fallback_surface_index() const
{
    return nw::gfx::get_bindless_texture_index(ctx_, fallback_surface_);
}

nw::gfx::BindlessTextureIndex ModelGpuBackend::fallback_emissive_index() const
{
    return nw::gfx::get_bindless_texture_index(ctx_, fallback_emissive_);
}

nw::gfx::StorageSpan ModelGpuBackend::upload_bones(nw::gfx::CommandList* cmd, const glm::mat4* bones, uint32_t count)
{
    if (!bones || count == 0 || !model_skin_bone_count_supported(count)) return {};

    nw::gfx::FrameInfo frame{};
    if (!cmd || !nw::gfx::get_frame_info(ctx_, frame)) return {};

    if (frame.frame_index >= bone_arenas_.size()) return {};
    const auto idx = static_cast<size_t>(frame.frame_index);
    auto& arena = bone_arenas_[idx];
    if (arena.frame_id() != frame.frame_id) {
        const uint32_t size = count * sizeof(glm::mat4);
        if (!arena.reset(ctx_, frame.frame_id, size)) return {};
    }
    return arena.write(ctx_, bones, count * sizeof(glm::mat4));
}

nw::gfx::StorageSpan ModelGpuBackend::upload_frame_storage(
    nw::gfx::CommandList* cmd, const void* data, uint32_t size, uint32_t alignment)
{
    if (!data || size == 0) {
        return {};
    }

    nw::gfx::FrameInfo frame{};
    if (!cmd || !nw::gfx::get_frame_info(ctx_, frame)) {
        return {};
    }

    if (frame.frame_index >= frame_storage_arenas_.size()) {
        return {};
    }
    const auto idx = static_cast<size_t>(frame.frame_index);
    auto& arena = frame_storage_arenas_[idx];
    if (arena.frame_id() != frame.frame_id) {
        if (!arena.reset(ctx_, frame.frame_id, size)) {
            return {};
        }
    }
    return arena.write(ctx_, data, size, alignment);
}

MappedStorageSpan ModelGpuBackend::allocate_mapped_frame_storage(
    nw::gfx::CommandList* cmd, uint32_t size, uint32_t alignment)
{
    if (size == 0u) {
        return {};
    }

    nw::gfx::FrameInfo frame{};
    if (!cmd || !nw::gfx::get_frame_info(ctx_, frame)) {
        return {};
    }

    if (frame.frame_index >= frame_storage_arenas_.size()) {
        return {};
    }
    const auto idx = static_cast<size_t>(frame.frame_index);
    auto& arena = frame_storage_arenas_[idx];
    if (arena.frame_id() != frame.frame_id) {
        if (!arena.reset(ctx_, frame.frame_id, size)) {
            return {};
        }
    }
    return arena.allocate_mapped(ctx_, size, alignment);
}

} // namespace nw::render
