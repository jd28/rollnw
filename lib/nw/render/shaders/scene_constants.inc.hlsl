// Scene constants. Common model shaders share this block across a view's draws.
// Layout must match SceneConstants in lib/nw/render/render_context.hpp exactly.
//
// The [[vk::binding(binding, set)]] attribute below is load-bearing, not
// decoration — lib/nw/gfx/backends/vulkan/vulkan_context.cpp builds its
// descriptor set layouts from matching literals and nothing checks the two
// agree. Read the binding contract table there before changing a binding or
// adding a resource to any shader.

#pragma once

[[vk::binding(1, 0)]] cbuffer SceneConstants : register(b1) {
    float4x4 view;
    float4x4 projection;
    float4x4 model;
    float4x4 normal_matrix;   // inverse-transpose of model
    uint texture_index;
    uint alpha_cutout;
    float alpha_cutout_threshold;
    uint two_sided_lighting;
    float2 color_key_rg;
    float color_key_b;
    float color_key_threshold;
    float4 scene_motion; // Wave texture index, scene seconds, cloud displacement XY.
    float4 camera_pos;
    float4 ambient;
    float4 key_dir_intensity;
    float4 key_color;
    float4 fill_dir_intensity;
    float4 fill_color;
    float4 rim_dir_intensity;
    float4 rim_color;
    float4 fog_color;
    float2 fog_range;
    float fog_amount;
    uint fog_enabled;
    uint plt_enabled;
    uint ibl_diffuse_texture_index;
    uint ibl_specular_texture_index;
    uint ibl_brdf_lut_texture_index;
    uint4 plt_colors0;
    uint4 plt_colors1;
    uint4 plt_colors2;
    float4 environment_wind;
    float4 environment_weather;
    float4 environment_atmosphere; // cloud cover, wetness, rain, snow
    uint4 forward_plus_cluster_dims;
    uint4 forward_plus_params;
    float4 forward_plus_depth_params;
    float4 forward_plus_viewport;
    float4 emissive_color;
    float4 material_params;
    uint4 material_texture_indices;
    float4x4 scene_shadow_world_to_shadow[3];
    uint4 scene_shadow_texture_indices;
    float4 scene_shadow_split_distances;
    float scene_shadow_strength;
    uint scene_shadow_debug_mode;
    float2 scene_shadow_pad;
    float4x4 scene_local_shadow_world_to_shadow[4];
    uint4 scene_local_shadow_texture_indices;
    float4 scene_local_shadow_params;
    float4 camera_occlusion_focus_floor;
    float4 camera_occlusion_params0;
    float4 camera_occlusion_params1;
    float4 water_shore;
};

// Normalized wind direction from environment_wind, with a stable fallback
// when wind is effectively zero.
float2 safe_wind_direction() {
    const float2 wind = environment_wind.xy;
    const float wind_len_sq = dot(wind, wind);
    return wind_len_sq > 1.0e-4 ? wind * rsqrt(wind_len_sq) : float2(0.70710677, 0.70710677);
}

// Broad moving patches of shade, shared by opaque receivers and water.
// Project along the celestial direction so cliffs and ground agree.
float cloud_visibility(float3 world_pos) {
    const float cover = environment_atmosphere.x;
    if (cover <= 0.0) return 1.0;
    const float2 plane = world_pos.xy - world_pos.z * key_dir_intensity.xy / max(abs(key_dir_intensity.z), 0.25);
    const float2 p = plane * 0.12 - 2.0 * scene_motion.zw;
    const float banks = 0.5 + 0.20 * sin(p.x + sin(p.y)) + 0.18 * cos(1.4 * p.y - 0.7 * p.x)
        + 0.12 * sin(2.4 * p.x + 1.3 * p.y);
    return 1.0 - 0.52 * smoothstep(banks, banks + 0.32, cover);
}

// Surface response depends on exposure to falling water. Use the geometric
// normal so high-frequency normal maps don't turn into speckled wet patches.
float surface_wetness(float up) {
    return environment_atmosphere.y * smoothstep(0.2, 0.92, up);
}
