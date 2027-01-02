#include "bindless_textures.inc.hlsl"
#include "model_draw_constants.inc.hlsl"
#include "model_cutout.inc.hlsl"

float4 main(float2 texcoord : TEXCOORD0, nointerpolation float opacity : TEXCOORD1) : SV_Target {
    apply_model_cutout(texcoord);
    return float4(sc_emissive.rgb * opacity, opacity);
}
