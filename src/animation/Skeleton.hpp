#pragma once
#include "assets/SkinnedAsset.hpp"

// 保留SkinnedAsset引用，资源必须比骨架活得更久。
// 这里的World表示骨架层级的全局空间，尚未乘场景物体的ObjectWorld。
class Skeleton {
  public:
    explicit Skeleton(const SkinnedAsset& asset);
    void BeginPose(float head_yaw_radians);
    void SetWorldRotation(std::uint32_t node, DirectX::FXMVECTOR from, DirectX::FXMVECTOR to);
    void UpdateWorld();
    DirectX::XMMATRIX World(std::uint32_t node) const;
    DirectX::XMFLOAT3 Position(std::uint32_t node) const;
    std::vector<DirectX::XMFLOAT4X4> Palette() const;
    const SkinnedAsset& Asset() const {
        return asset_;
    }

  private:
    const SkinnedAsset& asset_;
    std::vector<DirectX::XMFLOAT4X4> local_, world_;
    std::vector<std::vector<std::uint32_t>> children_;
    void UpdateNode(std::uint32_t node);
};
