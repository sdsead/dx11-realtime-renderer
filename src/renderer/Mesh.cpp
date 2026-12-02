#include "renderer/Mesh.hpp"

#include <cstdint>
#include <limits>
#include <utility>

bool Mesh::Initialize(ID3D11Device& device, const MeshData& mesh_data) {
    if (mesh_data.vertices.empty() || mesh_data.indices.empty()) {
        return false;
    }

    const std::size_t vertex_bytes = mesh_data.vertices.size() * sizeof(MeshVertex);
    const std::size_t index_bytes = mesh_data.indices.size() * sizeof(std::uint32_t);
    const std::size_t maximum_buffer_size = (std::numeric_limits<UINT>::max)();

    if (vertex_bytes > maximum_buffer_size || index_bytes > maximum_buffer_size ||
        mesh_data.indices.size() > maximum_buffer_size) {
        return false;
    }

    // 静态几何一次上传后不再改CPU顶点；动画通过Shader中的骨骼矩阵变形。
    D3D11_BUFFER_DESC vertex_description{};
    vertex_description.ByteWidth = static_cast<UINT>(vertex_bytes);
    vertex_description.Usage = D3D11_USAGE_IMMUTABLE;
    vertex_description.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vertex_data{};
    vertex_data.pSysMem = mesh_data.vertices.data();

    Microsoft::WRL::ComPtr<ID3D11Buffer> vertex_buffer;
    if (FAILED(device.CreateBuffer(&vertex_description, &vertex_data, vertex_buffer.GetAddressOf()))) {
        return false;
    }

    D3D11_BUFFER_DESC index_description{};
    index_description.ByteWidth = static_cast<UINT>(index_bytes);
    index_description.Usage = D3D11_USAGE_IMMUTABLE;
    index_description.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA index_data{};
    index_data.pSysMem = mesh_data.indices.data();

    Microsoft::WRL::ComPtr<ID3D11Buffer> index_buffer;
    if (FAILED(device.CreateBuffer(&index_description, &index_data, index_buffer.GetAddressOf()))) {
        return false;
    }

    vertex_buffer_ = std::move(vertex_buffer);
    index_buffer_ = std::move(index_buffer);
    index_count_ = static_cast<UINT>(mesh_data.indices.size());
    return true;
}

void Mesh::Draw(ID3D11DeviceContext& context) const {
    DrawRange(context, 0, index_count_);
}

void Mesh::DrawRange(ID3D11DeviceContext& context, UINT first_index, UINT index_count) const {
    // 此处只绑定几何并提交索引范围；Shader、材质与绘制目标由调用方先准备。
    const UINT stride = sizeof(MeshVertex);
    const UINT offset = 0;
    ID3D11Buffer* vertex_buffer = vertex_buffer_.Get();
    context.IASetVertexBuffers(0, 1, &vertex_buffer, &stride, &offset);
    context.IASetIndexBuffer(index_buffer_.Get(), DXGI_FORMAT_R32_UINT, 0);
    context.DrawIndexed(index_count, first_index, 0);
}
