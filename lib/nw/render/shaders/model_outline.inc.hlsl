// One instance per screen-space offset. Normal opaque drawing covers the interior
// after all parts have been expanded, leaving no seams at joints.
#include "scene_constants.inc.hlsl"
#include "model_draw_constants.inc.hlsl"
#ifdef OUTLINE_SKINNED
[[vk::binding(3, 0)]] StructuredBuffer<float4x4> g_bones : register(t3, space0);
#include "skinning.inc.hlsl"
#endif

struct VSInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 texcoord : TEXCOORD0;
    float4 tangent : TANGENT;
#ifdef OUTLINE_SKINNED
    uint4 joint_indices : BLENDINDICES;
    float4 joint_weights : BLENDWEIGHT;
#endif
};

struct VSOutput {
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
    nointerpolation float opacity : TEXCOORD1;
};

VSOutput main(VSInput input, uint instance_id : SV_InstanceID) {
    static const float2 offsets[8] = {
        float2(2, 0), float2(-2, 0), float2(0, 2), float2(0, -2),
        float2(1.414, 1.414), float2(-1.414, 1.414), float2(1.414, -1.414), float2(-1.414, -1.414)
    };
    float4 local = float4(input.position, 1.0);
#ifdef OUTLINE_SKINNED
    local = mul(blend_bone_matrices(g_bones, input.joint_indices, input.joint_weights), local);
#endif
    VSOutput output;
    output.position = mul(projection, mul(view, mul(draw_model, local)));
    float2 offset = offsets[instance_id & 7];
    output.opacity = sc_emissive.a;
    if (sc_emissive.a < 1.0) {
        // Rotate each ring by another 11.25 degrees. The first two columns
        // are (cos, sin) times the radius in two-pixel units, the third
        // attenuates opacity toward the outside of the halo.
        static const float3 rings[4] = {
            float3(1.5, 0.0, 1.0), float3(3.433, 0.683, 0.75),
            float3(6.005, 2.487, 0.45), float3(8.731, 5.833, 0.18)
        };
        float3 ring = rings[instance_id >> 3];
        offset = (offset * ring.x + float2(-offset.y, offset.x) * ring.y)
            * clamp(forward_plus_viewport.w / 900.0, 0.55, 2.0);
        output.opacity *= ring.z;
    }
    output.position.xy += offset * (2.0 * output.position.w) / max(forward_plus_viewport.zw, 1.0);
    output.texcoord = input.texcoord;
    return output;
}
