#include "scene/GalleryScene.hpp"
#include "model_profiles/MaterialLighting.hpp"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <fstream>
#include <sstream>
#include <set>

bool LoadGalleryCatalog(const std::filesystem::path& root, std::vector<GalleryEntry>& entries,
                        std::string& error) {
    // catalog提供稳定ID、显示名、分类和相对路径；UI选ID而不是硬编码文件列表。
    std::ifstream file(root / "catalog.tsv");
    if (!file) {
        error = "Cannot open gallery catalog";
        return false;
    }

    std::vector<GalleryEntry> loaded;
    std::set<std::string> ids;
    std::string line;

    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') {
            continue;
        }

        if (line.back() == '\r') {
            line.pop_back();
        }

        std::istringstream stream(line);
        GalleryEntry entry;
        std::string path;

        if (!std::getline(stream, entry.id, '\t') || !std::getline(stream, entry.label, '\t') ||
            !std::getline(stream, entry.category, '\t') || !std::getline(stream, path, '\t') ||
            entry.id.empty() || entry.label.empty() || path.empty() || !ids.insert(entry.id).second) {
            error = "Invalid/duplicate gallery entry: " + line;
            return false;
        }

        entry.path = std::filesystem::u8path(path);
        if (stream.peek() != std::char_traits<char>::eof() &&
            (!(stream >> entry.yaw_degrees) || !std::isfinite(entry.yaw_degrees))) {
            error = "Invalid gallery orientation: " + entry.id;
            return false;
        }

        if (entry.path.is_absolute() || path.find("..") != std::string::npos ||
            !std::filesystem::is_regular_file(root / entry.path)) {
            error = "Missing or invalid gallery model: " + path;
            return false;
        }

        loaded.push_back(std::move(entry));
    }

    if (loaded.empty()) {
        error = "Empty gallery catalog";
        return false;
    }

    entries = std::move(loaded);
    error.clear();
    return true;
}

bool LoadGalleryScene(const std::filesystem::path& root, const GalleryEntry& entry, GalleryScene& scene,
                      std::string& error) {
    GalleryScene loaded;
    ObjModel model;

    if (!LoadObjModel(root / entry.path, model, error)) {
        return false;
    }

    ApplyGalleryLighting(entry.id, model);
    std::array<float, 3> lo{FLT_MAX, FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    // 只使用被索引引用的可见顶点计算范围，避免转换后的隐藏PMX辅助几何
    // 干扰相机取景。
    for (auto index : model.mesh.indices) {
        for (int axis = 0; axis < 3; ++axis) {
            const float value = model.mesh.vertices[index].position[axis];
            if (!std::isfinite(value)) {
                error = "Non-finite gallery position";
                return false;
            }

            lo[axis] = (std::min)(lo[axis], value);
            hi[axis] = (std::max)(hi[axis], value);
        }
    }

    const float extent = (std::max)({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
    if (!(extent > 0.000001f)) {
        error = "Degenerate gallery model";
        return false;
    }
    // 统一不同来源资源的展示尺度：最长边为3、底部为0、水平中心为原点。
    const float scale = 3.f / extent;
    const float cx = (lo[0] + hi[0]) * .5f;
    const float cz = (lo[2] + hi[2]) * .5f;

    for (auto& v : model.mesh.vertices) {
        v.position[0] = (v.position[0] - cx) * scale;
        v.position[1] = (v.position[1] - lo[1]) * scale;
        v.position[2] = -(v.position[2] - cz) * scale;
        v.normal[2] = -v.normal[2];
    }
    // 上面翻转Z改变了朝向，需同时翻法线Z和三角形绕序，保持正面/光照一致。
    for (std::size_t i = 0; i < model.mesh.indices.size(); i += 3) {
        std::swap(model.mesh.indices[i + 1], model.mesh.indices[i + 2]);
    }

    loaded.placed_triangles = model.mesh.indices.size() / 3 + 2;
    loaded.models.push_back(std::move(model));
    loaded.subject_height = (hi[1] - lo[1]) * scale;
    loaded.objects.push_back(
        {0, {{0, 0, 0}, {0, DirectX::XMConvertToRadians(entry.yaw_degrees), 0}, {1, 1, 1}}, {1, 1, 1, 1}});
    ObjModel ground;
    ground.mesh.vertices = {{{-5, -.006f, -5}, {1, 1, 1}, {0, 1, 0}, {0, 0}},
                            {{-5, -.006f, 5}, {1, 1, 1}, {0, 1, 0}, {0, 1}},
                            {{5, -.006f, 5}, {1, 1, 1}, {0, 1, 0}, {1, 1}},
                            {{5, -.006f, -5}, {1, 1, 1}, {0, 1, 0}, {1, 0}}};
    ground.mesh.indices = {0, 1, 2, 0, 2, 3};
    loaded.models.push_back(std::move(ground));
    loaded.objects.push_back({1, {}, {.24f, .28f, .32f, 1}, false});
    scene = std::move(loaded);
    error.clear();
    return true;
}
