struct PSInput {
    float4 position : SV_Position;
    float3 shape : TEXCOORD0;
    float4 color : COLOR0;
};

float4 main(PSInput input) : SV_Target
{
    const float2 p = input.shape.xy;
    const float flake = 1.0 - smoothstep(0.10, 1.0, dot(p, p));
    const float streak = saturate(1.0 - abs(p.x)) * saturate(1.0 - p.y * p.y);
    const float alpha = input.color.a * lerp(streak, flake, input.shape.z);
    return float4(input.color.rgb * alpha, alpha);
}
