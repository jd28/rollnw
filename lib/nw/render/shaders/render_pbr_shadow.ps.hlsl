// Depth-only shadow pixel shader for common PBR model primitives.

#include "bindless_textures.inc.hlsl"

#include "model_draw_constants.inc.hlsl"

struct PSInput {
    float4 position   : SV_Position;
    float3 world_pos  : TEXCOORD0;
    float3 normal     : TEXCOORD1;
    float2 texcoord   : TEXCOORD2;
    float3 view_dir   : TEXCOORD3;
    float3 tangent    : TEXCOORD4;
    float3 bitangent  : TEXCOORD5;
    float view_depth   : TEXCOORD6;
};

#include "model_cutout.inc.hlsl"

void main(PSInput input) {
    apply_model_cutout(input.texcoord);
}
