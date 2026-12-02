#ifndef SHADING_COMMON_HLSLI
#define SHADING_COMMON_HLSLI
#include "../shared/ssao_sampling.hlsli"

// 与C++ D3D11Renderer.cpp的SceneConstants按字段、顺序和打包对应。
// b表示常量缓冲，t表示纹理等只读资源，s表示采样器；槽位由C++显式绑定。
cbuffer SceneConstants : register(b0) {
    float4x4 world;
    float4x4 world_view_projection;
    float4 camera_position;
    float4 light_direction;
    float4 material_color;
    float4 texture_options; // UV调试覆盖、颜色贴图混合、alpha裁剪开关、裁剪阈值。
    float4x4 light_view_projection;
    float4x4 normal_matrix;
    float4 effects;
    float4 specular_settings; // RGB为Ks乘全局高光强度，W为Ns（Blinn高光指数）。
    float4 studio_shade;      // RGB为阴影颜色；W为模式：0原光照、1角色光照、2贴图颜色层。
    float4 studio_light;      // RGB为主光颜色，W为主光强度。
    float4 studio_params;     // 明暗阈值、过渡柔和度、补光强度、边缘光强度。
};

Texture2D color_texture : register(t0);
SamplerState color_sampler : register(s0);
Texture2D shadow_texture : register(t1);
SamplerComparisonState shadow_sampler : register(s1);
Texture2D alpha_texture : register(t4);

struct VertexOutput {
    // VS输出position时它是齐次裁剪坐标；到PS时SV_POSITION已是屏幕像素坐标。
    // world_position/normal/uv等属性经光栅化插值后传入PS，法线还需再归一化。
    float4 position : SV_POSITION;
    float3 color : COLOR;
    float3 world_position : TEXCOORD0;
    float3 world_normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
};

// 所有材质策略共用相同的顶点输出、常量和资源槽位。
void ClipMaterial(VertexOutput input) {
    // clip负值会丢弃当前片元：这是二值镂空，不是半透明混合。
    if (texture_options.z > 0) {
        clip(alpha_texture.Sample(color_sampler, input.uv).a - texture_options.w);
    }
}

float3 ReadAlbedo(VertexOutput input) {
    float3 base_color = material_color.rgb * input.color;
    float3 texel = color_texture.Sample(color_sampler, input.uv).rgb;
    // 普通贴图和调试贴图路径都只乘一次顶点颜色。
    float3 albedo = lerp(base_color, base_color * texel, saturate(texture_options.y));
    return lerp(albedo, texel * input.color, saturate(texture_options.x));
}

// 仅表达表面属性，不包含任何具体光照模型的结果，也不负责Alpha裁剪。
struct SurfaceData {
    float3 albedo;
    float3 normal;
    float3 world_position;
    float3 view_direction;
};

SurfaceData ReadSurface(VertexOutput input) {
    // 光照用的位置、法线、观察方向统一在世界空间，不要混用模型/视空间向量。
    SurfaceData surface;
    surface.albedo = ReadAlbedo(input);
    surface.normal = normalize(input.world_normal);
    surface.world_position = input.world_position;
    surface.view_direction = normalize(camera_position.xyz - input.world_position);
    return surface;
}

float ReadShadow(float3 position) {
    // 世界位置变换到光源裁剪空间，除w后映射到纹理UV（屏幕Y方向相反）。
    // DX11投影深度本来就在[0,1]，不再对Z做[-1,1]到[0,1]的重映射。
    float visibility = 1;
    float4 light_position = mul(float4(position, 1), light_view_projection);
    float3 projected = light_position.xyz / light_position.w;
    float2 shadow_uv = projected.xy * float2(0.5, -0.5) + 0.5;

    if (effects.y > 0 && projected.z > 0 && projected.z < 1 && all(shadow_uv >= 0) && all(shadow_uv <= 1)) {
        visibility = 0;
        // 3×3 PCF平均的是深度比较结果，所得visibility是可见比例，不是深度。
        // 2048对应C++阴影图尺寸；小bias减少表面对自身的错误遮挡。
        [unroll]
        for (int y = -1; y <= 1; ++y) {
            [unroll]
            for (int x = -1; x <= 1; ++x) {
                visibility += shadow_texture.SampleCmpLevelZero(
                    shadow_sampler, shadow_uv + float2(x, y) / 2048.0, projected.z - 0.0005);
            }
        }

        visibility /= 9;
    }

    return visibility;
}
#endif
