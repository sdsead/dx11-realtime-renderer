#pragma once
#include "renderer/StudioLighting.hpp"
#include <string>
#include <vector>

// 角色预设只保存美术参数，不创建Shader，也不让HLSL认识角色名字。
// 同一套Studio/PBR算法可由多个角色复用；新增角色时配置另一份材质表即可。
struct CharacterMaterialPreset {
    const char* name;
    StudioMaterial studio;
    float roughness;
    float albedo_gain = 1.f;
};

struct CharacterPreset {
    const char* label;
    DirectX::XMFLOAT3 light_direction;
    std::vector<CharacterMaterialPreset> materials;

    const CharacterMaterialPreset* FindMaterial(const std::string& name) const {
        for (const auto& material : materials) {
            if (name == material.name) {
                return &material;
            }
        }

        return nullptr;
    }
};

inline const CharacterPreset* FindCharacterPreset(const std::string& asset_id) {
    // 依据当前资源实际划分配置，不从名字猜测任意模型的材质语义。
    // shade.w=2仅用于独立的眼睛/睫毛颜色层，不将整张脸变成无光照贴图。
    static const CharacterPreset texas{
        "Texas - soft character lighting",
        {-4.f, -7.f, 10.f},
        {{"texas_cloth",
          {{.72f, .76f, .83f, 1}, {1.f, .96f, .91f, .78f}, {.10f, .40f, .32f, .035f}},
          .92f,
          1.16f},
         {"texas_skirt",
          {{.72f, .75f, .81f, 1}, {1.f, .96f, .91f, .78f}, {.10f, .40f, .28f, .025f}},
          .94f,
          1.10f},
         {"texas_body", {{.82f, .73f, .70f, 1}, {1.f, .97f, .94f, .80f}, {.06f, .60f, .20f, .008f}}, .88f},
         {"texas_face", {{.84f, .75f, .72f, 1}, {1.f, .97f, .94f, .80f}, {.04f, .65f, .18f, .006f}}, .96f},
         {"texas_hair",
          {{.66f, .70f, .79f, 1}, {.96f, .98f, 1.f, .80f}, {.12f, .30f, .24f, .070f}},
          .72f,
          1.08f},
         {"texas_face2", {{.84f, .75f, .72f, 2}, {1.f, .97f, .94f, .80f}, {.04f, .65f, 0, 0}}, .96f},
         {"texas_face1", {{.84f, .75f, .72f, 2}, {1.f, .97f, .94f, .80f}, {.04f, .65f, 0, 0}}, .96f},
         {"texas_face3", {{.84f, .75f, .72f, 2}, {1.f, .97f, .94f, .80f}, {.04f, .65f, 0, 0}}, .96f},
         // 这两个分组还包含手套/耳部等部件，采用温和的非金属响应，不能整体当金属。
         {"texas_shoes2",
          {{.70f, .74f, .82f, 1}, {1.f, .96f, .91f, .78f}, {.12f, .36f, .24f, .030f}},
          .82f,
          1.06f},
         {"texas_shoes",
          {{.70f, .74f, .82f, 1}, {1.f, .96f, .91f, .78f}, {.12f, .36f, .24f, .030f}},
          .82f,
          1.06f}}};
    return asset_id == "texas" ? &texas : nullptr;
}
