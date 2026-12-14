// NWN water vertex shader.

#include "scene_constants.inc.hlsl"
#include "model_draw_constants.inc.hlsl"

struct VSInput {
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float2 texcoord : TEXCOORD0;
    float4 tangent  : TANGENT;
};

struct VSOutput {
    float4 position  : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal    : TEXCOORD1;
    float2 texcoord  : TEXCOORD2;
    float3 view_dir  : TEXCOORD3;
    float view_depth  : TEXCOORD4;
};

VSOutput main(VSInput input) {
    // Neighboring tiles can have different tessellations, down to a single
    // 10 m quad. Keep the shoreline fixed and evaluate all slopes per pixel.
    const float4 world_pos = mul(draw_model, float4(input.position, 1.0));
    const float4 view_pos = mul(view, world_pos);
    const float3 normal = mul((float3x3)draw_normal_matrix, input.normal);

    VSOutput output;
    output.world_pos = world_pos.xyz;
    output.position = mul(projection, view_pos);
    output.normal = dot(normal, normal) > 1.0e-8 ? normalize(normal) : float3(0.0, 0.0, 1.0);
    output.texcoord = input.texcoord;
    output.view_dir = camera_pos.xyz - world_pos.xyz;
    output.view_depth = -view_pos.z;
    return output;
}
