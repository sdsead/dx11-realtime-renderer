#include "../shared/shading_common.hlsli"
float4 PSMain(VertexOutput input) : SV_TARGET {
    ClipMaterial(input);
    // 调试直接展示属性，不计算光照；法线[-1,1]映到可显示的RGB[0,1]。
    if (effects.z == 1) {
        return float4(normalize(input.world_normal) * 0.5 + 0.5, 1);
    }

    if (effects.z == 2) {
        return float4(frac(input.uv), 0, 1);
    }

    return float4(ReadAlbedo(input), 1);
}
