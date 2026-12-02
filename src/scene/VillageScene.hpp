#pragma once

#include "assets/ObjLoader.hpp"
#include "scene/SceneTypes.hpp"

struct VillageScene {
    std::vector<ObjModel> models;
    std::vector<RenderObject> objects;
    std::size_t placed_triangles = 0;
    DirectX::XMFLOAT3 minimum{}, maximum{};
};

// 加载选定的OBJ/MTL资源，仅执行一次右手系到左手系的转换，并按世界单位组装庭院。
// 不依赖D3D设备或进程工作目录。
bool LoadVillageScene(const std::filesystem::path& asset_directory, VillageScene& scene, std::string& error);
