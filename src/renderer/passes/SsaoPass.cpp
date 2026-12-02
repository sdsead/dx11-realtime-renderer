#include "renderer/passes/SsaoPass.hpp"
#include <d3dcompiler.h>
#include <utility>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iostream>

using Microsoft::WRL::ComPtr;
using namespace DirectX;
#ifdef DX11_VALIDATION
bool FailSsaoTextureForValidation();
#endif

namespace {
struct GeometryConstants {
    // 对应ssao.hlsl的b0；此Pass有自己的布局，不复用主场景的SceneConstants。
    XMFLOAT4X4 world_view_projection, world_view, normal_view;
    XMFLOAT4 alpha_options;
};

struct EvaluationConstants {
    XMFLOAT4X4 projection, inverse_projection;
    XMFLOAT4 kernel[16];
    XMFLOAT4 settings, dimensions;
};

struct LightingConstants {
    XMFLOAT4 screen, guide;
};

static_assert(sizeof(GeometryConstants) == 208 && sizeof(EvaluationConstants) == 416 &&
                  sizeof(LightingConstants) == 32,
              "SSAO CPU/HLSL layout mismatch");
bool Compile(const std::filesystem::path& path, const char* entry, const char* target,
             ComPtr<ID3DBlob>& code) {
    ComPtr<ID3DBlob> errors;
    const UINT flags = D3DCOMPILE_ENABLE_STRICTNESS |
#ifdef _DEBUG
                       D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
                       D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
    HRESULT hr = D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target,
                                    flags, 0, code.ReleaseAndGetAddressOf(), &errors);
    if (FAILED(hr) && errors) {
        const auto* message = static_cast<const char*>(errors->GetBufferPointer());
        OutputDebugStringA(message);
        std::cerr << message;
    }

    return SUCCEEDED(hr);
}

void UnbindInputs(ID3D11DeviceContext* context) {
    ID3D11ShaderResourceView* empty[5]{};
    context->PSSetShaderResources(0, 5, empty);
}
}

bool SsaoPass::Initialize(ID3D11Device* device, const std::filesystem::path& shader) {
    device_ = device;
    ComPtr<ID3DBlob> code;

    if (!Compile(shader, "GeometryVS", "vs_5_0", code) ||
        FAILED(device_->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                           &geometry_vs_))) {
        return false;
    }

    const D3D11_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MeshVertex, position),
         D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(MeshVertex, normal),
         D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(MeshVertex, uv), D3D11_INPUT_PER_VERTEX_DATA,
         0}};
    if (FAILED(device_->CreateInputLayout(elements, 3, code->GetBufferPointer(), code->GetBufferSize(),
                                          &geometry_layout_))) {
        return false;
    }

    if (!Compile(shader, "SkinGeometryVS", "vs_5_0", code) ||
        FAILED(device_->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                           &skinned_vs_))) {
        return false;
    }

    const D3D11_INPUT_ELEMENT_DESC skin_elements[] = {
        elements[0],
        elements[1],
        elements[2],
        {"BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_UINT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    if (FAILED(device_->CreateInputLayout(skin_elements, 5, code->GetBufferPointer(), code->GetBufferSize(),
                                          &skinned_layout_))) {
        return false;
    }

    if (!Compile(shader, "FullscreenVS", "vs_5_0", code) ||
        FAILED(device_->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                           &fullscreen_vs_))) {
        return false;
    }

    const char* entries[] = {"GeometryPS", "SsaoPS", "BlurPS", "DebugPS"};
    ComPtr<ID3D11PixelShader>* shaders[] = {&geometry_ps_, &ao_ps_, &blur_ps_, &debug_ps_};

    for (int i = 0; i < 4; ++i) {
        if (!Compile(shader, entries[i], "ps_5_0", code) ||
            FAILED(device_->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                              shaders[i]->GetAddressOf()))) {
            return false;
        }
    }

    D3D11_BUFFER_DESC buffer{};
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    buffer.ByteWidth = sizeof(GeometryConstants);

    if (FAILED(device_->CreateBuffer(&buffer, nullptr, &geometry_constants_))) {
        return false;
    }

    buffer.ByteWidth = sizeof(EvaluationConstants);
    if (FAILED(device_->CreateBuffer(&buffer, nullptr, &evaluation_constants_))) {
        return false;
    }

    buffer.ByteWidth = sizeof(LightingConstants);
    if (FAILED(device_->CreateBuffer(&buffer, nullptr, &lighting_constants_))) {
        return false;
    }

    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;

    if (FAILED(device_->CreateSamplerState(&sampler, &point_sampler_))) {
        return false;
    }

    const UINT opaque = 0xffffffff;
    D3D11_TEXTURE2D_DESC opaque_desc{};
    opaque_desc.Width = opaque_desc.Height = opaque_desc.MipLevels = opaque_desc.ArraySize = 1;
    opaque_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    opaque_desc.SampleDesc.Count = 1;
    opaque_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA opaque_data{&opaque, sizeof(UINT), 0};
    ComPtr<ID3D11Texture2D> opaque_texture;

    if (FAILED(device_->CreateTexture2D(&opaque_desc, &opaque_data, &opaque_texture)) ||
        FAILED(device_->CreateShaderResourceView(opaque_texture.Get(), nullptr, &opaque_alpha_view_))) {
        return false;
    }

    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;

    if (FAILED(device_->CreateRasterizerState(&raster, &raster_state_))) {
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depth.DepthFunc = D3D11_COMPARISON_LESS;

    if (FAILED(device_->CreateDepthStencilState(&depth, &geometry_depth_))) {
        return false;
    }

    depth.DepthEnable = FALSE;
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    return SUCCEEDED(device_->CreateDepthStencilState(&depth, &no_depth_));
}

bool SsaoPass::Resize(ID3D11DeviceContext* context, UINT width, UINT height) {
    if (!width || !height || !device_) {
        return false;
    }

    auto next = *this;
    // 几何数据保持内部场景全分辨率，昂贵的AO采样与滤波只用半宽半高。
    next.width_ = width;
    next.height_ = height;
    next.ao_width_ = (width + 1) / 2;
    next.ao_height_ = (height + 1) / 2;
    auto color = [&](UINT w, UINT h, DXGI_FORMAT format, ComPtr<ID3D11Texture2D>& texture,
                     ComPtr<ID3D11RenderTargetView>& target, ComPtr<ID3D11ShaderResourceView>& view) {
#ifdef DX11_VALIDATION
        if (FailSsaoTextureForValidation()) {
            return false;
        }
#endif
        D3D11_TEXTURE2D_DESC description{};
        description.Width = w;
        description.Height = h;
        description.MipLevels = description.ArraySize = 1;
        description.Format = format;
        description.SampleDesc.Count = 1;
        description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        return SUCCEEDED(device_->CreateTexture2D(&description, nullptr, &texture)) &&
               SUCCEEDED(device_->CreateRenderTargetView(texture.Get(), nullptr, &target)) &&
               SUCCEEDED(device_->CreateShaderResourceView(texture.Get(), nullptr, &view));
    };

    if (!color(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, next.geometry_texture_, next.geometry_target_,
               next.geometry_view_) ||
        !color(next.ao_width_, next.ao_height_, DXGI_FORMAT_R8_UNORM, next.raw_texture_, next.raw_target_,
               next.raw_view_) ||
        !color(next.ao_width_, next.ao_height_, DXGI_FORMAT_R8_UNORM, next.filtered_texture_,
               next.filtered_target_, next.filtered_view_)) {
        return false;
    }

    D3D11_TEXTURE2D_DESC description{};
    description.Width = width;
    description.Height = height;
    description.MipLevels = description.ArraySize = 1;
    description.Format = DXGI_FORMAT_D32_FLOAT;
    description.SampleDesc.Count = 1;
    description.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    if (FAILED(device_->CreateTexture2D(&description, nullptr, &next.depth_texture_)) ||
        FAILED(device_->CreateDepthStencilView(next.depth_texture_.Get(), nullptr, &next.depth_target_))) {
        return false;
    }
    // 几何w=0表示背景；可见度1表示完全不遮蔽，不是“黑色AO”。
    const float empty[] = {0, 0, 0, 0}, white[] = {1, 1, 1, 1};
    context->ClearRenderTargetView(next.geometry_target_.Get(), empty);
    context->ClearRenderTargetView(next.raw_target_.Get(), white);
    context->ClearRenderTargetView(next.filtered_target_.Get(), white);
    UnbindInputs(context);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    *this = std::move(next);
    return true;
}

void SsaoPass::BeginGeometry(ID3D11DeviceContext* context) {
    // 输出视空间法线XYZ与线性深度Z；另用DSV做可见性测试，二者用途不同。
    UnbindInputs(context);
    auto* target = geometry_target_.Get();
    context->OMSetRenderTargets(1, &target, depth_target_.Get());
    const float empty[] = {0, 0, 0, 0};
    context->ClearRenderTargetView(target, empty);
    context->ClearDepthStencilView(depth_target_.Get(), D3D11_CLEAR_DEPTH, 1, 0);
    D3D11_VIEWPORT viewport{0, 0, float(width_), float(height_), 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(raster_state_.Get());
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context->OMSetDepthStencilState(geometry_depth_.Get(), 0);
    context->IASetInputLayout(geometry_layout_.Get());
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->GSSetShader(nullptr, nullptr, 0);
    context->VSSetShader(geometry_vs_.Get(), nullptr, 0);
    context->PSSetShader(geometry_ps_.Get(), nullptr, 0);
    auto* buffer = geometry_constants_.Get();
    context->VSSetConstantBuffers(0, 1, &buffer);
    context->PSSetConstantBuffers(0, 1, &buffer);
}

void SsaoPass::DrawGeometry(ID3D11DeviceContext* context, const Mesh& mesh, const XMMATRIX& world,
                            const XMMATRIX& view, const XMMATRIX& projection, UINT first_index,
                            UINT index_count, ID3D11ShaderResourceView* alpha_texture,
                            ID3D11SamplerState* alpha_sampler, float alpha_cutoff) {
    context->IASetInputLayout(geometry_layout_.Get());
    context->VSSetShader(geometry_vs_.Get(), nullptr, 0);
    PrepareGeometry(context, world, view, projection, alpha_texture, alpha_sampler, alpha_cutoff);

    if (index_count) {
        mesh.DrawRange(*context, first_index, index_count);
    } else {
        mesh.Draw(*context);
    }
}

void SsaoPass::DrawSkinnedGeometry(ID3D11DeviceContext* context, const SkinnedMesh& mesh,
                                   const XMMATRIX& world, const XMMATRIX& view, const XMMATRIX& projection,
                                   UINT first, UINT count, ID3D11ShaderResourceView* alpha,
                                   ID3D11SamplerState* sampler, float cutoff) {
    context->IASetInputLayout(skinned_layout_.Get());
    context->VSSetShader(skinned_vs_.Get(), nullptr, 0);
    PrepareGeometry(context, world, view, projection, alpha, sampler, cutoff);
    mesh.DrawRange(*context, first, count);
}

void SsaoPass::PrepareGeometry(ID3D11DeviceContext* context, const XMMATRIX& world, const XMMATRIX& view,
                               const XMMATRIX& projection, ID3D11ShaderResourceView* alpha_texture,
                               ID3D11SamplerState* alpha_sampler, float alpha_cutoff) {
    GeometryConstants constants{};
    XMStoreFloat4x4(&constants.world_view_projection, XMMatrixTranspose(world * view * projection));
    XMStoreFloat4x4(&constants.world_view, XMMatrixTranspose(world * view));
    // HLSL 默认column-major读取后成为 inverse-transpose(world*view)。
    XMStoreFloat4x4(&constants.normal_view, XMMatrixInverse(nullptr, world * view));
    constants.alpha_options = {alpha_texture && alpha_cutoff >= 0 ? 1.f : 0.f, alpha_cutoff, 0, 0};
    // 预通道也做同样的发片镂空，否则主画面透明处仍会产生实心AO轮廓。
    if (!alpha_texture) {
        alpha_texture = opaque_alpha_view_.Get();
    }

    if (!alpha_sampler) {
        alpha_sampler = point_sampler_.Get();
    }

    context->PSSetShaderResources(4, 1, &alpha_texture);
    context->PSSetSamplers(1, 1, &alpha_sampler);
    context->UpdateSubresource(geometry_constants_.Get(), 0, nullptr, &constants, 0, 0);
}

void SsaoPass::Fullscreen(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
                          ID3D11PixelShader* shader, UINT width, UINT height) {
    // 全屏三角形由SV_VertexID生成，无顶点缓冲；关闭深度测试覆盖整个目标。
    context->OMSetRenderTargets(1, &target, nullptr);
    D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(raster_state_.Get());
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context->OMSetDepthStencilState(no_depth_.Get(), 0);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->GSSetShader(nullptr, nullptr, 0);
    context->VSSetShader(fullscreen_vs_.Get(), nullptr, 0);
    context->PSSetShader(shader, nullptr, 0);
    context->Draw(3, 0);
}

void SsaoPass::Evaluate(ID3D11DeviceContext* context, const XMMATRIX& projection,
                        const SsaoSettings& settings) {
    context->OMSetRenderTargets(0, nullptr, nullptr);
    UnbindInputs(context);
    EvaluationConstants constants{};
    XMStoreFloat4x4(&constants.projection, XMMatrixTranspose(projection));
    XMStoreFloat4x4(&constants.inverse_projection, XMMatrixTranspose(XMMatrixInverse(nullptr, projection)));
    // 固定的半球采样核，近中心更密；不随帧随机变化，避免时间上的噪声闪烁。
    for (int i = 0; i < 16; ++i) {
        const float t = (i + 0.5f) / 16;
        const float angle = i * 2.39996323f;
        const float z = t;
        const float r = std::sqrt(1 - z * z);
        const float scale = 0.1f + 0.9f * t * t;
        constants.kernel[i] = {std::cos(angle) * r * scale, std::sin(angle) * r * scale, z * scale, 0};
    }

    const float depth_scale = (std::max)(settings.radius * 0.15f, 0.001f);
    constants.settings = {settings.radius, settings.bias, 1.f / ao_width_, 1.f / ao_height_};
    constants.dimensions = {float(width_), float(height_), depth_scale, 0};
    context->UpdateSubresource(evaluation_constants_.Get(), 0, nullptr, &constants, 0, 0);
    auto* buffer = evaluation_constants_.Get();
    context->PSSetConstantBuffers(2, 1, &buffer);
    auto* sampler = point_sampler_.Get();
    context->PSSetSamplers(0, 1, &sampler);
    auto* geometry = geometry_view_.Get();
    context->PSSetShaderResources(0, 1, &geometry);
    // 两个独立目标：先写原始可见度，再读它进行深度/法线引导的保边滤波。
    Fullscreen(context, raw_target_.Get(), ao_ps_.Get(), ao_width_, ao_height_);
    auto* raw = raw_view_.Get();
    context->OMSetRenderTargets(0, nullptr, nullptr); // 写完后解绑，再转为SRV。
    context->PSSetShaderResources(1, 1, &raw);
    Fullscreen(context, filtered_target_.Get(), blur_ps_.Get(), ao_width_, ao_height_);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    UnbindInputs(context);
}

void SsaoPass::BindForLighting(ID3D11DeviceContext* context, bool enabled, const SsaoSettings& settings) {
    // t2/t3/s2和b1对应ssao_sampling.hlsli；材质只在环境项中使用遮蔽系数。
    LightingConstants constants{
        {1.f / width_, 1.f / height_, std::clamp(settings.strength, 0.f, 1.f), enabled ? 1.f : 0.f},
        {settings.radius, (std::max)(settings.radius * 0.15f, 0.001f), 0, 0}};
    context->UpdateSubresource(lighting_constants_.Get(), 0, nullptr, &constants, 0, 0);
    auto* buffer = lighting_constants_.Get();
    context->PSSetConstantBuffers(1, 1, &buffer);
    ID3D11ShaderResourceView* resources[] = {filtered_view_.Get(), geometry_view_.Get()};
    context->PSSetShaderResources(2, 2, resources);
    auto* sampler = point_sampler_.Get();
    context->PSSetSamplers(2, 1, &sampler);
}

void SsaoPass::DrawDebug(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
                         const SsaoSettings& settings, bool enabled) {
    BindForLighting(context, enabled, settings);
    Fullscreen(context, target, debug_ps_.Get(), width_, height_);
}
