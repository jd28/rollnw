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

// The long swell is continuous across tile seams. The shorter waves share a
// periodic slope field. Rotate the gradients back to world axes after each
// lookup. Wind advection uses integrated displacement, never uptime * gust.
float4 wind_waves(float2 p, float t, float2 wind, float footprint, float quality)
{
    const float3 kx = float3(0.123, -0.24, 0.31);
    const float3 ky = float3(0.087, 0.19, -0.36);
    const float3 visible = 1.0 - smoothstep(0.16, 0.48, footprint * float3(0.15, 0.31, 0.48));
    const float3 align = (kx * wind.x + ky * wind.y) * float3(6.64, 3.26, 2.10);
    const float3 amplitude = visible * (1.0 + align * 0.65) * float3(0.025, 0.012, 0.007);
    float3 s, c;
    sincos((p.x * kx + p.y * ky - t * float3(0.22, 0.32, 0.43)) * 6.2831853, s, c);
    const float3 gradient = c * amplitude * 6.2831853;
    float4 waves = float4(dot(gradient, kx), dot(gradient, ky), dot(s, amplitude), 0.0);
    if (scene_motion.x == 0.0) { return waves; }

    const uint idx = NonUniformResourceIndex(uint(scene_motion.x));
    const float2 travel = scene_motion.zw;
    const float2 q = p - travel * 12.0 - float2(0.48, 0.13) * t;
    const float4 broad = g_textures[idx].SampleBias(g_sampler, q * float2(0.056, 0.040), -0.38) * 2.0 - 1.0;
    waves.xy += broad.xy * float2(0.148, 0.098);
    waves.z += broad.z * 0.058;
    waves.w = broad.w;
    if (quality >= 0.5) {
        const float2 r = p + waves.xy * 0.86 - travel * 8.0 - float2(-0.13, 0.24) * t;
        const float2 uv = float2(0.8 * r.x + 0.6 * r.y, 0.8 * r.y - 0.6 * r.x);
        const float4 detail = g_textures[idx].SampleLevel(g_sampler, uv * float2(0.21, 0.35), log2(max(footprint * 26.0, 1.0))) * 2.0 - 1.0;
        waves.xy += float2(0.6 * detail.x - 0.8 * detail.y, 0.45 * detail.x + detail.y * 1.06) * (0.137 + 0.079 * broad.z);
        waves.w = 0.65 * waves.w + detail.w;
        if (quality >= 1.5) {
            const float2 fine = p - travel * 4.0 - float2(0.08, -0.12) * t;
            waves.xy += (g_textures[idx].Sample(g_sampler, fine.yx * 0.54).yx * 2.0 - 1.0) * 0.063;
        }
    }
    return waves;
}

// The bindless sampler wraps. A ray past the edge of the area must see sky
// instead of the shore on the opposite edge.
float2 shore_sample(float2 world_xy)
{
    const float2 uv = world_xy * water_shore.xy;
    if (any(uv <= 0.0) || any(uv >= 1.0)) { return float2(8.0, 0.0); }
    const uint idx = NonUniformResourceIndex(uint(water_shore.w));
    uint width, height;
    g_textures[idx].GetDimensions(width, height);
    const float2 limit = 0.5 / float2(width, height);
    return g_textures[idx].SampleLevel(g_sampler, clamp(uv, limit, 1.0 - limit), 0.0).rg * float2(8.0, 16.0);
}

// Trace relief, not screen colour. The distance to land skips open water.
// A soft vertical test accounts for the footprint of the reflected cone.
float reflected_bank(float2 p, float3 ray, float distance_to_land)
{
    float hit = 0.0;
    float d = 0.24 + distance_to_land * 1.05;
    [unroll]
    for (int i = 0; i < 3; ++i) {
        const float2 bank = shore_sample(p + ray.xy * d);
        const float above = bank.y - max(ray.z, 0.025) * d;
        const float width = 0.15 + d * 0.075;
        hit = max(hit, smoothstep(-width, width, above) * smoothstep(0.0, 0.74, bank.y) * (1.0 - smoothstep(5.0, 23.0, d)));
        d += max(bank.x, 0.68 + 0.49 * d);
    }
    return hit;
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

    const bool has_shore = water_shore.w > 0.0 && abs(input.world_pos.z - water_shore.z) < 0.10;
    const float bank = has_shore ? shore_sample(input.world_pos.xy).x : 8.0;
    const float4 waves = wind_waves(input.world_pos.xy, t, direction * wind, footprint, quality);
    const float exposed = smoothstep(0.1, 4.5, bank);
    const float2 wave_slope = waves.xy * lerp(0.92, 1.94, wind) * lerp(0.85, 1.0, exposed);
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

    const float3 sunlight = key_color.rgb * (key_dir_intensity.w * cloud_visibility(input.world_pos));
    // Intersect the view ray with the moving swell above the flat mesh.
    // Bound the path near the horizon, where the waves occlude one another.
    const float height = waves.z * lerp(0.85, 1.80, wind);
    float3 receiver = input.world_pos + V * (height / max(0.25, dot(V, base)));
    // Approximate refraction through the ripples with a slope offset in
    // metres. Keep bright sun reflections at the surface.
    const float alignment = saturate(dot(R, L));
    receiver.xy += wave_slope * lerp(0.32, 1.05, exposed) * (1.0 - smoothstep(0.94, 0.99, alignment));
    const float visibility = scene_shadow_visibility(receiver, base, L, scene_distance);
    const float3 key_light = sunlight * visibility;
    const float3 fill_light = fill_color.rgb * (fill_dir_intensity.w * saturate(dot(N, -fill_dir_intensity.xyz)));
    float3 local_diffuse = 0.0;
    float3 local_specular = 0.0;
    accumulate_water_forward_plus_lights(
        local_diffuse, local_specular, input.position, input.view_depth,
        input.world_pos, N, V, roughness);

    // Use reflected light and bank distance to suggest depth even on tiles
    // which have no bed. The original albedo still modulates the scattering.
    const uint tex_idx = NonUniformResourceIndex(sc_albedo_index);
    const float3 texel = g_textures[tex_idx].Sample(g_sampler, input.texcoord).rgb;
    const float albedo = saturate(dot(texel, float3(0.299, 0.587, 0.114)));
    const float crest = saturate(0.50 + waves.z * 7.8);
    const float shallows = (1.0 - smoothstep(0.0, 5.5, bank + waves.z * 5.0)) * (0.5 + 0.5 * incidence);
    const float scatter = saturate(0.15 + 0.34 * incidence + 0.50 * crest + 0.19 * (albedo - 0.5));
    const float3 deep = lerp(float3(0.003, 0.018, 0.054), float3(0.023, 0.185, 0.219), scatter);
    const float3 tint = lerp(deep, float3(0.084, 0.331, 0.246), shallows);
    // Glints and foam receive the surface shadow. Scattered light loses
    // contrast with depth. The sky and distant banks have their own light.
    const float body_visibility = lerp(1.0, visibility, lerp(0.65, 0.39, exposed));
    const float3 indirect = ambient.rgb + fill_light + local_diffuse;
    const float3 direct = sunlight * saturate(dot(N, L));
    const float3 body = tint * (ambient.rgb + (indirect + direct * body_visibility) * 0.62);
    float3 sky = reflected_sky(R, L, sunlight, cloud);
    float bank_hit = 0.0;
    if (has_shore && quality >= 0.5 && R.z < 0.78) {
        bank_hit = reflected_bank(input.world_pos.xy, R, bank) * (1.0 - smoothstep(0.55, 0.78, R.z));
        const float3 bank_color = float3(0.15, 0.125, 0.105) * (ambient.rgb + (indirect + direct) * 0.34);
        sky = lerp(sky, bank_color, bank_hit * 0.96);
    }
    const float fresnel = 0.028 + 0.972 * pow(1.0 - incidence, 4.3);
    float3 final_color = lerp(body, sky, fresnel);

    // Unresolved short waves scatter the sun across a wider lobe.
    const float3 spread = fwidth(R);
    const float width = 0.00022 + 0.0042 * roughness + min(0.012, 0.011 * dot(spread, spread) + footprint * 0.0035);
    const float lobe = width + 1.0 - alignment;
    const float sun = 0.0066 * width / (lobe * lobe);
    final_color += key_light * (sun * (1.0 - 0.85 * cloud) * (1.0 - bank_hit)) + local_specular;

    // Broken run-up along the bank. Keep the foam in the same light and
    // shadow as its surroundings, including interiors and nighttime.
    const float wash = 0.22 + 0.69 * wind + waves.z * 5.4 + waves.w * 0.23;
    const float line = 1.0 - smoothstep(0.0, max(wash, 0.12) + min(footprint, 0.26), bank);
    const float shore_foam = line * smoothstep(-0.36, 0.76, waves.w + 0.35 * wind);
    const float breaking = smoothstep(0.46, 1.0, wind) * smoothstep(0.62, 0.93, crest);
    const float whitecap = breaking * smoothstep(0.09, 0.30, dot(wave_slope, direction) + waves.w * 0.22);
    const float foam = saturate((shore_foam + whitecap + splash) * base.z);
    final_color = lerp(final_color, (indirect + direct * visibility) * float3(0.70, 0.79, 0.82), foam);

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
