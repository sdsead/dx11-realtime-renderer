#include "../shared/legacy_lighting.hlsli"
float4 PSMain(VertexOutput input) : SV_TARGET {
    ClipMaterial(input);
    SurfaceData surface = ReadSurface(input);
    LegacyLighting light = ReadLegacyLighting(surface);
    // 贴图中绘制的眼睛与线条保留原色；这不是另一种光照策略。
    if (studio_shade.w > 1.5f) {
        return float4(light.albedo, 1);
    }
    // 按带符号NdotL产生柔和色带；投影阴影让表面转入阴影色，而不是直接变黑。
    float band = smoothstep(studio_params.x - studio_params.y, studio_params.x + studio_params.y,
                            light.signed_diffuse);
    float3 shade = lerp(studio_shade.rgb, 1, band * light.visibility);
    float3 key = light.albedo * shade * studio_light.rgb * studio_light.w;
    // 与观察方向关联的美术补光，以及掠视角边缘光，主要用于突出人物体积。
    float3 fill_direction = normalize(light.to_camera + float3(-.6, .25, 0));
    float fill = .35f + .65f * saturate(dot(light.normal, fill_direction));
    float3 fill_colour = light.albedo * float3(.78, .88, 1.f) * studio_params.z * fill;
    float rim = pow(1 - saturate(dot(light.normal, light.to_camera)), 4) *
                saturate(dot(light.normal, normalize(float3(-.7, .5, .5))));
    float3 edge = float3(.48, .67, 1) * studio_params.w * rim;
    float3 ambient = light.albedo * .10f * AmbientMultiplier(input.position.xy);
    float highlight = smoothstep(.15f, .85f, light.specular) * .35f;
    return float4(key + fill_colour + ambient + edge + specular_settings.rgb * highlight * light.visibility,
                  1);
}
