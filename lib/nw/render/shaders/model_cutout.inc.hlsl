#pragma once

float4 sample_albedo(float2 texcoord) {
    if (sc_plt_enabled == 0u) {
        return g_textures[NonUniformResourceIndex(sc_albedo_index)].Sample(g_sampler, texcoord);
    }

    uint tex_idx = NonUniformResourceIndex(sc_albedo_index);
    uint width = 0;
    uint height = 0;
    g_textures[tex_idx].GetDimensions(width, height);
    if (width == 0 || height == 0) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }

    uint2 pixel = min(uint2(texcoord * float2(width, height)), uint2(width - 1, height - 1));
    return g_textures[tex_idx].Load(int3(pixel, 0));
}

void apply_model_cutout(float2 texcoord) {
    if (sc_alpha_mode == 1u) {
        const float4 albedo_sample = sample_albedo(texcoord);
        const float color_key_cutoff = sc_color_key_threshold.w;
        if (color_key_cutoff > 0.0) {
            float3 delta = albedo_sample.rgb - sc_color_key_threshold.xyz;
            if (dot(delta, delta) - (color_key_cutoff * color_key_cutoff) < 0.0) { discard; }
        }
        if (albedo_sample.a - sc_alpha_cutoff < 0.0) { discard; }
    }
}
