#include "../shared/legacy_lighting.hlsli"
float4 PSMain(VertexOutput input) : SV_TARGET {
    ClipMaterial(input);
    SurfaceData surface = ReadSurface(input);
    LegacyLighting light = ReadLegacyLighting(surface);
    // 连续漫反射+半程向量高光；AO仅影响环境项，阴影可见度仅影响直接光项。
    float3 ambient = light.albedo * 0.15f * AmbientMultiplier(input.position.xy);
    float3 diffuse = light.albedo * light.diffuse * 0.75f;
    float3 specular = specular_settings.rgb * light.specular;
    return float4(ambient + (diffuse + specular) * light.visibility, 1);
}
