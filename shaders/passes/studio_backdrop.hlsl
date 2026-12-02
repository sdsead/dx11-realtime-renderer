cbuffer BackdropSettings : register(b2) {
    float4 inverse_size;
};

float4 BackdropVS(uint id : SV_VertexID) : SV_POSITION {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 BackdropPS(float4 position : SV_POSITION) : SV_TARGET {
    // 用屏幕位置生成柔和亮斑，不采样模型贴图，也不参与场景遮挡或投影阴影。
    float2 uv = position.xy * inverse_size.xy;
    float2 offset = (uv - float2(.5, .42)) * float2(1.3, 1);
    float glow = exp(-dot(offset, offset) * 5);
    // 使用线性颜色，与人物一起经过降采样并编码到同一个sRGB输出。
    float3 colour = lerp(float3(.018, .030, .055), float3(.15, .20, .24), glow);
    return float4(colour, 1);
}
