// Linear sky radiance shared by the exterior pass and water reflections.
// Requires scene_constants.inc.hlsl.
#pragma once

float3 sky_gradient(float elevation, out float3 horizon)
{
    const float day = saturate(ambient.r * 3.2 + key_color.r * key_dir_intensity.w * 0.6);
    const float3 clear_horizon = lerp(float3(0.035, 0.062, 0.11), float3(0.58, 0.78, 1.08), day);
    // Weather enables fog as soon as haze starts to rise from zero.
    const float haze = fog_enabled != 0 ? smoothstep(0.0, 0.15, fog_amount) : 0.0;
    horizon = lerp(clear_horizon, fog_color.rgb, haze);
    const float3 zenith = lerp(float3(0.009, 0.018, 0.046), float3(0.065, 0.215, 0.50), day);
    return lerp(horizon, zenith, smoothstep(0.0, 0.74, elevation));
}

float3 sky_clouds(float3 sky, float3 horizon, float elevation, float density, float cover)
{
    // A dense noise sample can cross the mask threshold even at zero cover.
    const float mask = smoothstep(0.0, 0.10, cover) * smoothstep(0.86, 1.23, density + cover);
    const float3 clouds = horizon * (1.38 - density * 0.94 - cover * 0.21) + ambient.rgb * 0.18;
    return lerp(sky, clouds, mask * smoothstep(0.0, 0.18, elevation));
}
