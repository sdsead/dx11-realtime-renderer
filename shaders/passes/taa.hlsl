Texture2D<float4> scene_color : register(t0);
Texture2D<float4> motion_data : register(t1);
Texture2D<float2> current_guide : register(t2);
Texture2D<float4> history_color : register(t3);
Texture2D<float2> history_guide : register(t4);
Texture2D<float4> rejection_mask : register(t5);
SamplerState linear_clamp : register(s0);
SamplerState point_clamp : register(s1);
cbuffer TaaConstants : register(b7) {
    float4 screen;   // 宽高、宽高倒数。
    float4 jitter;   // 当前投影抖动的UV偏移、历史有效标记。
    float4 settings; // 历史权重、相对深度容差、邻域裁剪开关、调试模式。
};

struct Vertex {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

Vertex FullscreenVS(uint id : SV_VertexID) {
    Vertex output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return output;
}

float3 ToYCoCg(float3 c) {
    return float3(dot(c, float3(.25, .5, .25)), .5 * c.r - .5 * c.b, -.25 * c.r + .5 * c.g - .25 * c.b);
}

float3 FromYCoCg(float3 c) {
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

struct Result {
    float4 color : SV_TARGET0;
    float2 guide : SV_TARGET1;
    float4 rejection : SV_TARGET2;
};

Result ResolvePS(Vertex input) {
    // 输出和历史都在去抖动网格；当前图像需在uv+jitter处重建。
    // 速度不含抖动，因此historyUV=uv-velocity，不重复加前帧抖动偏移。
    float2 current_uv = input.uv + jitter.xy;
    int2 p = clamp(int2(current_uv * screen.xy), int2(0, 0), int2(screen.xy) - 1);
    float4 motion = motion_data.Load(int3(p, 0));
    float2 guide = current_guide.Load(int3(p, 0));
    float3 current = scene_color.SampleLevel(linear_clamp, current_uv, 0).rgb;
    float2 history_uv = input.uv - motion.xy;
    bool inside = all(history_uv >= screen.zw * .5) && all(history_uv <= 1 - screen.zw * .5);
    bool valid = jitter.z > .5 && motion.w > .5 && guide.x > 0 && motion.z > 0 && inside;
    float2 previous = history_guide.SampleLevel(point_clamp, history_uv, 0);
    bool same_object = abs(previous.y - guide.y) < .25;
    bool same_depth = abs(previous.x - motion.z) <= max(.01, motion.z * settings.y);
    valid = valid && same_object && same_depth;
    float3 history = history_color.SampleLevel(linear_clamp, history_uv, 0).rgb;

    if (settings.z > .5) {
        float3 low = float3(1e20, 1e20, 1e20);
        float3 high = -low;
        [unroll]
        for (int y = -1; y <= 1; ++y) {
            [unroll]
            for (int x = -1; x <= 1; ++x) {
                int2 q = clamp(p + int2(x, y), int2(0, 0), int2(screen.xy) - 1);
                float3 color = ToYCoCg(scene_color.Load(int3(q, 0)).rgb);
                low = min(low, color);
                high = max(high, color);
            }
        }

        history = FromYCoCg(clamp(ToYCoCg(history), low, high));
    }

    float speed = length(motion.xy * screen.xy);
    float weight = valid ? settings.x * lerp(1, .65, saturate(speed / 24)) : 0;
    Result output;
    output.color = float4(max(lerp(current, history, weight), 0), 1);
    output.guide = guide;
    // 绿为接受、红为深度/身份拒绝、蓝为背景/初始帧/越界；alpha保存有效历史权重。
    output.rejection = float4(!valid && jitter.z > .5 && guide.x > 0 && inside ? 1 : 0, valid ? 1 : 0,
                              jitter.z < .5 || guide.x <= 0 || !inside ? 1 : 0, weight);
    return output;
}

float4 DebugPS(Vertex input) : SV_TARGET {
    int2 p = clamp(int2(input.uv * screen.xy), int2(0, 0), int2(screen.xy) - 1);
    if (settings.w < 1.5) {
        float4 motion = motion_data.Load(int3(p, 0));
        return float4(.5 + motion.x * screen.x / 32, .5 - motion.y * screen.y / 32, motion.w > .5 ? .25 : 0,
                      1);
    }

    if (settings.w < 2.5) {
        float z = current_guide.Load(int3(p, 0)).x;
        return float4((z > 0 ? 1 / (1 + z * .2) : 0).xxx, 1);
    }

    return float4(rejection_mask.Load(int3(p, 0)).rgb, 1);
}
