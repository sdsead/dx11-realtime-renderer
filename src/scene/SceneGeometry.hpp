#pragma once
#include "assets/ObjLoader.hpp"
#include <cmath>

// 原创的程序化展示几何，不需要第三方网格资源。
inline MeshData MakeSphere() {
    MeshData result;
    constexpr int stacks = 32;
    constexpr int slices = 48;
    constexpr float pi = 3.14159265359f;

    for (int y = 0; y <= stacks; ++y) {
        for (int x = 0; x <= slices; ++x) {
            float u = float(x) / slices;
            float v = float(y) / stacks;
            float nx = std::sin(v * pi) * std::cos(u * 2 * pi);
            float ny = std::cos(v * pi);
            float nz = std::sin(v * pi) * std::sin(u * 2 * pi);
            result.vertices.push_back({{nx, ny, nz}, {1, 1, 1}, {nx, ny, nz}, {u, v}});
        }
    }

    for (int y = 0; y < stacks; ++y) {
        for (int x = 0; x < slices; ++x) {
            unsigned a = y * (slices + 1) + x, b = a + slices + 1;
            result.indices.insert(result.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    }

    return result;
}
