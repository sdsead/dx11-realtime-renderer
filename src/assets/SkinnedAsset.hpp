#pragma once
#include "assets/ObjLoader.hpp"
#include <DirectXMath.h>

// 每个顶点最多受4个调色板条目影响；joints索引palette，不直接索引nodes。
struct SkinWeights {
    std::uint32_t joints[4];
    float weights[4];
};

struct SkinnedVertex {
    MeshVertex vertex;
    SkinWeights skin;
};

struct RigNode {
    std::int32_t parent;
    DirectX::XMFLOAT4X4 rest;
};

struct RigPalette {
    std::uint32_t node;
    DirectX::XMFLOAT4X4 inverse_bind;
};

struct HairChain {
    float stiffness;
    float gravity;
    float drag;
    float hit_radius;
    DirectX::XMFLOAT3 gravity_direction;
    std::vector<std::uint32_t> nodes;
};

struct HairCollider {
    std::uint32_t node;
    DirectX::XMFLOAT3 offset;
    float radius;
};

struct SkinnedAsset {
    // 离线转换好的骨骼缓存：基础网格、层级、绑定姿态及头发链一起加载。
    // display只负责展示空间对齐；模拟和骨架层级仍在缓存原始空间内处理。
    std::vector<RigNode> nodes;
    std::vector<RigPalette> palette;
    std::vector<SkinnedVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<ObjRange> ranges;
    std::vector<HairChain> chains;
    std::vector<HairCollider> colliders;
    DirectX::XMFLOAT4X4 display;
    std::uint32_t head = 0, neck = 0;
};

bool LoadSkinnedAsset(const std::filesystem::path& path, std::size_t material_count, SkinnedAsset& asset,
                      std::string& error);
