#include "scene/VillageScene.hpp"
#include "model_profiles/MaterialLighting.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <limits>
#include <utility>

using namespace DirectX;

bool LoadVillageScene(const std::filesystem::path& root, VillageScene& scene, std::string& error) {
    VillageScene loaded;
    constexpr const char* assets[] = {
        "buildings/House_1.obj", "buildings/Blacksmith.obj", "buildings/Bell_Tower.obj",
        "props/Barrel.obj",      "props/Bench_1.obj",        "props/Cart.obj",
        "props/Crate.obj",       "props/Fence.obj",          "props/MarketStand_1.obj",
        "props/Path_Square.obj", "props/Rock_1.obj",         "character/Warrior.obj"};
    for (const auto* asset : assets) {
        ObjModel model;
        if (!LoadObjModel(root / asset, model, error)) {
            return false;
        }

        if (std::string(asset) == "character/Warrior.obj") {
            ApplyGalleryLighting("warrior", model);
        } else {
            for (auto& material : model.materials) {
                SetMaterialLighting(material, 0.f, 16.f);
            }
        }

        std::array<float, 3> low{FLT_MAX, FLT_MAX, FLT_MAX}, high{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        for (const auto& v : model.mesh.vertices) {
            for (int axis = 0; axis < 3; ++axis) {
                low[axis] = (std::min)(low[axis], v.position[axis]);
                high[axis] = (std::max)(high[axis], v.position[axis]);
            }
        }

        const float center_x = (low[0] + high[0]) * 0.5f;
        const float center_z = (low[2] + high[2]) * 0.5f;

        for (auto& v : model.mesh.vertices) {
            v.position[0] -= center_x;
            v.position[1] -= low[1]; // 每个资源在摆放前先将底部对齐到y=0。
            v.position[2] = -(v.position[2] - center_z);
            v.normal[2] = -v.normal[2];
        }

        for (std::size_t i = 0; i < model.mesh.indices.size(); i += 3) {
            std::swap(model.mesh.indices[i + 1], model.mesh.indices[i + 2]);
        }

        loaded.models.push_back(std::move(model));
    }

    // 模型数据只加载一份；多个RenderObject引用同一网格，但各自提交一次绘制。
    // 这是资源复用，不是DX11的DrawIndexedInstanced批量实例化。
    auto place = [&](std::size_t mesh, float x, float z, float scale, float yaw = 0, float y = 0) {
        loaded.objects.push_back({mesh, {{x, y, z}, {0, yaw, 0}, {scale, scale, scale}}, {1, 1, 1, 1}});
    };
    // 按布局组合庭院，不是将同一整套场景重复放置。
    place(0, -4.7f, 3.8f, 1.35f, XM_PI * 0.12f);
    place(0, 4.8f, 4.4f, 1.20f, -XM_PI * 0.15f);
    place(1, -0.6f, 6.0f, 1.30f, XM_PI);
    place(2, 3.0f, 7.0f, 1.20f);
    place(8, -3.6f, 0.4f, 2.30f, XM_PI * 0.12f);
    place(5, 3.8f, 0.9f, 2.35f, -0.7f);
    place(4, 3.2f, -1.5f, 3.10f, -0.2f);
    place(4, -5.0f, -1.8f, 2.80f, 0.2f);
    place(11, 0.9f, -2.6f, 0.92f, -0.25f);

    for (int i = 0; i < 5; ++i) {
        place(3, -2.7f + (i % 2) * 0.48f, 1.3f + (i / 2) * 0.55f, 3.0f);
        place(6, 2.9f + (i % 2) * 0.50f, 2.8f + (i / 2) * 0.55f, 3.0f, 0.12f * i, i == 4 ? 0.49f : 0.0f);
    }

    for (int i = 0; i < 6; ++i) {
        place(7, -6.3f, -2.6f + i * 1.58f, 2.0f, XM_PIDIV2);
        place(7, 6.5f, -2.6f + i * 1.58f, 2.0f, XM_PIDIV2);
    }

    for (int z = 0; z < 7; ++z) {
        for (int x = 0; x < 3; ++x) {
            place(9, -0.9f + x * 0.89f, -3.7f + z * 0.89f, 1.85f, 0, 0.005f);
        }
    }

    for (int i = 0; i < 7; ++i) {
        place(10, -5.3f + i * 1.7f, -4.6f + (i % 2) * 0.4f, 2.0f + (i % 3) * 0.3f, i * 0.6f);
    }

    ObjModel ground;
    ground.mesh.vertices = {{{-9, 0, -7}, {1, 1, 1}, {0, 1, 0}, {0, 0}},
                            {{-9, 0, 10}, {1, 1, 1}, {0, 1, 0}, {0, 1}},
                            {{9, 0, 10}, {1, 1, 1}, {0, 1, 0}, {1, 1}},
                            {{9, 0, -7}, {1, 1, 1}, {0, 1, 0}, {1, 0}}};
    ground.mesh.indices = {0, 1, 2, 0, 2, 3};
    loaded.objects.push_back({loaded.models.size(), {}, {0.13f, 0.19f, 0.12f, 1}, false});
    loaded.models.push_back(std::move(ground));

    loaded.minimum = {FLT_MAX, FLT_MAX, FLT_MAX};
    loaded.maximum = {-FLT_MAX, -FLT_MAX, -FLT_MAX};

    for (const auto& object : loaded.objects) {
        const auto& mesh = loaded.models[object.mesh_index].mesh;
        loaded.placed_triangles += mesh.indices.size() / 3;
        const auto world = object.transform.WorldMatrix();

        for (const auto& v : mesh.vertices) {
            XMFLOAT3 point;
            XMStoreFloat3(&point, XMVector3TransformCoord(
                                      XMVectorSet(v.position[0], v.position[1], v.position[2], 1), world));
            loaded.minimum.x = (std::min)(loaded.minimum.x, point.x);
            loaded.minimum.y = (std::min)(loaded.minimum.y, point.y);
            loaded.minimum.z = (std::min)(loaded.minimum.z, point.z);
            loaded.maximum.x = (std::max)(loaded.maximum.x, point.x);
            loaded.maximum.y = (std::max)(loaded.maximum.y, point.y);
            loaded.maximum.z = (std::max)(loaded.maximum.z, point.z);
        }
    }

    scene = std::move(loaded);
    return true;
}
