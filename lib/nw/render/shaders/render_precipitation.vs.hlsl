[[vk::binding(1, 0)]] cbuffer PrecipitationConstants : register(b1) {
    float4x4 view_projection;
    float4 camera_time;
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
    const float period = 26.0;
    const float t = camera_time.w;
    const float lifetime = (snow ? 5.0 : 1.6) * (0.82 + 0.36 * variation.y);
    const float age = frac(t / lifetime + variation.x);
    const float size = variation.z * variation.z;

    // Larger drops fall faster. Smaller flakes follow the air more closely.
    // Limit wind changes to one lifetime, even late in a long session.
    const float fall = snow ? lerp(0.75, 1.8, size) : lerp(7.5, 12.5, size);
    const float drift = snow ? lerp(5.0, 3.8, size) : lerp(5.8, 4.6, size);
    float3 velocity = float3(wind.xy * drift, -fall);
    float3 p = seed * period + velocity * ((age - 0.5) * lifetime);

    // Two travelling waves share a gust between neighbours. Integer cycles
    // across the repeat keep the flow continuous at volume boundaries.
    // Differentiate the offsets too so streaks point along the curved paths.
    const float2 k = float2(1.0, -1.0) * (6.2831853 / period);
    const float2 q = float2(1.0, 2.0) * (6.2831853 / period);
    const float2 phase = float2(dot(p.xy, k), dot(p.xy, q)) + t * float2(1.8, -1.3);
    const float2 rate = float2(dot(velocity.xy, k), dot(velocity.xy, q)) + float2(1.8, -1.3);
    const float2 along = wind.xy * (snow ? 0.80 : 0.48);
    const float2 across = float2(-wind.y, wind.x) * (snow ? 0.46 : 0.22);
    p.xy += along * sin(phase.x) + across * sin(phase.y);
    velocity.xy += along * (rate.x * cos(phase.x)) + across * (rate.y * cos(phase.y));

    float flutter = 1.0;
    if (snow) {
        const float angle = age * 11.0 + variation.z * 6.2831853;
        const float2 orbit = float2(sin(angle), cos(angle));
        p.xy += orbit * 0.20;
        velocity.xy += float2(orbit.y, -orbit.x) * (2.2 / lifetime);
        flutter = 0.65 + 0.35 * abs(orbit.y);
    }

    const float3 delta = frac((p - camera_time.xyz) / period + 0.5) * period - 0.5 * period;
    const float distance = length(delta);
    float fade = smoothstep(1.0, 3.2, distance) * (1.0 - smoothstep(9.0, 0.5 * period - 0.1, distance));
    fade *= smoothstep(0.0, 0.12, min(age, 1.0 - age));
    fade *= saturate((wind.z - float(input.instance_id)) / max(1.0, wind.z * 0.06));

    // Extrude in world space along the actual path. A head-on drop
    // foreshortens to a bead even at the edges of a perspective view.
    const float3 ray = delta / max(distance, 0.001);
    const float3 perpendicular = cross(ray, velocity);
    const float speed_sq = dot(perpendicular, perpendicular);
    const float3 side = speed_sq > 1.0e-6 ? perpendicular * rsqrt(speed_sq) : normalize(view_projection[0].xyz);
    const float3 tangent = cross(side, ray);
    const float radius = snow ? (0.006 + 0.014 * size) * flutter + 0.00135 * distance
                              : 0.003 + 0.004 * size + 0.0011 * distance;
    const float exposure = snow ? 0.005 : lerp(0.008, 0.013, tint.a);
    const float3 vertex = camera_time.xyz + delta + side * (input.corner.x * radius)
        + (tangent * radius + velocity * exposure) * input.corner.y;

    const float alpha = snow ? (0.46 + 0.43 * size) * flutter : 0.27 + 0.21 * size;
    VSOutput output;
    output.position = mul(view_projection, float4(vertex, 1));
    output.shape = float3(input.corner, wind.w);
    output.color = float4(tint.rgb, fade * alpha);
    return output;
}
