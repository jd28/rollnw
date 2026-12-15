// NWN water pixel shader.

#include "bindless_textures.inc.hlsl"

#include "scene_constants.inc.hlsl"
#include "sky_gradient.inc.hlsl"
#include "forward_plus.inc.hlsl"
#include "scene_shadow.inc.hlsl"

// Water consumes the common model draw/material payload.
#include "model_draw_constants.inc.hlsl"

struct PSInput {
    float4 position  : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal    : TEXCOORD1;
    float2 texcoord  : TEXCOORD2;
    float3 view_dir  : TEXCOORD3;
    float view_depth  : TEXCOORD4;
};

// Three travelling waves per band. kx, ky are cycles per metre in world
// space. A changing wind weights the waves travelling downwind, without
// rotating the entire surface about the area origin or jumping the clock.
float3 wave_band(float2 p, float t, float2 wind, float footprint,
    float3 kx, float3 ky, float3 rate, float3 height)
{
    const float3 frequency = sqrt(kx * kx + ky * ky);
    const float3 alignment = (kx * wind.x + ky * wind.y) / frequency;
    const float3 visible = 1.0 - smoothstep(0.16, 0.48, footprint * frequency);
    const float3 amplitude = height * visible * (1.0 + alignment * 0.52);
    const float3 cycles = kx * p.x + ky * p.y - rate * t;
    float3 s, c;
    sincos(cycles * 6.2831853, s, c);
    const float3 slopes = c * amplitude * 6.2831853;
    return float3(dot(slopes, kx), dot(slopes, ky), dot(s, amplitude));
}

float3 wind_waves(float2 p, float t, float2 wind, float footprint, float quality) {
    // Bend the shorter waves over the long swell to break up regular ridges.
    const float2 drift = float2(dot(p, float2(0.39, -0.31)), dot(p, float2(0.32, 0.61)));
    p += sin(drift - t * float2(0.30, 0.46)) * 0.81;
    const float3 swell = wave_band(p, t, wind, footprint,
        float3(0.15, -0.28, 0.23), float3(0.10, 0.16, -0.49),
        float3(0.24, 0.35, 0.43), float3(0.039, 0.021, 0.012));
    p += swell.xy * 1.72;
    const float3 chop = wave_band(p, t, wind, footprint,
        float3(0.92, -1.48, -0.78), float3(-0.25, -0.64, 1.92),
        float3(0.58, 0.76, 0.87), float3(0.008, 0.0045, 0.0036));
    float2 slope = swell.xy + chop.xy;
    if (quality >= 0.5) {
        p += chop.xy * 0.69;
        slope += wave_band(p, t, wind, footprint,
            float3(1.58, -3.77, 3.18), float3(2.56, 1.85, -4.37),
            float3(1.02, 1.25, 1.40), float3(0.0026, 0.0016, 0.0012)).xy;
        if (quality >= 1.5) {
            slope += wave_band(p, t, wind, footprint,
                float3(-2.4, 8.5, -9.4), float3(-6.6, 1.3, 5.5),
                float3(1.65, 1.90, 2.10), float3(0.00072, 0.00048, 0.00031)).xy;
        }
    }
    return float3(slope, swell.z + chop.z);
}

float3 rain_hash(float3 p) {
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yzx + 33.33);
    return frac((p.xxy + p.yzz) * p.zyx);
}

float2 rain_ripples(float2 world_xy, float t, float rain, float footprint) {
    // Each expanding ring stays inside a half-cell radius. Only the four
    // cells straddling the nearest corner can affect this pixel.
    const float2 p = world_xy * 2.4;
    const float2 corner = floor(p + 0.5);
    float2 slope = 0.0;
    [unroll]
    for (int i = 0; i < 4; ++i) {
        const float2 cell = corner - float2(i & 1, i >> 1);
        const float clock = t * 1.60 + rain_hash(float3(cell, 0.0)).z;
        const float age = frac(clock);
        const float3 drop = rain_hash(float3(cell, floor(clock) + 1.0));
        const float2 d = p - cell - drop.xy;
        const float radius = length(d);
        const float ring = radius - 0.39 * age;
        const float crest = 1.0 - smoothstep(0.0, 0.085, abs(ring));
        const float trough = 1.0 - smoothstep(0.0, 0.085, abs(ring + 0.09));
        const float envelope = smoothstep(0.0, 0.12, age) * (1.0 - age);
        // Increasing intensity recruits more drops, with a soft threshold so
        // an in-progress drop can fade in and out during weather transitions.
        const float active = saturate((rain - drop.z * 0.9) * 10.0);
        slope += d * ((crest - trough) * envelope * active / max(radius, 0.02));
    }
    return slope * (0.26 * (1.0 - smoothstep(0.012, 0.045, footprint)));
}

float3 reflected_sky(float3 R, float3 L, float3 key_light, float cloud) {
    // AreaFlags::interior has no exterior sky pass.
    if ((uint(environment_weather.z) & 1u) != 0u) {
        return ambient.rgb * 2.1 + fill_color.rgb * fill_dir_intensity.w;
    }
    const float elevation = saturate(R.z);
    float3 horizon;
    float3 sky = sky_gradient(elevation, horizon);
    sky += key_light * (0.14 * pow(saturate(dot(R, L)), 12.0));
    // Approximate the blurred cloud layer with its mean noise density.
    return sky_clouds(sky, horizon, elevation, 0.5, cloud);
}

void accumulate_water_local_light(
    inout float3 diffuse,
    inout float3 specular,
    float3 world_pos,
    float3 N,
    float3 V,
    float rough_weather,
    float4 pos_radius,
    float4 color_intensity,
    float4 light_params)
{
    bool ambient_local_light = light_params.x >= 0.5;
    float radius = max(pos_radius.w, 1.0e-3);
    float3 light_delta = pos_radius.xyz - world_pos;
    if (ambient_local_light) {
        light_delta.z *= saturate(light_params.y);
    }

    float dist_sq = dot(light_delta, light_delta);
    float radius_sq = radius * radius;
    if (dist_sq >= radius_sq) {
        return;
    }

    float falloff = saturate(dist_sq / radius_sq);
    float attenuation = saturate(1.0 - falloff);
    attenuation *= attenuation;
    float intensity = color_intensity.w * attenuation;
    const uint shadow_slot_plus_one = (uint)(light_params.z + 0.5);
    if (shadow_slot_plus_one > 0u) {
        const float3 light_direction = light_delta * rsqrt(max(dist_sq, 1.0e-5));
        intensity *= scene_local_shadow_visibility(
            shadow_slot_plus_one - 1u, world_pos, N, light_direction);
    }
    if (ambient_local_light) {
        diffuse += color_intensity.xyz * intensity * 0.18;
        return;
    }

    float3 L = light_delta * rsqrt(max(dist_sq, 1.0e-5));
    float wrapped_diffuse = saturate(dot(N, L) * 0.35 + 0.65);
    diffuse += color_intensity.xyz * wrapped_diffuse * intensity * 0.16;

    float spec_power = lerp(92.0, 48.0, rough_weather);
    float spec = pow(max(dot(reflect(-L, N), V), 0.0), spec_power);
    specular += color_intensity.xyz * spec * intensity * lerp(0.46, 0.26, rough_weather);
}

void accumulate_water_forward_plus_lights(
    inout float3 diffuse,
    inout float3 specular,
    float4 screen_position,
    float view_depth,
    float3 world_pos,
    float3 N,
    float3 V,
    float rough_weather)
{
    if (forward_plus_enabled()) {
        const ForwardPlusLightRange light_range = forward_plus_light_range(screen_position, view_depth);
        [loop]
        for (uint i = 0; i < light_range.count; ++i) {
            ForwardPlusLightData light;
            if (!forward_plus_load_light(light_range, i, light)) {
                continue;
            }
            accumulate_water_local_light(
                diffuse, specular, world_pos, N, V, rough_weather,
                light.position_radius, light.color_intensity, light.params);
        }
    }
}

float4 main(PSInput input) : SV_Target {
    const float t = scene_motion.y;
    const float wind = saturate(environment_wind.z);
    const float2 direction = safe_wind_direction();
    const float rain = saturate(environment_atmosphere.z);
    const float snow = saturate(environment_atmosphere.w);
    const float cloud = saturate(environment_atmosphere.x);
    const float quality = environment_weather.w;
    const float footprint = max(length(ddx(input.world_pos.xy)), length(ddy(input.world_pos.xy)));

    const float3 waves = wind_waves(input.world_pos.xy, t, direction * wind, footprint, quality);
    const float2 wave_slope = waves.xy * lerp(0.72, 1.65, wind);
    float2 slope = wave_slope;
    float splash = 0.0;
    if (rain > 0.0 && quality >= 0.5 && footprint < 0.045) {
        const float2 ripple = rain_ripples(input.world_pos.xy, t, rain, footprint);
        slope += ripple;
        splash = dot(ripple, ripple);
    }

    const float scene_distance = length(input.view_dir);
    const float3 V = input.view_dir / max(scene_distance, 1.0e-5);
    const float3 base = input.normal.z < 0.0 ? -input.normal : input.normal;
    const float3 displaced = base - float3(slope * base.z, 0.0);
    const float3 N = dot(displaced, displaced) > 1.0e-8 ? normalize(displaced) : float3(0.0, 0.0, 1.0);
    const float3 L = normalize(-key_dir_intensity.xyz);
    const float3 R = reflect(-V, N);
    const float incidence = saturate(dot(N, V));
    const float roughness = saturate(wind * 0.55 + rain * 0.55 + snow * 0.18);

    const float visibility = scene_shadow_visibility(input.world_pos, base, L, scene_distance)
        * cloud_visibility(input.world_pos);
    const float3 key_light = key_color.rgb * (key_dir_intensity.w * visibility);
    const float3 fill_light = fill_color.rgb * (fill_dir_intensity.w * saturate(dot(N, -fill_dir_intensity.xyz)));
    float3 local_diffuse = 0.0;
    float3 local_specular = 0.0;
    accumulate_water_forward_plus_lights(
        local_diffuse, local_specular, input.position, input.view_depth,
        input.world_pos, N, V, roughness);

    // A tile can have no bottom mesh. Approximate the darker body color at
    // grazing angles and modulate it with the authored texture and crests.
    const uint tex_idx = NonUniformResourceIndex(sc_albedo_index);
    const float3 texel = g_textures[tex_idx].Sample(g_sampler, input.texcoord).rgb;
    const float albedo = saturate(dot(texel, float3(0.299, 0.587, 0.114)));
    const float crest = saturate(0.50 + waves.z * 6.8);
    const float scatter = saturate(0.46 * incidence + 0.55 * crest + 0.11 * (albedo - 0.5));
    const float3 tint = lerp(float3(0.008, 0.036, 0.071), float3(0.048, 0.225, 0.237), scatter);
    const float3 lighting = ambient.rgb + fill_light + key_light * saturate(dot(N, L)) + local_diffuse;
    const float3 body = tint * (ambient.rgb + lighting * 0.52);
    const float3 sky = reflected_sky(R, L, key_light, cloud);
    const float fresnel = 0.0204 + 0.9796 * pow(1.0 - incidence, 5.0);
    float3 final_color = lerp(body, sky, fresnel);

    // Broaden the sun glints when waves become too small to resolve.
    const float3 spread = fwidth(R);
    const float width = 0.00085 + 0.010 * roughness + min(0.015, 0.025 * dot(spread, spread));
    const float lobe = width + 1.0 - saturate(dot(R, L));
    const float sun = 0.005 * width / (lobe * lobe);
    final_color += key_light * (sun * (1.0 - 0.85 * cloud)) + local_specular;

    // Let the steepest faces of the impact rings catch diffuse light too.
    // Whitecaps and splashes share the incident lighting of the surface.
    const float breaking = smoothstep(0.46, 1.0, wind) * smoothstep(0.68, 0.98, crest);
    const float whitecap = breaking * smoothstep(0.17, 0.36, dot(wave_slope, direction));
    const float foam = saturate((whitecap + splash) * base.z);
    final_color = lerp(final_color, lighting * float3(0.70, 0.79, 0.82), foam);

    if (fog_enabled != 0) {
        const float fog_start = min(fog_range.x, fog_range.y);
        const float fog_end = max(fog_range.x, fog_range.y);
        const float fog_distance = max(scene_distance - fog_start, 0.0);
        const float fog_range_span = max(fog_end - fog_start, 1.0e-4);
        const float fog_normalized = fog_distance / fog_range_span;
        const float fog_density = lerp(2.5, 8.0, saturate(fog_amount));
        const float fog_extinction = pow(fog_normalized, 1.35);
        const float transmittance = exp(-fog_density * fog_extinction);
        final_color = final_color * transmittance + fog_color.rgb * (1.0 - transmittance);
    }

    final_color *= max(sc_exposure, 0.0);
    final_color = final_color / (final_color + float3(1.0, 1.0, 1.0));
    final_color = pow(saturate(final_color), 1.0 / 2.2);

    if (scene_shadow_debug_mode != 0u) {
        final_color = lerp(final_color, float3(0.15, 0.65, 0.95), 0.65);
    }
    final_color = forward_plus_apply_debug(final_color, input.position, input.view_depth, 0.72);

    // NWN tile water is self-composited by the water shader. Keep the target opaque so
    // transparent tile water does not expose the viewport clear color when no bottom mesh exists.
    const float output_alpha = saturate(sc_albedo.a);
    return float4(final_color * output_alpha, output_alpha);
}
