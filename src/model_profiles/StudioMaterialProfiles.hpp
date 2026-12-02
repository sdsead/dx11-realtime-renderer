#pragma once
#include "renderer/StudioLighting.hpp"
#include <string>

inline StudioMaterial MakeStudioMaterial(const std::string& name) {
    // 针对当前角色材质名的美术预设，不是从任意模型自动识别皮肤、头发或眼睛。
    StudioMaterial value;
    if (name == "material_001" || name == "material_008" || name == "material_009") {
        value.shade = {.78f, .60f, .60f, 1};
        value.light = {1.f, .96f, .94f, .80f};
        value.params = {.10f, .42f, .14f, .008f}; // 脸部采用较宽的明暗过渡与带颜色的阴影。
    } else if (name == "material_010" || name == "material_011") {
        value.shade = {.48f, .55f, .70f, 1};
        value.light = {.93f, .97f, 1.f, .80f};
        value.params = {.22f, .16f, .14f, .075f};
    } else if (name == "material_002" || name == "material_003" || name == "material_004" ||
               name == "material_005" || name == "material_006" || name == "material_007" ||
               name == "material_012") {
        value.shade.w = 2.f; // 眼睛和线条贴图层保留作者绘制的原始颜色。
    }

    return value;
}
