#pragma once
#include "assets/ObjLoader.hpp"

// 艺术化的Blinn/卡通高光预设，不是PBR材质模型；使用资源目录中的稳定ID。
// 除非在此明确覆盖，否则ObjModel保留导入的Ks/Ns参数。
// 不修改模型或贴图数据。
inline void SetMaterialLighting(ObjMaterial& material, float strength, float exponent) {
    material.specular = {strength, strength, strength};
    material.shininess = exponent;
}

inline void ApplyGalleryLighting(const std::string& id, ObjModel& model) {
    for (auto& m : model.materials) {
        if (id == "vroid-girl") {
            // 当前资源的显式美术预设；不从Ks识别任意模型的材质。
            m.metallic = 0.f;
            m.roughness = .92f;

            if (m.name == "material_001" || m.name == "material_008" || m.name == "material_009") {
                m.roughness = .82f;
            }

            if (m.name == "material_010" || m.name == "material_011") {
                m.roughness = .58f;
            }

            SetMaterialLighting(m, 0.f, 16.f);
            if (m.name == "material_001" || m.name == "material_008" || m.name == "material_009") {
                SetMaterialLighting(m, .02f, 24.f);
            }

            if (m.name == "material_002") {
                SetMaterialLighting(m, .04f, 64.f);
            }

            if (m.name == "material_006") {
                SetMaterialLighting(m, .10f, 96.f);
            }

            if (m.name == "material_010" || m.name == "material_011") {
                SetMaterialLighting(m, .12f, 80.f);
            }

            if (m.name == "material_014") {
                SetMaterialLighting(m, .03f, 48.f);
            }
            // 衣服、眼线及贴图中已有的眼睛亮点保持哑光，不额外叠加高光。
        } else if (id == "warrior" || id == "cleric" || id == "monk" || id == "ranger" || id == "rogue" ||
                   id == "wizard") {
            SetMaterialLighting(m, .02f, 24.f); // 身体图集混合多种表面，采用保守的高光参数。
            if (m.name == "Warrior_Sword_Texture" || m.name == "material_002") {
                SetMaterialLighting(m, .18f, 80.f); // 武器和道具混合图集。
            }
        } else if (id == "313090-01") {
            SetMaterialLighting(m, .01f, 16.f); // 木材。
        } else if (id == "313090-02" || id == "313090-03") {
            SetMaterialLighting(m, .05f, 48.f); // 塑料。
        } else if (id == "313090-04" || id == "313090-05" || id == "345232-14" || id == "345232-15") {
            SetMaterialLighting(m, .45f, 96.f); // 金属。
            // 这四个稳定资源ID明确是铝制家具/金属餐具；不是Ks到金属度的推断。
            m.metallic = .95f;
            m.roughness = .3f;
        } else if (id.rfind("345232-", 0) == 0) {
            SetMaterialLighting(m, 0.f, 16.f); // 蛋糕、舞台和蜡烛。
        }
    }
}
