#pragma once
#include "assets/ObjLoader.hpp"
#include "scene/SceneTypes.hpp"

struct GalleryEntry {
    std::string id, label, category;
    std::filesystem::path path;
    float yaw_degrees = 0;
};

struct GalleryScene {
    std::vector<ObjModel> models;
    std::vector<RenderObject> objects;
    std::size_t placed_triangles = 0;
    float subject_height = 3;
};

// 稳定的资源ID供界面、截图入口与资源核对共用。
bool LoadGalleryCatalog(const std::filesystem::path& root, std::vector<GalleryEntry>& entries,
                        std::string& error);
// OBJ采用右手坐标系：先归一化到3单位大小的展示范围，再仅转换一次到左手系。
// 独立地面网格用于显示接触阴影；加载失败时不改变调用方已有结果。
bool LoadGalleryScene(const std::filesystem::path& root, const GalleryEntry& entry, GalleryScene& scene,
                      std::string& error);
