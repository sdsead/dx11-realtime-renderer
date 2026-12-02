#include "../shared/ssao_sampling.hlsli"
#include "../shared/skinning.hlsli"

cbuffer GeometryConstants : register(b0) {
    float4x4 geometry_world_view_projection;
    float4x4 geometry_world_view;
    float4x4 geometry_normal_view;
    float4 geometry_alpha_options;
};

cbuffer SsaoEvaluation : register(b2) {
    float4x4 ao_projection;
    float4x4 ao_inverse_projection;
    float4 ao_kernel[16];
    float4 ao_settings;   // 采样半径、深度偏差、AO宽度倒数、AO高度倒数。
    float4 ao_dimensions; // 全分辨率宽度、高度、保边深度尺度、保留分量。
};

Texture2D<float4> normal_depth : register(t0);
Texture2D<float> raw_visibility : register(t1);
SamplerState geometry_point : register(s0);
Texture2D<float4> geometry_alpha : register(t4);
SamplerState geometry_alpha_sampler : register(s1);

struct GeometryInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
};

struct GeometryOutput {
    float4 position : SV_POSITION;
    float3 view_normal : TEXCOORD0;
    float view_depth : TEXCOORD1;
    float2 uv : TEXCOORD2;
};

struct SkinnedGeometryInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    uint4 joints : BLENDINDICES;
    float4 weights : BLENDWEIGHT;
};

GeometryOutput GeometryVS(GeometryInput input) {
    GeometryOutput output;
    output.position = mul(float4(input.position, 1), geometry_world_view_projection);
    output.view_normal = mul(input.normal, (float3x3)geometry_normal_view);
    output.view_depth = mul(float4(input.position, 1), geometry_world_view).z;
    output.uv = input.uv;
    return output;
}

GeometryOutput SkinGeometryVS(SkinnedGeometryInput input) {
    GeometryInput posed;
    SkinVertex(input.position, input.normal, input.joints, input.weights, posed.position, posed.normal);
    posed.uv = input.uv;
    return GeometryVS(posed);
}

float4 GeometryPS(GeometryOutput input) : SV_TARGET {
    // 存“视空间法线+线性Z”，不是硬件深度缓冲中经过投影的非线性深度。
    if (geometry_alpha_options.x > 0) {
        clip(geometry_alpha.Sample(geometry_alpha_sampler, input.uv).a - geometry_alpha_options.y);
    }

    return float4(normalize(input.view_normal), input.view_depth);
}

struct FullscreenOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

FullscreenOutput FullscreenVS(uint id : SV_VertexID) {
    FullscreenOutput output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return output;
}

float3 ReconstructPosition(float2 uv, float view_depth) {
    // 用逆投影求该像素的视线，再按已知线性Z缩放，恢复视空间位置。
    float4 h = mul(float4(uv * float2(2, -2) + float2(-1, 1), 1, 1), ao_inverse_projection);
    float3 ray = h.xyz / h.w;
    return ray * (view_depth / ray.z); // 当前左手系：相机前方Z为正。
}

float SsaoPS(FullscreenOutput input) : SV_TARGET {
    int2 center_pixel = clamp(int2(input.uv * ao_dimensions.xy), int2(0, 0), int2(ao_dimensions.xy) - 1);
    float2 center_uv = (float2(center_pixel) + 0.5) / ao_dimensions.xy;
    float4 geometry = normal_depth.Load(int3(center_pixel, 0));

    if (geometry.w <= 0) {
        return 1;
    }

    float3 position = ReconstructPosition(center_uv, geometry.w);
    float3 normal = normalize(geometry.xyz);
    // 每4×4像素平铺一个固定旋转模式，打散采样条带；这里不使用逐帧随机数。
    float2 tile = fmod(floor(input.position.xy), 4);
    float angle = frac(sin(dot(tile, float2(12.9898, 78.233))) * 43758.5453) * 6.2831853;
    float3 rotation = float3(cos(angle), sin(angle), 0);
    float3 tangent = rotation - normal * dot(rotation, normal);

    if (dot(tangent, tangent) < 0.0001) {
        tangent = cross(normal, abs(normal.z) < 0.9 ? float3(0, 0, 1) : float3(0, 1, 0));
    }

    tangent = normalize(tangent);
    // 切线、副切线、法线构成局部基，把统一采样核转到当前表面的朝外半球。
    float3 bitangent = cross(normal, tangent);
    float occlusion = 0;
    [unroll] for (int i = 0; i < 16; ++i) {
        float3 direction = tangent * ao_kernel[i].x + bitangent * ao_kernel[i].y + normal * ao_kernel[i].z;
        float3 candidate = position + direction * ao_settings.x;
        float4 clip = mul(float4(candidate, 1), ao_projection);

        if (clip.w <= 0) {
            continue;
        }

        float2 uv = clip.xy / clip.w * float2(0.5, -0.5) + 0.5;
        if (any(uv < 0) || any(uv > 1)) {
            continue;
        }

        int2 sample_pixel = clamp(int2(uv * ao_dimensions.xy), int2(0, 0), int2(ao_dimensions.xy) - 1);
        float2 sample_uv = (float2(sample_pixel) + 0.5) / ao_dimensions.xy;
        float4 observed = normal_depth.Load(int3(sample_pixel, 0));
        float depth = observed.w;

        if (depth <= 0) {
            continue;
        }
        // 深度记录在该全分辨率像素中心，而candidate投影在像素内部。
        // 用邻点切平面将深度对齐到candidate射线，避免斜平面采样错位自遮蔽。
        float3 surface = ReconstructPosition(sample_uv, depth);
        float denominator = dot(observed.xyz, candidate / candidate.z);

        if (abs(denominator) > 0.0001) {
            float aligned_depth = dot(observed.xyz, surface) / denominator;
            if (aligned_depth > 0) {
                depth = aligned_depth;
            }
        }

        float range_weight = smoothstep(0, 1, ao_settings.x / max(abs(position.z - depth), 0.0001));
        // 相机前方+Z：屏幕记录的表面比候选点近，说明候选方向可能被挡。
        // bias减少自遮挡；范围权重抑制远处无关表面。屏幕外/被遮住的几何不可知。
        occlusion += (depth < candidate.z - ao_settings.y ? 1 : 0) * range_weight;
    }

    return saturate(1 - occlusion / 16);
}

float BlurPS(FullscreenOutput input) : SV_TARGET {
    // 5×5保边滤波同时参考距离、深度和法线，避免普通模糊把AO抹过物体轮廓。
    float4 center = normal_depth.SampleLevel(geometry_point, input.uv, 0);
    if (center.w <= 0) {
        return 1;
    }

    float visibility = 0;
    float total = 0;
    [unroll]
    for (int y = -2; y <= 2; ++y) {
        [unroll]
        for (int x = -2; x <= 2; ++x) {
            float2 uv = input.uv + float2(x, y) * ao_settings.zw;
            if (any(uv < 0) || any(uv > 1)) {
                continue;
            }

            float4 neighbor = normal_depth.SampleLevel(geometry_point, uv, 0);
            if (neighbor.w <= 0) {
                continue;
            }

            float weight = exp(-float(x * x + y * y) / 4);
            weight *= exp(-abs(center.w - neighbor.w) / ao_dimensions.z);
            weight *= pow(saturate(dot(center.xyz, neighbor.xyz)), 8);
            visibility += raw_visibility.SampleLevel(geometry_point, uv, 0) * weight;
            total += weight;
        }
    }

    return total > 0.00001 ? saturate(visibility / total) : 1;
}

float4 DebugPS(FullscreenOutput input) : SV_TARGET {
    float value = ReadAmbientVisibility(input.position.xy);
    return float4(value, value, value, 1);
}
