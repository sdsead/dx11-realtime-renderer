#pragma once

#include "assets/ObjLoader.hpp"

#include <d3d11.h>
#include <wrl/client.h>

// 场景只提交初始化成功的网格；绘制范围由资源加载器建立。
class Mesh {
  public:
    Mesh() = default;
    Mesh(const Mesh&) = delete;
    Mesh& operator=(const Mesh&) = delete;
    Mesh(Mesh&&) = default;
    Mesh& operator=(Mesh&&) = default;

    bool Initialize(ID3D11Device& device, const MeshData& mesh_data);
    void Draw(ID3D11DeviceContext& context) const;
    void DrawRange(ID3D11DeviceContext& context, UINT first_index, UINT index_count) const;

  private:
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertex_buffer_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> index_buffer_;
    UINT index_count_ = 0;
};
