[[vk::binding(1, 0)]] cbuffer PrecipitationConstants : register(b1) {
    float4x4 view_projection;
    float4 camera_time;
    float4 camera_right;
    float4 camera_up;
    float4 wind; // xy velocity fraction, active instance count, snow
    float4 tint; // display color, intensity
};

struct VSInput {
    float2 corner : POSITION;
    uint instance_id : SV_InstanceID;
};

struct VSOutput {
    float4 position : SV_Position;
    float3 shape : TEXCOORD0;
    float4 color : COLOR0;
};

float3 particle_seed(uint id)
{
    uint3 x = id * uint3(1597334677u, 3812015801u, 2798796415u) + uint3(23u, 67u, 97u);
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return float3(x >> 8) * (1.0 / 16777216.0);
}

VSOutput main(VSInput input)
{
    const bool snow = wind.w > 0.5;
    const float3 seed = particle_seed(input.instance_id + (snow ? 32768u : 0u));
    const float3 variation = particle_seed(input.instance_id + 65536u);
    const float t = camera_time.w;
    const float lifetime = (snow ? 6.0 : 1.35) * (0.82 + 0.36 * variation.y);
    const float age = frac(t / lifetime + variation.x);
    // Advect within one lifespan so a gust never repositions particles by
    // wind times total elapsed time. Fade before recycling the drop.
    const float3 velocity = float3(wind.xy * (snow ? 4.2 : 7.5), snow ? -1.55 : -13.5);
    float3 p = seed * 32.0 + velocity * ((age - 0.5) * lifetime);
    if (snow) {
        const float phase = age * 10.0 + variation.z * 6.28318;
        p.xy += float2(sin(phase), cos(phase * 1.4)) * 0.34;
    }
    // World-space periodic volume, with a spherical fade inside the seam.
    const float3 delta = frac((p - camera_time.xyz) / 32.0 + 0.5) * 32.0 - 16.0;
    const float distance = length(delta);
    float fade = smoothstep(0.7, 2.7, distance) * (1.0 - smoothstep(11.0, 15.9, distance));
    fade *= smoothstep(0.0, 0.13, min(age, 1.0 - age));
    fade *= saturate((wind.z - float(input.instance_id)) / max(1.0, wind.z * 0.06));

    const float3 right = camera_right.xyz;
    const float3 up = camera_up.xyz;
    const float size = 0.58 + 0.84 * variation.z;
    float3 vertex = camera_time.xyz + delta;
    float alpha;
    if (snow) {
        const float radius = (0.020 + distance * 0.00065) * size;
        float2 offset = input.corner.xy * radius;
        // A short downwind blur separates blowing snow from calm flakes.
        const float2 drift = float2(dot(velocity.xy, right.xy), dot(velocity.xy, up.xy));
        offset += drift * (dot(drift, input.corner) * 0.0013 * size);
        vertex += right * offset.x + up * offset.y;
        alpha = 0.94;
    } else {
        // Project the fall vector onto the camera plane. When looking
        // straight down a streak foreshortens into a small bead.
        const float2 fall = float2(dot(velocity, right), dot(velocity, up));
        const float2 axis = dot(fall, fall) > 1.0e-6 ? normalize(fall) : float2(0, 1);
        const float width = (0.005 + 0.0012 * distance) * size;
        const float half_length = width + lerp(0.008, 0.017, tint.a) * length(fall) * size;
        vertex += (right * axis.y - up * axis.x) * (input.corner.x * width)
            + (right * axis.x + up * axis.y) * (input.corner.y * half_length);
        alpha = 0.30 + 0.19 * tint.a;
    }

    VSOutput output;
    output.position = mul(view_projection, float4(vertex, 1));
    output.shape = float3(input.corner, wind.w);
    output.color = float4(tint.rgb, fade * alpha);
    return output;
}
