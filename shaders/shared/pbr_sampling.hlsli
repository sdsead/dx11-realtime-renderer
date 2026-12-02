#ifndef PBR_SAMPLING_HLSLI
#define PBR_SAMPLING_HLSLI
static const float PBR_PI = 3.14159265359;
float2 Hammersley(uint i, uint count) {
    return float2(float(i) / count, float(reversebits(i)) * 2.3283064365386963e-10);
}

float3 ToWorld(float3 local, float3 n) {
    float3 up = abs(n.z) < .999 ? float3(0, 0, 1) : float3(1, 0, 0);
    float3 tangent = normalize(cross(up, n));
    return tangent * local.x + cross(n, tangent) * local.y + n * local.z;
}

float3 SampleGGX(float2 xi, float3 n, float roughness) {
    float a = roughness * roughness;
    float phi = 2 * PBR_PI * xi.x;
    float ct = sqrt((1 - xi.y) / max(1 + (a * a - 1) * xi.y, 1e-6));
    float st = sqrt(saturate(1 - ct * ct));
    return normalize(ToWorld(float3(cos(phi) * st, sin(phi) * st, ct), n));
}
#endif
