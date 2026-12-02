#include "../shared/shading_common.hlsli"
#include "../shared/skinning.hlsli"

struct VertexInput {
    float3 position : POSITION;
    float3 color : COLOR;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
};

struct SkinnedInput {
    float3 position : POSITION;
    float3 color : COLOR;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    uint4 joints : BLENDINDICES;
    float4 weights : BLENDWEIGHT;
};

VertexInput Deform(SkinnedInput input) {
    VertexInput output;
    SkinVertex(input.position, input.normal, input.joints, input.weights, output.position, output.normal);
    output.color = input.color;
    output.uv = input.uv;
    return output;
}

VertexOutput VSMain(VertexInput input) {
    // 只输出齐次裁剪坐标，不在VS手动除w，留给GPU裁剪和透视正确插值。
    // 世界位置/法线另行输出，供所有可替换材质PS计算光照。
    VertexOutput output;
    output.position = mul(float4(input.position, 1.0f), world_view_projection);
    output.color = input.color;
    output.world_position = mul(float4(input.position, 1.0f), world).xyz;
    output.world_normal = normalize(mul(input.normal, (float3x3)normal_matrix));
    output.uv = input.uv;
    return output;
}

struct CutoutOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

CutoutOutput ShadowVS(VertexInput input) {
    // 阴影Pass的world_view_projection来自光源，而不是主相机。
    CutoutOutput output;
    output.position = mul(float4(input.position, 1), world_view_projection);
    output.uv = input.uv;
    return output;
}

void ShadowPS(CutoutOutput input) {
    // 不需要输出颜色，但镂空发片仍须丢弃透明片元，才能留下正确的深度轮廓。
    if (texture_options.z > 0) {
        clip(alpha_texture.Sample(color_sampler, input.uv).a - texture_options.w);
    }
}

CutoutOutput OutlineVS(VertexInput input) {
    // 膨胀外壳与C++的正面剔除配合形成轮廓；宽度是模型空间量，不是固定像素。
    CutoutOutput output;
    output.position = mul(float4(input.position + input.normal * effects.w, 1), world_view_projection);
    output.uv = input.uv;
    return output;
}

float4 OutlinePS(CutoutOutput input) : SV_TARGET {
    if (texture_options.z > 0) {
        clip(alpha_texture.Sample(color_sampler, input.uv).a - texture_options.w);
    }

    return float4(0.012, 0.018, 0.025, 1);
}
// 三个Pass共用Deform，确保主画面、阴影和描边看到同一份骨骼变形。
VertexOutput SkinVSMain(SkinnedInput input) {
    return VSMain(Deform(input));
}

CutoutOutput SkinShadowVS(SkinnedInput input) {
    return ShadowVS(Deform(input));
}

CutoutOutput SkinOutlineVS(SkinnedInput input) {
    return OutlineVS(Deform(input));
}
