#include "renderer/EnvironmentLighting.hpp"
#include <d3dcompiler.h>
#include <algorithm>
#include <array>

using Microsoft::WRL::ComPtr;
namespace {
bool Compile(const std::filesystem::path& path, const char* entry, const char* target,
             ComPtr<ID3DBlob>& code) {
    ComPtr<ID3DBlob> errors;
    // 预计算始终优化，Debug运行也不逐帧执行这些积分。
    const auto hr =
        D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target,
                           D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(hr) && errors) {
        OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
    }

    return SUCCEEDED(hr);
}
}

bool EnvironmentLighting::Initialize(ID3D11Device* device, ID3D11DeviceContext* context,
                                     const std::filesystem::path& path) {
    ComPtr<ID3DBlob> code;
    ComPtr<ID3D11VertexShader> vertex;
    std::array<ComPtr<ID3D11PixelShader>, 3> pixels;

    if (!Compile(path, "FullscreenVS", "vs_5_0", code) ||
        FAILED(
            device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vertex))) {
        return false;
    }

    const char* entries[] = {"IrradiancePS", "PrefilterPS", "IntegratePS"};
    for (size_t i = 0; i < pixels.size(); ++i) {
        code.Reset();
        if (!Compile(path, entries[i], "ps_5_0", code) ||
            FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                             &pixels[i]))) {
            return false;
        }
    }

    ComPtr<ID3D11Buffer> constants;
    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = 16;
    buffer.Usage = D3D11_USAGE_DEFAULT;
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

    if (FAILED(device->CreateBuffer(&buffer, nullptr, &constants))) {
        return false;
    }

    ComPtr<ID3D11RasterizerState> raster;
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ComPtr<ID3D11DepthStencilState> depth;
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = FALSE;

    if (FAILED(device->CreateRasterizerState(&rd, &raster)) ||
        FAILED(device->CreateDepthStencilState(&dd, &depth))) {
        return false;
    }

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;

    if (FAILED(device->CreateSamplerState(&sd, &sampler))) {
        return false;
    }

    std::array<ComPtr<ID3D11ShaderResourceView>, 3> views;
    // t5以上不与主材质、阴影和SSAO资源槽重叠。
    ID3D11ShaderResourceView* empty[3]{};
    context->PSSetShaderResources(5, 3, empty);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vertex.Get(), nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->RSSetState(raster.Get());
    context->OMSetDepthStencilState(depth.Get(), 0);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    auto* cb = constants.Get();
    context->PSSetConstantBuffers(6, 1, &cb);

    for (unsigned kind = 0; kind < 3; ++kind) {
        const unsigned size = kind == 0 ? 16u : 128u;
        const unsigned levels = kind == 1 ? ReflectionMips : 1u;
        const unsigned faces = kind == 2 ? 1u : 6u;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = size;
        td.ArraySize = faces;
        td.MipLevels = levels;
        td.Format = kind == 2 ? DXGI_FORMAT_R16G16_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;

        if (faces == 6) {
            td.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        }

        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &texture))) {
            return false;
        }

        context->PSSetShader(pixels[kind].Get(), nullptr, 0);
        for (unsigned face = 0; face < faces; ++face) {
            for (unsigned mip = 0; mip < levels; ++mip) {
                const unsigned width = (std::max)(1u, size >> mip);
                D3D11_RENDER_TARGET_VIEW_DESC target_desc{};
                target_desc.Format = td.Format;
                target_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                target_desc.Texture2DArray = {mip, face, 1};
                ComPtr<ID3D11RenderTargetView> target;

                if (FAILED(device->CreateRenderTargetView(texture.Get(), &target_desc, &target))) {
                    return false;
                }

                const float settings[] = {float(face), levels > 1 ? float(mip) / float(levels - 1) : 0.f,
                                          float(width), float(width)};
                context->UpdateSubresource(constants.Get(), 0, nullptr, settings, 0, 0);
                D3D11_VIEWPORT viewport{0, 0, float(width), float(width), 0, 1};
                context->RSSetViewports(1, &viewport);
                auto* rt = target.Get();
                context->OMSetRenderTargets(1, &rt, nullptr);
                context->Draw(3, 0);
            }
        }

        context->OMSetRenderTargets(0, nullptr, nullptr);
        // 显式选择cube/2D视图，避免ArraySize=6被当作普通纹理数组。
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = td.Format;

        if (faces == 6) {
            srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            srv.TextureCube = {0, levels};
        } else {
            srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srv.Texture2D = {0, 1};
        }

        if (FAILED(device->CreateShaderResourceView(texture.Get(), &srv, &views[kind]))) {
            return false;
        }
    }

    context->PSSetShader(nullptr, nullptr, 0);
    context->VSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* null_buffer = nullptr;
    context->PSSetConstantBuffers(6, 1, &null_buffer);
    irradiance_ = std::move(views[0]);
    reflection_ = std::move(views[1]);
    brdf_ = std::move(views[2]);
    sampler_ = std::move(sampler);
    return true;
}

void EnvironmentLighting::Bind(ID3D11DeviceContext* context) const {
    ID3D11ShaderResourceView* resources[] = {irradiance_.Get(), reflection_.Get(), brdf_.Get()};
    context->PSSetShaderResources(5, 3, resources);
    auto* sampler = sampler_.Get();
    context->PSSetSamplers(3, 1, &sampler);
}
