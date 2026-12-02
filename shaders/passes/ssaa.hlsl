Texture2D<float4> scene_linear : register(t0);
cbuffer OutputConstants : register(b5) {
    float4 output_settings; // 采样倍率、HDR标记、曝光，其余保留。
}

float4 FullscreenVS(uint id : SV_VertexID) : SV_POSITION {
    // 仅凭三个顶点ID生成覆盖屏幕的大三角形，省去专用四边形顶点缓冲。
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

// ACES拟合曲线，在线性场景降采样之后映射到显示范围，最终由sRGB视图编码。
float3 ToneMap(float3 linear_colour) {
    float3 x = max(linear_colour * output_settings.z, 0);
    return saturate((x * (2.51 * x + .03)) / (x * (2.43 * x + .59) + .14));
}

float4 ResolvePS(float4 position : SV_POSITION) : SV_TARGET {
    int2 p = int2(position.xy) * int(output_settings.x);
    float4 colour;

    if (output_settings.x > 1) {
        // 对应精确2×2内部像素：在线性光照值上平均，而不是平均已编码的sRGB值。
        float4 sum = scene_linear.Load(int3(p, 0)) + scene_linear.Load(int3(p + int2(1, 0), 0)) +
                     scene_linear.Load(int3(p + int2(0, 1), 0)) + scene_linear.Load(int3(p + int2(1, 1), 0));
        colour = sum * 0.25;
    } else {
        colour = scene_linear.Load(int3(p, 0));
    }
    // HDR值先降采样再曝光/ACES；sRGB编码由输出RTV完成，此处不再pow编码。
    if (output_settings.y > 0) {
        colour.rgb = ToneMap(colour.rgb);
    }

    return float4(colour.rgb, 1);
}
