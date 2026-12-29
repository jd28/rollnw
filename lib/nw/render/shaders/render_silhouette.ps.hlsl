// Depth-fail Fresnel silhouette pixel shader for occluded controlled characters.

#include "bindless_textures.inc.hlsl"
#include "scene_constants.inc.hlsl"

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

float4 main(PSInput input) : SV_Target {
    // Discard sole-level floor penetration (floor_cutoff_z in camera_occlusion_focus_floor.w
    // is feet.z + 0.5m, so floor_cutoff_z - 0.35 = feet.z + 0.15m) so slightly sunken NWN feet
    // on uneven cobblestones never tint blue during partial corner occlusion.
    if (camera_occlusion_params0.x > 0.5 && input.world_pos.z < (camera_occlusion_focus_floor.w - 0.35)) {
        discard;
    }

    apply_model_cutout(input.texcoord);

    // Uniform translucent silhouette fill (sRGB premultiplied alpha).
    // Paired with hardware stencil write-once (NotEqual -> Replace), every occluded
    // pixel across overlapping multi-part NWN character meshes blends exactly once
    // with zero double-blending or internal limb/joint seams.
    const float3 color = float3(0.38, 0.64, 0.96);
    const float alpha = 0.48;
    return float4(color * alpha, alpha);
}
