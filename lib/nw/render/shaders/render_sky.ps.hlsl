#include "scene_constants.inc.hlsl"
#include "sky_gradient.inc.hlsl"

struct PSInput {
    float4 position : SV_Position;
    float3 ray : TEXCOORD0;
};

float sky_noise(float2 p)
{
    const uint2 cell = asuint(int2(floor(p)));
    const float2 f = frac(p);
    const float2 u = f * f * (3.0 - 2.0 * f);
    // Hash the four shared lattice corners exactly. Floating-point offsets
    // before a sine hash can give the same corner two different values.
    const uint dx = 1597334677u;
    const uint dy = 3812015801u;
    uint4 corners = cell.x * dx + cell.y * dy + uint4(0u, dx, dy, dx + dy);
    corners ^= corners >> 16;
    corners *= 0x7feb352du;
    corners ^= corners >> 15;
    corners *= 0x846ca68bu;
    corners ^= corners >> 16;
    const float4 v = float4(corners >> 8) * (1.0 / 16777216.0);
    return lerp(lerp(v.x, v.y, u.x), lerp(v.z, v.w, u.x), u.y);
}

float4 main(PSInput input) : SV_Target
{
    const float3 ray = normalize(input.ray);
    const float cover = environment_atmosphere.x;
    const float3 sun = normalize(-key_dir_intensity.xyz);
    const float elevation = saturate(ray.z);
    float3 horizon;
    float3 sky = sky_gradient(elevation, horizon);
    const float cosine = saturate(dot(ray, sun));
    sky += key_color.rgb * key_dir_intensity.w * (0.3 * pow(cosine, 12) + 2.5 * pow(cosine, 900));
    if (cover > 0 && elevation > 0) {
        float2 p = ray.xy * (2.6 / (elevation + 0.15)) - scene_motion.zw;
        const float density = sky_noise(p) * 0.57 + sky_noise(p * 2.2) * 0.29 + sky_noise(p * 5.3) * 0.14;
        sky = sky_clouds(sky, horizon, elevation, density, cover);
    }
    return float4(pow(saturate(sky / (sky + 1.0)), 1.0 / 2.2), 1);
}
