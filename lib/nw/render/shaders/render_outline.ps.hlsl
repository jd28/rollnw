#include "bindless_textures.inc.hlsl"
#include "model_draw_constants.inc.hlsl"
#include "model_cutout.inc.hlsl"

float4 main(float2 texcoord : TEXCOORD0) : SV_Target {
    apply_model_cutout(texcoord);
    return float4(1.0, 0.055, 0.018, 1.0);
}
