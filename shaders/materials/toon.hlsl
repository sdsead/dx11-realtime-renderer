#include "../shared/legacy_lighting.hlsli"
float4 PSMain(VertexOutput input) : SV_TARGET {
    ClipMaterial(input);
    SurfaceData surface = ReadSurface(input);
    LegacyLighting light = ReadLegacyLighting(surface);
    // 将连续NdotL量化成三档明暗；这是基础卡通策略，与风格化PBR不是同一算法。
    float diffuse = light.diffuse > 0.65 ? 1 : (light.diffuse > 0.25 ? 0.6 : 0.25);
    float specular = smoothstep(0.15f, 0.85f, light.specular) * 0.35f;
    float3 ambient = light.albedo * 0.15f * AmbientMultiplier(input.position.xy);
    float3 direct = light.albedo * diffuse * 0.75f + specular_settings.rgb * specular;
    return float4(ambient + direct * light.visibility, 1);
}
