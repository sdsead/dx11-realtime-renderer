#include "animation/Skeleton.hpp"
#include <algorithm>
#include <cmath>
using namespace DirectX;
Skeleton::Skeleton(const SkinnedAsset& asset)
    : asset_(asset), local_(asset.nodes.size()), world_(asset.nodes.size()), children_(asset.nodes.size()) {
    for (std::uint32_t i = 0; i < asset.nodes.size(); ++i) {
        if (asset.nodes[i].parent >= 0) {
            children_[asset.nodes[i].parent].push_back(i);
        }
    }

    BeginPose(0);
}

void Skeleton::BeginPose(float yaw) {
    // 每步由rest重建基础姿态，避免转头角度逐帧累加；随后再叠加弹簧修正。
    for (std::size_t i = 0; i < local_.size(); ++i) {
        local_[i] = asset_.nodes[i].rest;
    }

    XMStoreFloat4x4(&local_[asset_.head],
                    XMMatrixRotationY(yaw) * XMLoadFloat4x4(&asset_.nodes[asset_.head].rest));
    UpdateWorld();
}

void Skeleton::UpdateNode(std::uint32_t node) {
    // 行向量约定：局部变换乘父节点全局变换；递归使子骨骼跟随父骨骼。
    auto world = XMLoadFloat4x4(&local_[node]);
    const auto parent = asset_.nodes[node].parent;

    if (parent >= 0) {
        world *= XMLoadFloat4x4(&world_[parent]);
    }

    XMStoreFloat4x4(&world_[node], world);
    for (auto child : children_[node]) {
        UpdateNode(child);
    }
}

void Skeleton::UpdateWorld() {
    for (std::uint32_t i = 0; i < local_.size(); ++i) {
        if (asset_.nodes[i].parent < 0) {
            UpdateNode(i);
        }
    }
}

XMMATRIX Skeleton::World(std::uint32_t node) const {
    return XMLoadFloat4x4(&world_[node]);
}

XMFLOAT3 Skeleton::Position(std::uint32_t node) const {
    XMFLOAT3 p;
    XMStoreFloat3(&p, World(node).r[3]);
    return p;
}

std::vector<XMFLOAT4X4> Skeleton::Palette() const {
    // 蒙皮矩阵 = 逆绑定矩阵 * 当前骨骼全局矩阵。
    // 先撤销绑定姿态，再放到当前姿态，不是直接把骨骼World当作顶点变换。
    std::vector<XMFLOAT4X4> result(asset_.palette.size());
    for (std::size_t i = 0; i < result.size(); ++i) {
        XMStoreFloat4x4(&result[i],
                        XMLoadFloat4x4(&asset_.palette[i].inverse_bind) * World(asset_.palette[i].node));
    }

    return result;
}

void Skeleton::SetWorldRotation(std::uint32_t node, FXMVECTOR from, FXMVECTOR to) {
    auto a = XMVector3Normalize(from), b = XMVector3Normalize(to);
    const float dot = std::clamp(XMVectorGetX(XMVector3Dot(a, b)), -1.f, 1.f);

    if (dot > .999999f) {
        return;
    }

    auto axis = XMVector3Cross(a, b);
    XMMATRIX delta;

    if (dot < -.9999f) {
        axis = XMVector3Normalize(XMVector3Cross(
            a, std::abs(XMVectorGetY(a)) < .9f ? XMVectorSet(0, 1, 0, 0) : XMVectorSet(1, 0, 0, 0)));
        delta = XMMatrixRotationAxis(axis, XM_PI);
    } else {
        delta = XMMatrixRotationQuaternion(XMQuaternionNormalize(XMVectorSetW(axis, 1 + dot)));
    }
    // 绕骨骼锚点施加方向修正，再乘父矩阵的逆求回局部变换，更新其子树。
    auto world = World(node);
    auto anchor = world.r[3];
    world = world * XMMatrixTranslationFromVector(-anchor) * delta * XMMatrixTranslationFromVector(anchor);
    const auto parent = asset_.nodes[node].parent;

    if (parent >= 0) {
        world *= XMMatrixInverse(nullptr, World(parent));
    }

    XMStoreFloat4x4(&local_[node], world);
    UpdateNode(node);
}
