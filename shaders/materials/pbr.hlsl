#include "../shared/shading_common.hlsli"
// 输出保持线性HDR，环境预积分纹理全部在线性空间。
cbuffer PbrConstants : register(b4) {
    float4 pbr_material;    // metallic, perceptual roughness
    float4 pbr_light;       // RGB, strength
    float4 pbr_ambient;     // IBL关闭时的常量环境近似
    float4 pbr_environment; // diffuse strength, reflection strength, style, enabled
};

TextureCube<float4> environment_diffuse : register(t5);
TextureCube<float4> environment_specular : register(t6);
Texture2D<float2> environment_brdf : register(t7);
SamplerState environment_sampler : register(s3);
static const float PI = 3.14159265359;
float DistributionGGX(float ndh, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float denominator = ndh * ndh * (a2 - 1) + 1;
    return a2 / max(PI * denominator * denominator, 1e-7);
}

float GeometrySchlick(float nd, float roughness) {
    float r = roughness + 1;
    float k = r * r / 8;
    return nd / max(nd * (1 - k) + k, 1e-5);
}

float SoftBand(float value, float threshold, float softness) {
    float width = max(softness, max(fwidth(value), 1e-4));
    return smoothstep(threshold - width, threshold + width, value);
}

float4 PSMain(VertexOutput input) : SV_TARGET {
    ClipMaterial(input);
    SurfaceData surface = ReadSurface(input);
    float3 albedo = surface.albedo;
    // 独立眼睛/睫毛颜色层沿用作者绘制的颜色。
    if (studio_shade.w > 1.5) {
        return float4(albedo, 1);
    }

    float3 n = surface.normal;
    float3 l = normalize(-light_direction.xyz);
    float3 v = surface.view_direction;
    // 避免背光时v+l接近0；NdotV下限用于BRDF数值稳定。
    float3 hv = l + v;
    float3 h = hv * rsqrt(max(dot(hv, hv), 1e-8));
    float signed_ndl = dot(n, l);
    float ndl = saturate(signed_ndl);
    float ndv = max(saturate(dot(n, v)), 1e-4);
    float ndh = saturate(dot(n, h));
    float vdh = saturate(dot(v, h));
    float metallic = saturate(pbr_material.x);
    float roughness = clamp(pbr_material.y, .045, 1);
    float style = saturate(pbr_environment.z);
    float3 f0 = lerp(.04, albedo, metallic);
    float3 f = f0 + (1 - f0) * pow(1 - vdh, 5);
    float d = DistributionGGX(ndh, roughness);
    float g = GeometrySchlick(ndl, roughness) * GeometrySchlick(ndv, roughness);
    float3 specular = d * g * f / max(4 * ndl * ndv, 1e-5);
    float3 diffuse = (1 - f) * (1 - metallic) * albedo / PI;
    float visibility = ReadShadow(surface.world_position);
    float band = SoftBand(signed_ndl, studio_params.x, max(studio_params.y * .35, .02));
    float3 shade = lerp(studio_shade.rgb, float3(1, 1, 1), band * visibility);
    float3 radiance = pbr_light.rgb * pbr_light.w;
    // style=0使用连续直射光；style=1保留当前二次元明暗分层。
    float3 direct_diffuse = diffuse * lerp(ndl * visibility, shade, style) * radiance;
    float3 direct_specular = specular * radiance * ndl * visibility;
    // 保留完整GGX波瓣，不再额外用NdotH阈值裁掉粗糙表面的宽高光。
    // 艺术化压缩只压缩亮峰；粗糙度决定波瓣宽度，style=0不额外压缩。
    float3 styled_specular = direct_specular * lerp(.45, 1, metallic);
    float peak = max(styled_specular.r, max(styled_specular.g, styled_specular.b));
    styled_specular /= 1 + peak / lerp(.6, 2.5, metallic);
    direct_specular = lerp(direct_specular, styled_specular, style);
    float ao = AmbientMultiplier(input.position.xy);
    float3 ambient = albedo * (1 - metallic) * pbr_ambient.rgb * ao;

    if (pbr_environment.w > .5) {
        float3 fresnel_ibl = f0 + (max((1 - roughness).xxx, f0) - f0) * pow(1 - ndv, 5);
        float3 kd = (1 - fresnel_ibl) * (1 - metallic);
        float3 irradiance = environment_diffuse.SampleLevel(environment_sampler, n, 0).rgb;
        float3 reflected = reflect(-v, n);
        // 8级mip显式按感知粗糙度选择；不是普通GenerateMips的盒式模糊。
        float3 prefiltered =
            environment_specular.SampleLevel(environment_sampler, reflected, roughness * 7).rgb;
        float2 brdf = environment_brdf.SampleLevel(environment_sampler, float2(ndv, roughness), 0);
        // 镜面AO是可见性近似：平滑表面不直接乘满强度SSAO，避免反射被涂黑。
        float specular_ao = saturate(pow(ndv + ao, exp2(-16 * roughness - 1)) - 1 + ao);
        float3 indirect_diffuse = kd * albedo * irradiance * pbr_environment.x * ao;
        float3 indirect_specular = prefiltered * (f0 * brdf.x + brdf.y) * pbr_environment.y * specular_ao;
        ambient = indirect_diffuse + indirect_specular;
    }

    float3 fill_direction = normalize(v + float3(-.6, .25, 0));
    float fill = .35 + .65 * saturate(dot(n, fill_direction));
    float3 fill_colour = albedo * (1 - metallic) * float3(.78, .88, 1) * studio_params.z * fill;
    float rim = pow(1 - ndv, 4) * saturate(dot(n, normalize(float3(-.7, .5, .5))));
    float3 edge = albedo * (1 - metallic) * float3(.48, .67, 1) * studio_params.w * rim;
    // 补光/边缘光随风格化强度衰减；物理模式不叠加额外的美术光。
    return float4(ambient + direct_diffuse + direct_specular + style * (fill_colour + edge), 1);
}
