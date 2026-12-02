#include "assets/ObjLoader.hpp"

#include <array>
#include <charconv>
#include <fstream>
#include <limits>
#include <sstream>
#include <string_view>
#include <cmath>
#include <algorithm>
#include <utility>

namespace {

struct ObjIndex {
    int position = 0;
    int uv = 0;
    int normal = 0;
};

bool Fail(std::string& error, std::size_t line_number, const std::string& message) {
    error = "OBJ line " + std::to_string(line_number) + ": " + message;
    return false;
}

bool ParseInteger(std::string_view text, int& value) {
    if (text.empty()) {
        return false;
    }

    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size() && value != 0;
}

bool ParseFaceIndex(const std::string& token, ObjIndex& index) {
    // OBJ一个角可分别索引位置/UV/法线，例如1/2/3、1//3；三种索引不必相同。
    const std::size_t first_slash = token.find('/');
    const std::size_t second_slash =
        first_slash == std::string::npos ? std::string::npos : token.find('/', first_slash + 1);
    if (first_slash == std::string::npos) {
        return ParseInteger(token, index.position);
    }

    if (!ParseInteger(std::string_view(token).substr(0, first_slash), index.position)) {
        return false;
    }

    auto uv = std::string_view(token).substr(first_slash + 1, second_slash == std::string::npos
                                                                  ? std::string::npos
                                                                  : second_slash - first_slash - 1);
    if (!uv.empty() && !ParseInteger(uv, index.uv)) {
        return false;
    }

    if (second_slash != std::string::npos) {
        auto normal = std::string_view(token).substr(second_slash + 1);
        if (!normal.empty() && !ParseInteger(normal, index.normal)) {
            return false;
        }
    }

    return true;
}

bool ResolveIndex(int obj_index, std::size_t count, std::size_t& resolved) {
    // OBJ正索引从1开始，负索引从当前数组末尾倒数；转为C++的0起始下标。
    const long long value =
        obj_index > 0 ? static_cast<long long>(obj_index) - 1 : static_cast<long long>(count) + obj_index;
    if (value < 0 || value >= static_cast<long long>(count)) {
        return false;
    }

    resolved = static_cast<std::size_t>(value);
    return true;
}

bool AppendVertex(const ObjIndex& index, const std::vector<std::array<float, 3>>& positions,
                  const std::vector<std::array<float, 2>>& uvs,
                  const std::vector<std::array<float, 3>>& normals, MeshData& mesh) {
    std::size_t position_index = 0;
    std::size_t uv_index = 0;
    std::size_t normal_index = 0;

    if (!ResolveIndex(index.position, positions.size(), position_index) ||
        (index.uv && !ResolveIndex(index.uv, uvs.size(), uv_index)) ||
        (index.normal && !ResolveIndex(index.normal, normals.size(), normal_index)) ||
        mesh.vertices.size() >= std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }

    const auto& position = positions[position_index];
    const auto uv = index.uv ? uvs[uv_index] : std::array<float, 2>{0, 0};
    const auto normal = index.normal ? normals[normal_index] : std::array<float, 3>{0, 1, 0};
    // 将三个独立索引展开成GPU所需的完整顶点；当前不做重复顶点合并。
    // OBJ的V方向与本项目纹理约定相反，在导入时翻转一次，Shader中不再翻。
    mesh.vertices.push_back({
        {position[0], position[1], position[2]},
        {1.0f, 1.0f, 1.0f},
        {normal[0], normal[1], normal[2]},
        {uv[0], 1.0f - uv[1]},
    });
    mesh.indices.push_back(static_cast<std::uint32_t>(mesh.vertices.size() - 1));
    return true;
}

} // 命名空间结束

namespace {

std::string Remainder(std::istringstream& stream) {
    std::string result;
    std::getline(stream >> std::ws, result);
    const auto comment = result.find('#');

    if (comment != std::string::npos) {
        result.resize(comment);
    }

    const auto end = result.find_last_not_of(" \t\r");
    if (end == std::string::npos) {
        return {};
    }

    result.resize(end + 1);
    if (result.size() >= 2 && result.front() == '"' && result.back() == '"') {
        result = result.substr(1, result.size() - 2);
    }

    return result;
}

bool LoadMaterials(const std::filesystem::path& path, ObjModel& model, std::string& error) {
    std::ifstream file(path);
    if (!file) {
        error = "Cannot open MTL: " + path.string();
        return false;
    }

    std::size_t current = 0;
    std::size_t line_number = 0;
    std::string line;

    while (std::getline(file, line)) {
        ++line_number;
        std::istringstream stream(line);
        std::string command;
        stream >> command;

        if (command == "newmtl") {
            auto name = Remainder(stream);
            if (name.empty()) {
                error = "MTL has an empty material name: " + path.string();
                return false;
            }

            const auto found = std::find_if(model.materials.begin(), model.materials.end(),
                                            [&](const ObjMaterial& material) {
                                                return material.name == name;
                                            });
            if (found != model.materials.end()) {
                error = "Duplicate MTL material: " + name + " in " + path.string();
                return false;
            }

            current = model.materials.size();
            model.materials.push_back({name});
        } else if ((command == "Kd" || command == "Ks") && current != 0) {
            auto& color =
                command == "Kd" ? model.materials[current].diffuse : model.materials[current].specular;
            if (!(stream >> color[0] >> color[1] >> color[2]) ||
                !std::all_of(color.begin(), color.end(), [](float x) {
                    return std::isfinite(x) && x >= 0;
                })) {
                error = "Invalid MTL " + command + ": " + path.string() + ":" + std::to_string(line_number);
                return false;
            }
        } else if (command == "Ns" && current != 0) {
            auto& value = model.materials[current].shininess;
            if (!(stream >> value) || !std::isfinite(value) || value < 0) {
                error = "Invalid MTL Ns: " + path.string();
                return false;
            }
        } else if ((command == "Pm" || command == "Pr") && current != 0) {
            float value = 0;
            if (!(stream >> value) || !std::isfinite(value) || value < 0 || value > 1) {
                error = "Invalid MTL " + command + ": " + path.string();
                return false;
            }

            auto& material = model.materials[current];
            if (command == "Pm") {
                material.metallic = value;
            } else {
                material.roughness = std::clamp(value, .045f, 1.f);
            }
        } else if (command == "map_Kd" && current != 0) {
            // 贴图相对声明它的MTL定位，而不是相对exe或进程工作目录。
            auto relative = Remainder(stream);
            if (relative.empty() || relative.front() == '-') {
                error = "map_Kd needs a plain filename (options unsupported): " + path.string();
                return false;
            }

            std::replace(relative.begin(), relative.end(), '\\', '/');
            auto texture = (path.parent_path() / relative).lexically_normal();

            if (!std::filesystem::is_regular_file(texture)) {
                error = "Missing diffuse texture: " + texture.string();
                return false;
            }

            model.materials[current].diffuse_texture = std::move(texture);
        } else if (command == "renderer_alpha_cutoff" && current != 0) {
            float value = -1;
            if (!(stream >> value) || !std::isfinite(value) || value < 0 || value > 1) {
                error = "Invalid renderer_alpha_cutoff: " + path.string();
                return false;
            }

            model.materials[current].alpha_cutoff = value;
        } else if ((command == "d" || command == "Tr") && current != 0) {
            float value = 0;
            if (!(stream >> value) || !std::isfinite(value) ||
                (command == "d" ? value < 0.999f : value > 0.001f)) {
                error = "Transparent MTL is unsupported: " + path.string();
                return false;
            }
        } else if (command == "map_d") {
            error = "Alpha maps are unsupported: " + path.string();
            return false;
        }
    }

    return true;
}

bool LoadObjInternal(const std::filesystem::path& path, MeshData& mesh, ObjModel* model, std::string& error) {
    std::ifstream file(path);
    if (!file) {
        error = "Cannot open OBJ file: " + path.string();
        return false;
    }

    std::vector<std::array<float, 3>> positions;
    std::vector<std::array<float, 2>> uvs;
    std::vector<std::array<float, 3>> normals;
    MeshData loaded_mesh;
    std::string line;
    std::size_t line_number = 0;
    std::size_t current_material = 0;
    std::vector<std::vector<std::uint32_t>> material_indices;

    if (model) {
        model->materials.push_back({"__default"});
    }

    while (std::getline(file, line)) {
        ++line_number;
        std::istringstream stream(line);
        std::string command;
        stream >> command;

        if (command.empty() || command[0] == '#') {
            continue;
        }

        if (model && command == "mtllib") {
            const auto relative = Remainder(stream);
            if (relative.empty() || !LoadMaterials(path.parent_path() / relative, *model, error)) {
                return false;
            }
        } else if (model && command == "usemtl") {
            const auto name = Remainder(stream);
            const auto found = std::find_if(model->materials.begin(), model->materials.end(),
                                            [&](const ObjMaterial& material) {
                                                return material.name == name;
                                            });
            if (found == model->materials.end()) {
                return Fail(error, line_number, "unknown material: " + name);
            }

            current_material = static_cast<std::size_t>(found - model->materials.begin());
        } else if (command == "v") {
            std::array<float, 3> value{};
            if (!(stream >> value[0] >> value[1] >> value[2])) {
                return Fail(error, line_number, "invalid position");
            }

            positions.push_back(value);
        } else if (command == "vt") {
            std::array<float, 2> value{};
            if (!(stream >> value[0] >> value[1])) {
                return Fail(error, line_number, "invalid texture coordinate");
            }

            uvs.push_back(value);
        } else if (command == "vn") {
            std::array<float, 3> value{};
            if (!(stream >> value[0] >> value[1] >> value[2])) {
                return Fail(error, line_number, "invalid normal");
            }

            normals.push_back(value);
        } else if (command == "f") {
            std::vector<ObjIndex> face;
            std::string token;

            while (stream >> token && token[0] != '#') {
                ObjIndex index{};
                if (!ParseFaceIndex(token, index)) {
                    return Fail(error, line_number, "invalid face index");
                }

                face.push_back(index);
            }

            if (face.size() < 3) {
                return Fail(error, line_number, "face has fewer than 3 vertices");
            }

            // 用首点构成三角扇；适合凸多边形，不是通用凹多边形三角剖分算法。
            for (std::size_t i = 1; i + 1 < face.size(); ++i) {
                const ObjIndex triangle[] = {face[0], face[i], face[i + 1]};
                for (const ObjIndex& index : triangle) {
                    if (!AppendVertex(index, positions, uvs, normals, loaded_mesh)) {
                        return Fail(error, line_number, "face index out of range");
                    }
                }

                const size_t start = loaded_mesh.vertices.size() - 3;
                if (model) {
                    material_indices.resize(model->materials.size());
                    auto& indices = material_indices[current_material];
                    indices.insert(indices.end(),
                                   {static_cast<std::uint32_t>(start), static_cast<std::uint32_t>(start + 1),
                                    static_cast<std::uint32_t>(start + 2)});
                }

                const auto* a = loaded_mesh.vertices[start].position;
                const auto* b = loaded_mesh.vertices[start + 1].position;
                const auto* c = loaded_mesh.vertices[start + 2].position;
                float ab[3]{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
                float ac[3]{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                // 缺失vn时补面法线，属于平面着色，不会自动生成跨面的平滑法线。
                float n[3]{ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2],
                           ab[0] * ac[1] - ab[1] * ac[0]};
                float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);

                if (len > 0.000001f) {
                    for (int j = 0; j < 3; ++j) {
                        if (!triangle[j].normal) {
                            for (int axis = 0; axis < 3; ++axis) {
                                loaded_mesh.vertices[start + j].normal[axis] = n[axis] / len;
                            }
                        }
                    }
                }
            }
        }
    }

    if (loaded_mesh.indices.empty()) {
        error = "OBJ contains no drawable faces: " + path.string();
        return false;
    }

    if (model) {
        // 不透明几何可按材质分组，不改变可见性。
        loaded_mesh.indices.clear();
        for (std::size_t i = 0; i < material_indices.size(); ++i) {
            const auto& indices = material_indices[i];
            if (indices.empty()) {
                continue;
            }

            model->ranges.push_back({static_cast<std::uint32_t>(loaded_mesh.indices.size()),
                                     static_cast<std::uint32_t>(indices.size()), i});
            loaded_mesh.indices.insert(loaded_mesh.indices.end(), indices.begin(), indices.end());
        }
    }

    mesh = std::move(loaded_mesh);
    error.clear();
    return true;
}

} // 命名空间结束

bool LoadObj(const std::filesystem::path& path, MeshData& mesh, std::string& error) {
    return LoadObjInternal(path, mesh, nullptr, error);
}

bool LoadObjModel(const std::filesystem::path& path, ObjModel& model, std::string& error) {
    ObjModel loaded;
    if (!LoadObjInternal(path, loaded.mesh, &loaded, error)) {
        error = path.string() + ": " + error;
        return false;
    }

    model = std::move(loaded);
    return true;
}
