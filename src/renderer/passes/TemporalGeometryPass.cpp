#include "renderer/passes/TemporalGeometryPass.hpp"
#include <d3dcompiler.h>
#include <cstddef>
#include <utility>
using namespace DirectX;
using Microsoft::WRL::ComPtr;

namespace {
struct Constants {
    XMFLOAT4X4 current_jittered, current_unjittered, previous_unjittered, current_view, previous_view;
    XMFLOAT4 options; // alpha开关、阈值、描边扩张、对象ID。
};

static_assert(sizeof(Constants) == 336, "Temporal geometry CPU/HLSL layout mismatch");

bool Compile(const std::filesystem::path& path, const char* entry, const char* target,
             ComPtr<ID3DBlob>& code) {
    ComPtr<ID3DBlob> errors;
    UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#ifdef _DEBUG
    flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
    flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
    const HRESULT result = D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry,
                                              target, flags, 0, code.ReleaseAndGetAddressOf(), &errors);
    if (FAILED(result) && errors) {
        OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
    }

    return SUCCEEDED(result);
}

void Unbind(ID3D11DeviceContext* context) {
    ID3D11ShaderResourceView* empty[6]{};
    context->PSSetShaderResources(0, 6, empty);
    context->OMSetRenderTargets(0, nullptr, nullptr);
}
} // namespace

bool TemporalGeometryPass::Initialize(ID3D11Device* device, const std::filesystem::path& shader) {
    device_ = device;
    ComPtr<ID3DBlob> code;

    if (!Compile(shader, "GeometryVS", "vs_5_0", code) ||
        FAILED(
            device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vertex_))) {
        return false;
    }

    const D3D11_INPUT_ELEMENT_DESC layout[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,
                                                offsetof(MeshVertex, position), D3D11_INPUT_PER_VERTEX_DATA,
                                                0},
                                               {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,
                                                offsetof(MeshVertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0},
                                               {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0,
                                                offsetof(MeshVertex, uv), D3D11_INPUT_PER_VERTEX_DATA, 0}};
    if (FAILED(device->CreateInputLayout(layout, 3, code->GetBufferPointer(), code->GetBufferSize(),
                                         &layout_)) ||
        !Compile(shader, "GeometryPS", "ps_5_0", code) ||
        FAILED(
            device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &pixel_))) {
        return false;
    }

    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = sizeof(Constants);
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

    if (FAILED(device->CreateBuffer(&buffer, nullptr, &constants_))) {
        return false;
    }

    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;

    if (FAILED(device->CreateRasterizerState(&raster, &solid_))) {
        return false;
    }

    raster.CullMode = D3D11_CULL_FRONT;
    if (FAILED(device->CreateRasterizerState(&raster, &outline_))) {
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depth.DepthFunc = D3D11_COMPARISON_LESS;

    if (FAILED(device->CreateDepthStencilState(&depth, &depth_state_))) {
        return false;
    }

    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;

    if (FAILED(device->CreateSamplerState(&sampler, &point_))) {
        return false;
    }

    D3D11_TEXTURE2D_DESC texture{};
    texture.Width = texture.Height = texture.MipLevels = texture.ArraySize = texture.SampleDesc.Count = 1;
    texture.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texture.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const UINT white = 0xffffffff;
    D3D11_SUBRESOURCE_DATA data{&white, 4, 0};
    ComPtr<ID3D11Texture2D> opaque;
    return SUCCEEDED(device->CreateTexture2D(&texture, &data, &opaque)) &&
           SUCCEEDED(device->CreateShaderResourceView(opaque.Get(), nullptr, &opaque_));
}

bool TemporalGeometryPass::Resize(ID3D11DeviceContext* context, UINT width, UINT height) {
    if (!width || !height) {
        return false;
    }

    ComPtr<ID3D11Texture2D> motion, guide, depth;
    ComPtr<ID3D11RenderTargetView> motion_target, guide_target;
    ComPtr<ID3D11ShaderResourceView> motion_view, guide_view;
    ComPtr<ID3D11DepthStencilView> depth_target;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &motion)) ||
        FAILED(device_->CreateRenderTargetView(motion.Get(), nullptr, &motion_target)) ||
        FAILED(device_->CreateShaderResourceView(motion.Get(), nullptr, &motion_view))) {
        return false;
    }

    desc.Format = DXGI_FORMAT_R32G32_FLOAT;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &guide)) ||
        FAILED(device_->CreateRenderTargetView(guide.Get(), nullptr, &guide_target)) ||
        FAILED(device_->CreateShaderResourceView(guide.Get(), nullptr, &guide_view))) {
        return false;
    }

    desc.Format = DXGI_FORMAT_D32_FLOAT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &depth)) ||
        FAILED(device_->CreateDepthStencilView(depth.Get(), nullptr, &depth_target))) {
        return false;
    }

    Unbind(context);
    motion_ = std::move(motion);
    guide_ = std::move(guide);
    depth_ = std::move(depth);
    motion_target_ = std::move(motion_target);
    guide_target_ = std::move(guide_target);
    motion_view_ = std::move(motion_view);
    guide_view_ = std::move(guide_view);
    depth_target_ = std::move(depth_target);
    width_ = width;
    height_ = height;
    return true;
}

void TemporalGeometryPass::Begin(ID3D11DeviceContext* context) {
    Unbind(context);
    ID3D11RenderTargetView* targets[] = {motion_target_.Get(), guide_target_.Get()};
    context->OMSetRenderTargets(2, targets, depth_target_.Get());
    const float zero[4]{};

    for (auto* target : targets) {
        context->ClearRenderTargetView(target, zero);
    }

    context->ClearDepthStencilView(depth_target_.Get(), D3D11_CLEAR_DEPTH, 1, 0);
    D3D11_VIEWPORT viewport{0, 0, float(width_), float(height_), 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(solid_.Get());
    context->OMSetDepthStencilState(depth_state_.Get(), 0);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context->IASetInputLayout(layout_.Get());
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->GSSetShader(nullptr, nullptr, 0);
    context->VSSetShader(vertex_.Get(), nullptr, 0);
    context->PSSetShader(pixel_.Get(), nullptr, 0);
    auto* buffer = constants_.Get();
    context->VSSetConstantBuffers(7, 1, &buffer);
    context->PSSetConstantBuffers(7, 1, &buffer);
}

void TemporalGeometryPass::Draw(ID3D11DeviceContext* context, const Mesh& mesh, const XMMATRIX& world,
                                const XMMATRIX& previous_world, const TemporalCameraMatrices& camera,
                                float object_id, UINT first, UINT count, ID3D11ShaderResourceView* alpha,
                                ID3D11SamplerState* sampler, float cutoff, float outline_width) {
    Constants data{};
    XMStoreFloat4x4(&data.current_jittered,
                    XMMatrixTranspose(world * camera.view * camera.jittered_projection));
    XMStoreFloat4x4(&data.current_unjittered, XMMatrixTranspose(world * camera.view * camera.projection));
    XMStoreFloat4x4(&data.previous_unjittered,
                    XMMatrixTranspose(previous_world * camera.previous_view * camera.previous_projection));
    XMStoreFloat4x4(&data.current_view, XMMatrixTranspose(world * camera.view));
    XMStoreFloat4x4(&data.previous_view, XMMatrixTranspose(previous_world * camera.previous_view));
    data.options = {alpha && cutoff >= 0 ? 1.f : 0.f, cutoff, outline_width, object_id};
    context->UpdateSubresource(constants_.Get(), 0, nullptr, &data, 0, 0);

    if (!alpha) {
        alpha = opaque_.Get();
    }

    if (!sampler) {
        sampler = point_.Get();
    }

    context->PSSetShaderResources(4, 1, &alpha);
    context->PSSetSamplers(1, 1, &sampler);
    context->RSSetState(outline_width > 0 ? outline_.Get() : solid_.Get());

    if (count) {
        mesh.DrawRange(*context, first, count);
    } else {
        mesh.Draw(*context);
    }
}
