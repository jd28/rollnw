// Tile liquid pixel shader.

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

// Water draws use sc_emissive.w for LiquidStyle and the custom-color bit.
// Zero and explicit water (1) both use the original palette. When the bit
// is set the CPU supplies linear pigment in sc_emissive.rgb.
static const uint kGlacial = 2u;
static const uint kSilt = 3u;
static const uint kBlood = 4u;
static const uint kSlime = 5u;
static const uint kLava = 6u;
static const uint kFlowingLava = 7u;
static const uint kCustomColor = 8u;

// The long swell is continuous across tile seams. The shorter waves share a
// periodic slope field. Rotate the gradients back to world axes after each
// lookup. Wind advection uses integrated displacement, never uptime * gust.
float4 wind_waves(float2 p, float t, float2 wind, float speed, float footprint, float quality,
    bool trail, out float swell_slope, out float2 prior_swell)
{
    const float3 kx = float3(0.123, -0.24, 0.31);
    const float3 ky = float3(0.087, 0.19, -0.36);
    const float3 frequency = float3(0.22, 0.32, 0.43);
    const float3 visible = 1.0 - smoothstep(0.16, 0.48, footprint * float3(0.15, 0.31, 0.48));
    const float3 align = (kx * wind.x + ky * wind.y) * float3(6.64, 3.26, 2.10);
    const float3 amplitude = visible * (1.0 + align * 0.65) * float3(0.025, 0.012, 0.007);
    float3 s, c;
    sincos((p.x * kx + p.y * ky - t * frequency) * 6.2831853, s, c);
    const float3 gradient = c * amplitude * 6.2831853;
    float4 waves = float4(dot(gradient, kx), dot(gradient, ky), dot(s, amplitude), 0.0);
    swell_slope = dot(waves.xy, wind);
    prior_swell = 0.0;
    if (trail) {
        // Phase decreases with time. Add a quarter second of phase to
        // recover the earlier wind-facing slope and height of the long waves.
        const float3 lag = frequency * (6.2831853 * 0.25);
        const float3 prior_gradient = (c * cos(lag) - s * sin(lag)) * amplitude * 6.2831853;
        prior_swell.x = dot(prior_gradient, kx * wind.x + ky * wind.y);
        prior_swell.y = dot(s * cos(lag) + c * sin(lag), amplitude);
    }
    if (scene_motion.x == 0.0) { return waves; }

    const uint idx = NonUniformResourceIndex(uint(scene_motion.x));
    const float2 travel = scene_motion.zw * speed;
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

float3 cell_hash(float3 p) {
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
        const float clock = t * 1.60 + cell_hash(float3(cell, 0.0)).z;
        const float age = frac(clock);
        const float3 drop = cell_hash(float3(cell, floor(clock) + 1.0));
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

float3 liquid_pigment(uint style, bool custom, float scatter, float shallows)
{
    float3 dark = float3(0.003, 0.018, 0.054);
    float3 light = float3(0.023, 0.185, 0.219);
    float3 edge = float3(0.084, 0.331, 0.246);
    if (style == kGlacial) {
        dark = float3(0.011, 0.049, 0.088);
        light = float3(0.046, 0.46, 0.49);
        edge = float3(0.38, 0.86, 0.78);
    } else if (style == kSilt) {
        dark = float3(0.037, 0.022, 0.008);
        light = float3(0.24, 0.144, 0.048);
        edge = float3(0.49, 0.364, 0.16);
    } else if (style == kBlood) {
        dark = float3(0.012, 0.00009, 0.00014);
        light = float3(0.318, 0.0018, 0.003);
        edge = float3(0.46, 0.009, 0.009);
    } else if (style == kSlime) {
        dark = float3(0.004, 0.013, 0.001);
        light = float3(0.098, 0.285, 0.007);
        edge = float3(0.30, 0.53, 0.017);
    }

    // Preserve the contrast between deep water and the bank even for
    // colors whose strongest channel is absent in the original palette.
    const float3 pigment = lerp(lerp(dark, light, scatter), edge, shallows);
    return custom ? sc_emissive.rgb * max(pigment.r, max(pigment.g, pigment.b)) : pigment;
}

float3 slime_surface(float3 color, float2 p, float t, float footprint, float scum, float3 film, float3 lighting)
{
    color += lighting * film * (scum * scum);
    if (footprint >= 0.18) { return color; }

    // Each bubble stays inside one drifting cell. Fade unresolved bubbles
    // as the footprint grows to the largest bubble radius.
    const float2 coords = p * 0.95;
    const float3 seed = cell_hash(float3(floor(coords), 3.0));
    const float2 uv = frac(coords) - (0.22 + 0.56 * seed.xy);
    const float life = frac(seed.z + t * 0.55);
    const float radius = (0.053 + 0.135 * seed.z) * sin(life * 3.14159);
    const float dist = length(uv);
    const float aa = clamp(footprint * 1.22, 0.012, 0.12);
    const float envelope = smoothstep(0.33, 0.85, seed.x + 0.29 * scum)
        * smoothstep(0.05, 0.20, life) * (1.0 - smoothstep(0.84, 1.0, life))
        * (1.0 - smoothstep(0.065, 0.18, footprint));
    const float bubble = envelope * (1.0 - smoothstep(radius - aa, radius + aa, dist));
    const float rim = smoothstep(0.3 * radius, radius + 0.01, dist);
    const float flare = 1.0 - smoothstep(0.0, aa + 0.33 * radius, length(uv - radius * float2(0.44, 0.35)));
    const float3 highlight = film * (1.2 * rim) + (film + 0.4) * flare;
    return lerp(color, color * 0.37 + lighting * highlight, bubble);
}

// The long axis of the current is in world space, including across rotated
// tiles. Drift the broad bends more slowly than the hot material they carry.
float3 shade_flowing_lava(float2 p, float bank, bool custom)
{
    const float t = scene_motion.y;
    const float2 path = float2(0.4 * p.x - 0.92 * p.y, 0.92 * p.x + 0.4 * p.y);
    float4 bend = 0.0, body = 0.0, fold = 0.0, grain = 0.0;
    if (scene_motion.x > 0.0) {
        const uint idx = NonUniformResourceIndex(uint(scene_motion.x));
        bend = g_textures[idx].Sample(g_sampler,
            (path - float2(t * 0.13, 0.0)) * float2(0.009, 0.013)) * 2.0 - 1.0;
        const float2 q = path + float2(bend.z, bend.x) * float2(2.8, 2.1);
        body = g_textures[idx].Sample(g_sampler,
            (q - float2(t * 0.34, 0.0)) * float2(0.017, 0.041)) * 2.0 - 1.0;
        if (environment_weather.w >= 0.5) {
            const float2 r = q + float2(body.y, body.z) * float2(0.65, 0.49);
            fold = g_textures[idx].Sample(g_sampler,
                (r - float2(t * 0.52, 0.0)) * float2(0.039, 0.124)) * 2.0 - 1.0;
            grain = g_textures[idx].Sample(g_sampler,
                (r - float2(t * 0.40, 0.0) + fold.xy * 0.14) * float2(0.205, 0.49)) * 2.0 - 1.0;
        }
    } else {
        body.z = 0.24 * sin(path.y * 2.7 + sin(path.x - t * 0.5)) + 0.17 * sin(path.x * 1.6 - t);
    }
    const float cooling = 1.0 - smoothstep(0.0, 1.35, bank + 0.46 * body.z);
    const float heat = saturate(0.55 + 0.33 * bend.z + 0.38 * body.z + 0.20 * fold.z
        + 0.14 * grain.z + 0.055 * grain.w - cooling * 0.32);
    // Cooled ribbons stretch and break apart in the faster current.
    const float skin = 1.0 - smoothstep(0.11, 0.32, heat + 0.13 * fold.w + 0.06 * grain.y);
    const float stream = smoothstep(0.41, 0.88, heat);
    const float core = smoothstep(0.72, 1.0, heat);
    const float3 emission = custom
        ? sc_emissive.rgb * (0.12 + 2.7 * heat * heat + 4.5 * stream + 6.0 * core)
        : float3(0.14, 0.003, 0.0004) + float3(5.8, 0.105, 0.001) * heat * heat
            + float3(5.2, 0.53, 0.004) * stream * stream + float3(5.0, 1.55, 0.095) * core * core;
    return emission * (1.0 - 0.8 * cooling) * (1.0 - 0.90 * skin);
}

float3 shade_lava(PSInput input, float footprint, float bank, float scene_distance, bool custom)
{
    const float t = scene_motion.y * 0.145;
    const float2 p = input.world_pos.xy - t * float2(0.58, 0.64);
    const float2 path = float2(p.x + p.y, p.y - p.x) * 0.71;

    // Warp the crust with the shared wave map. The moving fissures are
    // analytic and still work if the texture is unavailable.
    float4 flow = 0.0, eddy = 0.0, grain = 0.0;
    if (scene_motion.x > 0.0) {
        const uint idx = NonUniformResourceIndex(uint(scene_motion.x));
        flow = g_textures[idx].Sample(g_sampler, path * float2(0.022, 0.044) - 0.014 * t) * 2.0 - 1.0;
        if (environment_weather.w >= 0.5) {
            const float2 uv = path * float2(0.056, 0.142) + flow.xy * 0.032 - float2(0.025, 0.0) * t;
            eddy = g_textures[idx].Sample(g_sampler, uv) * 2.0 - 1.0;
            grain = g_textures[idx].Sample(g_sampler, path * float2(0.224, 0.49) + eddy.xy * 0.06) * 2.0 - 1.0;
        }
    }
    const float2 field = path * float2(0.225, 0.42) + flow.xy * 0.39 + eddy.xy * 0.13 + grain.xy * 0.026;
    // Heat escapes at the boundary between the two closest crust cells.
    float nearest = 100.0, second = 100.0, seed = 0.0;
    [unroll]
    for (int i = 0; i < 9; ++i) {
        const float2 offset = float2(i % 3, i / 3) - 1.0;
        const float3 center = cell_hash(float3(floor(field) + offset, 0.15));
        const float2 delta = offset + 0.08 + 0.84 * center.xy - frac(field);
        const float d = dot(delta, delta);
        seed = d < nearest ? center.z : seed;
        second = min(second, max(d, nearest));
        nearest = min(nearest, d);
    }
    const float gap = sqrt(second) - sqrt(nearest);
    const float aa = clamp(footprint * 0.45, 0.015, 0.12);
    const float fissure = 1.0 - smoothstep(0.012, 0.055 + aa, gap);
    const float halo = 1.0 - smoothstep(0.01, 0.25, gap);
    const float heat = flow.z * 0.37 + eddy.z * 0.20 + grain.z * 0.055 + 0.047 * eddy.w + 0.055 * seed;
    const float hot = smoothstep(0.13, 0.63, heat + fissure * 0.30 + halo * 0.21);
    const float glow = saturate(halo * 0.52 + heat * 1.37 + 0.11);
    const float3 emission = custom
        ? sc_emissive.rgb * (5.5 * hot * hot + 12.0 * pow(hot, 8.0) + 0.43 * glow)
        : float3(5.5, 0.312, 0.004) * hot * hot + float3(12.0, 1.0, 0.025) * pow(hot, 8.0)
            + float3(0.43, 0.014, 0.0005) * glow;

    // Only cooled crust receives shadows. Molten rock remains visible
    // independently of the incident light, including underground.
    const float3 N = input.normal.z < 0.0 ? -input.normal : input.normal;
    const float3 L = normalize(-key_dir_intensity.xyz);
    const float visibility = scene_shadow_visibility(input.world_pos, N, L, scene_distance);
    const float3 direct = key_color.rgb * (key_dir_intensity.w * saturate(dot(N, L))
        * visibility * cloud_visibility(input.world_pos));
    const float3 crust = float3(0.034, 0.027, 0.032) * (ambient.rgb * 1.58 + direct * 0.58)
        * saturate(0.32 + 0.4 * seed + grain.z + 0.63 * grain.w);
    return crust + emission * (0.04 + 0.96 * smoothstep(0.0, 1.7, bank + flow.z * 0.98 + grain.z * 0.12));
}

float foam_density(float swell_slope, float crest, float detail, float bank,
    float wind, float breaker_strength, float footprint)
{
    // Break just ahead of the long crest. Short ripples interrupt the edge
    // without independently triggering a whitecap.
    const float face = swell_slope + 0.009 + detail * 0.014;
    const float ridge = 1.0 - smoothstep(0.001, 0.022, abs(face));
    const float breaker = breaker_strength * smoothstep(0.60, 0.93, crest) * ridge;

    // Let the wash spread as a swell meets the bank and recede in the trough.
    const float reach = max(0.10, 0.15 + wind * (0.28 + 0.70 * crest) + 0.22 * detail);
    const float wash = 1.0 - smoothstep(0.0, reach + min(footprint, 0.20), bank);
    return max(breaker, wash * (0.36 + wind * (0.30 + 0.40 * crest)));
}

float water_foam(float2 p, float4 waves, float density, float footprint, float quality)
{
    if (density <= 0.0) { return 0.0; }

    // Trace the zero crossings of the filtered crest texture to leave open
    // water between strands. Advect them with the same integrated wind.
    float breakup = waves.w * 0.40;
    const float nearby = 1.0 - smoothstep(0.020, 0.10, footprint);
    if (quality >= 0.5 && nearby > 0.0 && scene_motion.x > 0.0) {
        const uint idx = NonUniformResourceIndex(uint(scene_motion.x));
        const float2 drift = p - scene_motion.zw * 6.0 + waves.xy * 0.12;
        const float2 uv = float2(0.48 * drift.x - 0.36 * drift.y, 0.24 * drift.x + 0.32 * drift.y);
        const float mip = log2(max(1.0, footprint * 52.0));
        const float4 grain = g_textures[idx].SampleLevel(g_sampler, uv, mip) * 2.0 - 1.0;
        breakup += nearby * (0.22 - abs(grain.w) * 1.28 + grain.z * 0.38);
    }
    const float strands = smoothstep(0.20, 0.74, density * 0.64 + breakup);
    return (0.10 + 0.90 * strands) * smoothstep(0.0, 0.92, density);
}

float3 shade_water(PSInput input, float footprint, float bank, bool has_shore,
    float scene_distance, uint style, bool custom)
{
    const bool viscous = style == kBlood || style == kSlime;
    const float speed = style == kBlood ? 0.42 : (style == kSlime ? 0.22 : 1.0);
    const float t = scene_motion.y * speed;
    const float2 p = viscous ? input.world_pos.xy - float2(0.43, 0.56) * t : input.world_pos.xy;
    const float wind = saturate(environment_wind.z);
    const float2 direction = safe_wind_direction();
    const float rain = saturate(environment_atmosphere.z);
    const float snow = saturate(environment_atmosphere.w);
    const float cloud = saturate(environment_atmosphere.x);
    const float quality = environment_weather.w;
    const float breaker_strength = smoothstep(0.44, 0.98, wind);
    const bool trail = !viscous && quality >= 0.5 && breaker_strength > 0.0 && scene_motion.x > 0.0;
    float swell_slope;
    float2 prior_swell;
    const float4 waves = wind_waves(p, t, direction * wind, speed, footprint, quality,
        trail, swell_slope, prior_swell);
    const float exposed = smoothstep(0.1, 4.5, bank);
    const float damping = style == kBlood ? 0.52 : (style == kSlime ? 0.38 : 1.0);
    const float2 wave_slope = waves.xy * damping * lerp(0.92, 1.94, wind) * lerp(0.85, 1.0, exposed);
    float2 slope = wave_slope;
    float splash = 0.0;
    if (rain > 0.0 && quality >= 0.5 && footprint < 0.045) {
        const float2 ripple = rain_ripples(input.world_pos.xy, scene_motion.y, rain, footprint) * damping;
        slope += ripple;
        splash = dot(ripple, ripple);
    }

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
    const float3 tint = liquid_pigment(style, custom, scatter, shallows);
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
    float3 final_color = lerp(body, sky, viscous ? fresnel * 0.48 : fresnel);

    // Unresolved short waves scatter the sun across a wider lobe.
    const float3 spread = fwidth(R);
    const float width = 0.00022 + 0.0042 * roughness + min(0.012, 0.011 * dot(spread, spread) + footprint * 0.0035);
    const float lobe = width + 1.0 - alignment;
    const float sun = 0.0066 * width / (lobe * lobe);
    final_color += key_light * (sun * (1.0 - 0.85 * cloud) * (1.0 - bank_hit)) + local_specular;

    const float3 lighting = indirect + direct * visibility;
    if (!viscous) {
        float density = foam_density(swell_slope, crest, waves.w, bank, wind, breaker_strength, footprint);
        if (trail) {
            // Short waves break up older foam. Keep gaps between patches
            // and avoid brightening the fresh crest where they overlap.
            const float prior_crest = saturate(0.50 + prior_swell.y * 7.8);
            const float prior = foam_density(prior_swell.x, prior_crest, 0.0, bank, wind, breaker_strength, footprint);
            const float remnant = breaker_strength * saturate(0.55 + waves.w * 1.5);
            density = max(density, prior * remnant * 0.68);
        }
        const float foam = water_foam(p, waves, density, footprint, quality);
        return lerp(final_color, lighting * float3(0.84, 0.94, 1.0), saturate((foam + splash) * base.z));
    }

    // Keep the slower, thicker surface films on blood and slime.
    const float wash = 0.22 + 0.69 * wind + waves.z * 5.4 + waves.w * 0.23;
    const float line = 1.0 - smoothstep(0.0, max(wash, 0.12) + min(footprint, 0.26), bank);
    const float shore_foam = line * smoothstep(-0.36, 0.76, waves.w + 0.35 * wind);
    const float breaking = smoothstep(0.46, 1.0, wind) * smoothstep(0.62, 0.93, crest);
    const float whitecap = breaking * smoothstep(0.09, 0.30, dot(wave_slope, direction) + waves.w * 0.22);
    const float foam = saturate((shore_foam + whitecap + splash) * base.z);
    if (style == kBlood) {
        const float3 froth = custom ? sc_emissive.rgb * 0.19 : float3(0.19, 0.007, 0.004);
        const float eddy = saturate(crest + 0.2 * waves.w);
        const float clot = (1.0 - smoothstep(0.0, 1.2, bank)) * smoothstep(-0.25, 0.5, waves.w);
        return lerp(final_color, lighting * froth, foam) * lerp(0.58, 1.13, eddy) * (1.0 - 0.65 * clot);
    }

    const float3 froth = custom ? sc_emissive.rgb * 0.52 : float3(0.35, 0.52, 0.043);
    const float3 surface = lerp(final_color, lighting * froth, foam);
    const float scum = smoothstep(0.41, 0.78, 0.13 * waves.w + crest * 0.63 + 0.27 * (1.0 - exposed) + waves.x * 1.2);
    const float3 film = custom ? sc_emissive.rgb * 0.30 : float3(0.178, 0.296, 0.005);
    return slime_surface(surface * 0.68, p, t, footprint, scum, film, saturate(2.0 * lighting));
}

float4 main(PSInput input) : SV_Target {
    const float footprint = max(length(ddx(input.world_pos.xy)), length(ddy(input.world_pos.xy)));
    const bool has_shore = water_shore.w > 0.0 && abs(input.world_pos.z - water_shore.z) < 0.10;
    const float bank = has_shore ? shore_sample(input.world_pos.xy).x : 8.0;
    const float scene_distance = length(input.view_dir);
    const uint flags = uint(sc_emissive.w);
    const uint style = flags & 7u;
    const bool custom = (flags & kCustomColor) != 0u;
    // Draw-uniform selection keeps texture derivatives valid in both paths.
    float3 final_color;
    [branch]
    if (style == kFlowingLava) {
        final_color = shade_flowing_lava(input.world_pos.xy, bank, custom);
    } else if (style == kLava) {
        final_color = shade_lava(input, footprint, bank, scene_distance, custom);
    } else {
        final_color = shade_water(input, footprint, bank, has_shore, scene_distance, style, custom);
    }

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
