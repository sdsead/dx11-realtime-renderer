#pragma once
#include "renderer/Mesh.hpp"
#include "assets/SkinnedAsset.hpp"
class SkinnedMesh {
  public:
    bool Initialize(ID3D11Device* device, const SkinnedAsset& asset);
    void UploadPose(ID3D11DeviceContext* context, const std::vector<DirectX::XMFLOAT4X4>& palette);
    void DrawRange(ID3D11DeviceContext& context, UINT first, UINT count) const;

  private:
    Mesh mesh_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> weights_, palette_;
};
