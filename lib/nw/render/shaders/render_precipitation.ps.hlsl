struct PSInput {
    float4 position : SV_Position;
    float3 shape : TEXCOORD0;
    float4 color : COLOR0;
};

float4 main(PSInput input) : SV_Target
{
    const float2 p = input.shape.xy;
    const float flake = 1.0 - smoothstep(0.0, 1.0, dot(p, p));
    // Positive Y is the leading end. Leave a soft, tapering trail behind it.
    const float across = saturate(1.0 - abs(p.x) * (1.1 - 0.32 * p.y));
    const float streak = across * saturate(1.0 - p.y * p.y) * (0.84 + 0.56 * p.y);
    const float alpha = input.color.a * lerp(streak, flake, input.shape.z);
    return float4(input.color.rgb * alpha, alpha);
}
