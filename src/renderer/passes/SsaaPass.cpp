#include "renderer/passes/SsaaPass.hpp"

#include <d3dcompiler.h>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace {
bool Compile(const std::filesystem::path& path, const char* entry, const char* profile,
             ComPtr<ID3DBlob>& code) {
    ComPtr<ID3DBlob> error;
    const HRESULT result = D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry,
                                              profile, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &error);
    if (FAILED(result) && error) {
        OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
    }

    return SUCCEEDED(result);
}

void Unbind(ID3D11DeviceContext* context) {
    ID3D11ShaderResourceView* empty[4]{};
    context->PSSetShaderResources(0, 4, empty);
    context->OMSetRenderTargets(0, nullptr, nullptr);
}
}

bool SsaaPass::Initialize(ID3D11Device* device, const std::filesystem::path& shader) {
    if (!device) {
        return false;
    }

    device_ = device;
    ComPtr<ID3DBlob> code;

    if (!Compile(shader, "FullscreenVS", "vs_5_0", code) ||
        FAILED(
            device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vertex_))) {
        return false;
    }

    code.Reset();
    if (!Compile(shader, "ResolvePS", "ps_5_0", code) ||
        FAILED(
            device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &pixel_))) {
        return false;
    }

    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = 16;
    buffer.Usage = D3D11_USAGE_DEFAULT;
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

    if (FAILED(device->CreateBuffer(&buffer, nullptr, &output_constants_))) {
        return false;
    }

    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = FALSE;
    return SUCCEEDED(device->CreateRasterizerState(&raster, &raster_)) &&
           SUCCEEDED(device->CreateDepthStencilState(&depth, &no_depth_));
}

bool SsaaPass::Resize(ID3D11DeviceContext* context, UINT width, UINT height, bool enabled, bool hdr,
                      bool offscreen) {
    // SSAA开时宽高各乘2，即每个输出像素对应4个场景像素，不是2个样本。
    // SSAA关但HDR开时仍保留1倍浮点缓冲，以便最终统一进行色调映射。
    if (!device_ || !context || !width || !height ||
        width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / (enabled ? 2u : 1u) ||
        height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / (enabled ? 2u : 1u)) {
        return false;
    }

    ComPtr<ID3D11Texture2D> color, depth_texture;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11DepthStencilView> depth;
    const UINT scale = enabled ? 2 : 1;

    if (enabled || hdr || offscreen) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width * scale;
        desc.Height = height * scale;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; // 存线性光照，不提前编码sRGB。
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &color)) ||
            FAILED(device_->CreateRenderTargetView(color.Get(), nullptr, &target)) ||
            FAILED(device_->CreateShaderResourceView(color.Get(), nullptr, &view))) {
            return false;
        }

        desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &depth_texture)) ||
            FAILED(device_->CreateDepthStencilView(depth_texture.Get(), nullptr, &depth))) {
            return false;
        }
    }
    // 创建失败时保持旧资源和尺寸；成功后再解绑并提交。
    Unbind(context);
    color_ = std::move(color);
    target_ = std::move(target);
    view_ = std::move(view);
    depth_texture_ = std::move(depth_texture);
    depth_ = std::move(depth);
    output_width_ = width;
    output_height_ = height;
    width_ = width * scale;
    height_ = height * scale;
    enabled_ = enabled;
    hdr_ = hdr;
    return true;
}

void SsaaPass::Resolve(ID3D11DeviceContext* context, ID3D11RenderTargetView* output, float exposure,
                       ID3D11ShaderResourceView* input) {
    // 先把离屏纹理从写目标变为采样输入，再用全屏PS得到窗口分辨率结果。
    if (!target_ || !context || !output) {
        return;
    }

    Unbind(context); // 从高分辨率RTV切换为SRV，防止读写冲突。
    context->OMSetRenderTargets(1, &output, nullptr);
    D3D11_VIEWPORT viewport{0, 0, float(output_width_), float(output_height_), 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(raster_.Get());
    context->OMSetDepthStencilState(no_depth_.Get(), 0);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->GSSetShader(nullptr, nullptr, 0);
    context->VSSetShader(vertex_.Get(), nullptr, 0);
    context->PSSetShader(pixel_.Get(), nullptr, 0);
    const float settings[4] = {enabled_ ? 2.f : 1.f, hdr_ ? 1.f : 0.f, exposure, 0.f};
    context->UpdateSubresource(output_constants_.Get(), 0, nullptr, settings, 0, 0);
    auto* constants = output_constants_.Get();
    context->PSSetConstantBuffers(5, 1, &constants);

    if (!input) {
        input = view_.Get();
    }

    context->PSSetShaderResources(0, 1, &input);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* empty = nullptr;
    context->PSSetShaderResources(0, 1, &empty);
}
