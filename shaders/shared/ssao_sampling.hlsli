// 主场景与 AO 调试视图共用，保持采样和资源绑定约定一致。
cbuffer SsaoLighting : register(b1) {
    float4 ssao_screen; // 全分辨率宽度倒数、高度倒数、强度、启用标记。
    float4 ssao_guide;  // 半径、保边深度尺度，其余分量保留。
};

Texture2D<float> ambient_visibility : register(t2);
Texture2D<float4> ambient_geometry : register(t3); // xyz为视空间法线，w为视空间线性深度。
SamplerState ambient_point : register(s2);

float ReadAmbientVisibility(float2 pixel_position) {
    // PS像素位置先换UV，再从半分辨率AO重建；不是按同一整数像素直接索引。
    if (ssao_screen.w < 0.5) {
        return 1;
    }

    float2 uv = pixel_position * ssao_screen.xy;
    float4 center = ambient_geometry.SampleLevel(ambient_point, uv, 0);

    if (center.w <= 0) {
        return 1;
    }

    uint width;
    uint height;
    ambient_visibility.GetDimensions(width, height);
    float2 p = uv * float2(width, height) - 0.5;
    int2 base = int2(floor(p));
    float2 fraction = frac(p);
    float visibility = 0;
    float total = 0;
    // 半分辨率向全分辨率重建也保边，避免简单双线性跨越物体轮廓。
    [unroll]
    for (int y = 0; y < 2; ++y) {
        [unroll]
        for (int x = 0; x < 2; ++x) {
            int2 q = clamp(base + int2(x, y), int2(0, 0), int2(width - 1, height - 1));
            float2 sample_uv = (float2(q) + 0.5) / float2(width, height);
            float4 neighbor = ambient_geometry.SampleLevel(ambient_point, sample_uv, 0);
            float weight = (x ? fraction.x : 1 - fraction.x) * (y ? fraction.y : 1 - fraction.y);
            weight *= neighbor.w > 0 ? exp(-abs(center.w - neighbor.w) / ssao_guide.y) : 0;
            weight *= pow(saturate(dot(center.xyz, neighbor.xyz)), 8);
            visibility += ambient_visibility.Load(int3(q, 0)) * weight;
            total += weight;
        }
    }

    return total > 0.00001 ? saturate(visibility / total) : 1;
}

float AmbientMultiplier(float2 pixel_position) {
    // strength=0时返回1（不遮蔽）；它只调环境光，不把直接主光一并压黑。
    return lerp(1, ReadAmbientVisibility(pixel_position), ssao_screen.z);
}
