#include "scene_constants.inc.hlsl"

struct VSOutput {
    float4 position : SV_Position;
    float3 ray : TEXCOORD0;
};

VSOutput main(float2 position : POSITION)
{
    VSOutput output;
    // Draw only samples still at clear depth. Ignore camera translation.
    output.position = float4(position, 1, 1);
    float2 xy = position / float2(projection[0][0], projection[1][1]);
    if (projection[3][3] > 0.5) xy = 0;
    output.ray = mul(float3(xy, -1), (float3x3)view);
    return output;
}
