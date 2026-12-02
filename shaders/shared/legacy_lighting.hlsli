#ifndef LEGACY_LIGHTING_HLSLI
#define LEGACY_LIGHTING_HLSLI
#include "../shared/shading_common.hlsli"

// Blinn-Phong、Toon和Studio共用的旧光照输入；PBR不依赖这份计算。
struct LegacyLighting {
    float3 albedo;
    float3 normal;
    float3 to_camera;
    float signed_diffuse;
    float diffuse;
    float specular;
    float visibility;
};

LegacyLighting ReadLegacyLighting(SurfaceData surface) {
    LegacyLighting value;
    value.albedo = surface.albedo;
    value.normal = surface.normal;
    value.to_camera = surface.view_direction;
    float3 to_light = normalize(-light_direction.xyz);
    // Blinn-Phong以光线/视线的半程向量估计高光；Ns越大，高光越集中。
    float3 half_vector = normalize(to_light + value.to_camera);
    value.signed_diffuse = dot(value.normal, to_light);
    value.diffuse = saturate(value.signed_diffuse);
    value.specular =
        value.diffuse > 0 ? pow(saturate(dot(value.normal, half_vector)), max(specular_settings.w, 1.0f)) : 0;
    value.visibility = ReadShadow(surface.world_position);
    return value;
}
#endif
