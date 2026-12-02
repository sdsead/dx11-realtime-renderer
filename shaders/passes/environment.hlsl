#include "../shared/pbr_sampling.hlsli"
cbuffer BakeConstants : register(b6) {
    float4 bake;
}; // face, roughness, width, height
float4 FullscreenVS(uint id : SV_VertexID) : SV_POSITION {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

float3 FaceDirection(float2 position) {
    float2 uv = position / bake.zw * 2 - 1;
    uint face = (uint)bake.x;

    if (face == 0) {
        return normalize(float3(1, -uv.y, -uv.x));
    }

    if (face == 1) {
        return normalize(float3(-1, -uv.y, uv.x));
    }

    if (face == 2) {
        return normalize(float3(uv.x, 1, uv.y));
    }

    if (face == 3) {
        return normalize(float3(uv.x, -1, -uv.y));
    }

    if (face == 4) {
        return normalize(float3(uv.x, -uv.y, 1));
    }

    return normalize(float3(-uv.x, -uv.y, -1));
}
// 自制、线性HDR摄影棚：宽顶光+暖主软箱+冷侧软箱，无第三方素材。
float3 StudioRadiance(float3 d) {
    float sky = smoothstep(-.5, .85, d.y);
    float3 base = lerp(float3(.055, .045, .035), float3(.32, .38, .48), sky);
    float key = pow(saturate(dot(d, normalize(float3(-.65, .65, -.45)))), 32);
    float side = pow(saturate(dot(d, normalize(float3(.8, .25, .4)))), 64);
    float top = pow(saturate(d.y), 8);
    return base + float3(4.0, 3.7, 3.2) * key + float3(1.4, 1.8, 2.5) * side + float3(.55, .6, .7) * top;
}

float4 IrradiancePS(float4 position : SV_POSITION) : SV_TARGET {
    float3 n = FaceDirection(position.xy);
    float3 sum = 0;
    // 余弦重要性采样：均值直接得到E/pi，材质侧不再除一次pi。
    [loop] for (uint i = 0; i < 256; ++i) {
        float2 xi = Hammersley(i, 256);
        float phi = 2 * PBR_PI * xi.x;
        float r = sqrt(xi.y);
        sum += StudioRadiance(ToWorld(float3(r * cos(phi), r * sin(phi), sqrt(1 - xi.y)), n));
    }

    return float4(sum / 256, 1);
}

float4 PrefilterPS(float4 position : SV_POSITION) : SV_TARGET {
    float3 n = FaceDirection(position.xy);
    if (bake.y < .001) {
        return float4(StudioRadiance(n), 1);
    }

    float3 sum = 0;
    float weight = 0;
    [loop] for (uint i = 0; i < 256; ++i) {
        float3 h = SampleGGX(Hammersley(i, 256), n, bake.y);
        float3 l = normalize(2 * dot(n, h) * h - n);
        float ndl = saturate(dot(n, l));
        sum += StudioRadiance(l) * ndl;
        weight += ndl;
    }

    return float4(sum / max(weight, 1e-5), 1);
}

float4 IntegratePS(float4 position : SV_POSITION) : SV_TARGET {
    float2 uv = position.xy / bake.zw;
    float ndv = max(uv.x, 1e-4);
    float roughness = uv.y;
    float3 v = float3(sqrt(saturate(1 - ndv * ndv)), 0, ndv);
    float2 result = 0;
    [loop] for (uint i = 0; i < 256; ++i) {
        float3 h = SampleGGX(Hammersley(i, 256), float3(0, 0, 1), roughness);
        float3 l = normalize(2 * dot(v, h) * h - v);
        float ndl = saturate(l.z);
        float ndh = saturate(h.z);
        float vdh = saturate(dot(v, h));

        if (ndl > 0) {
            float k = roughness * roughness * .5;
            float g = (ndv / (ndv * (1 - k) + k)) * (ndl / (ndl * (1 - k) + k));
            float visibility = g * vdh / max(ndh * ndv, 1e-5);
            float fc = pow(1 - vdh, 5);
            result += float2(1 - fc, fc) * visibility;
        }
    }

    return float4(result / 256, 0, 1);
}
