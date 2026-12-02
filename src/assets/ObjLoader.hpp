#pragma once

#include <cstdint>
#include <array>
#include <filesystem>
#include <string>
#include <vector>

struct MeshVertex {
    // CPU/GPU共同约定的顶点布局；DX11输入布局使用offsetof读取各属性。
    float position[3];
    float color[3];
    float normal[3];
    float uv[2];
};

struct MeshData {
    std::vector<MeshVertex> vertices;
    std::vector<std::uint32_t> indices;
};

// CPU侧资源：几何共用一套顶点/索引缓冲，每个索引范围选择对应材质。
struct ObjMaterial {
    std::string name;
    std::array<float, 3> diffuse{1.0f, 1.0f, 1.0f};
    std::filesystem::path diffuse_texture;
    float alpha_cutoff = -1.0f; // -1表示不透明；大于等于0时，使用漫反射贴图的透明度进行镂空测试。
    std::array<float, 3> specular{0.02f, 0.02f, 0.02f};
    float shininess = 32.0f;
    float metallic = 0.f;
    float roughness = .7f; // 没有Pr时采用哑光非金属默认值，不从Ks猜金属。
};

struct ObjRange {
    // first_index和index_count以“索引个数”为单位，不是字节，也不是三角形数。
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::size_t material_index = 0;
};

struct ObjModel {
    MeshData mesh;
    std::vector<ObjMaterial> materials;
    std::vector<ObjRange> ranges;
};

// 支持OBJ及MTL子集：newmtl、Kd、Ks、Ns、Pm、Pr、map_Kd、不透明d/Tr、renderer_alpha_cutoff。
// 镂空采用保留/丢弃的二值覆盖，不是需要排序的透明混合。
// 相对路径以声明该路径的文件所在目录为基准，不以进程工作目录为基准。
// 加载失败时保留调用方原结果；错误信息包含资源路径。
bool LoadObjModel(const std::filesystem::path& path, ObjModel& model, std::string& error);

bool LoadObj(const std::filesystem::path& path, MeshData& mesh, std::string& error);
