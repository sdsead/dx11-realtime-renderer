#include "renderer/SkinnedMesh.hpp"
#include <array>

bool SkinnedMesh::Initialize(ID3D11Device* device, const SkinnedAsset& asset) {
    // 复用普通Mesh的几何流，骨骼索引/权重单独放slot 1，姿态矩阵放VS的b3。
    MeshData base;
    base.indices = asset.indices;
    std::vector<SkinWeights> skin;

    for (const auto& v : asset.vertices) {
        base.vertices.push_back(v.vertex);
        skin.push_back(v.skin);
    }

    if (!mesh_.Initialize(*device, base)) {
        return false;
    }

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>(skin.size() * sizeof(SkinWeights));
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data{skin.data(), 0, 0};

    if (FAILED(device->CreateBuffer(&desc, &data, &weights_))) {
        return false;
    }

    desc.ByteWidth = 256 * sizeof(DirectX::XMFLOAT4X4);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    return SUCCEEDED(device->CreateBuffer(&desc, nullptr, &palette_));
}

void SkinnedMesh::UploadPose(ID3D11DeviceContext* context, const std::vector<DirectX::XMFLOAT4X4>& palette) {
    // CPU行向量矩阵转置上传，与skinning.hlsli的列主序矩阵存储约定匹配。
    // 每帧只改这组矩阵，不重新上传整个人物顶点。
    std::array<DirectX::XMFLOAT4X4, 256> data{};
    for (std::size_t i = 0; i < palette.size(); ++i) {
        DirectX::XMStoreFloat4x4(&data[i], DirectX::XMMatrixTranspose(DirectX::XMLoadFloat4x4(&palette[i])));
    }

    context->UpdateSubresource(palette_.Get(), 0, nullptr, data.data(), 0, 0);
}

void SkinnedMesh::DrawRange(ID3D11DeviceContext& context, UINT first, UINT count) const {
    auto* buffer = weights_.Get();
    const UINT stride = sizeof(SkinWeights);
    const UINT offset = 0;
    context.IASetVertexBuffers(1, 1, &buffer, &stride, &offset);
    buffer = palette_.Get();
    context.VSSetConstantBuffers(3, 1, &buffer);
    mesh_.DrawRange(context, first, count);
}
