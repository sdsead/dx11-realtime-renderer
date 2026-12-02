#include "renderer/passes/StudioBackdrop.hpp"
#include <d3dcompiler.h>

bool StudioBackdrop::Initialize(ID3D11Device* device, const std::filesystem::path& shader) {
    Microsoft::WRL::ComPtr<ID3DBlob> code, errors;
    auto compile = [&](const char* entry, const char* target) {
        code.Reset();
        errors.Reset();
        const auto hr = D3DCompileFromFile(shader.c_str(), nullptr, nullptr, entry, target,
                                           D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors);
        if (FAILED(hr) && errors) {
            OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
        }

        return SUCCEEDED(hr);
    };

    if (!compile("BackdropVS", "vs_5_0") ||
        FAILED(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vs_))) {
        return false;
    }

    if (!compile("BackdropPS", "ps_5_0") ||
        FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &ps_))) {
        return false;
    }

    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = 16;
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = FALSE;
    return SUCCEEDED(device->CreateBuffer(&buffer, nullptr, &constants_)) &&
           SUCCEEDED(device->CreateRasterizerState(&raster, &raster_)) &&
           SUCCEEDED(device->CreateDepthStencilState(&depth, &depth_));
}

void StudioBackdrop::Draw(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, UINT width,
                          UINT height) {
    // 这是先画的全屏背景，不是天空盒或场景几何；关闭深度后需由后续Pass恢复。
    const float data[4] = {1.f / width, 1.f / height, 0, 0};
    context->UpdateSubresource(constants_.Get(), 0, nullptr, data, 0, 0);
    auto* buffer = constants_.Get();
    context->PSSetConstantBuffers(2, 1, &buffer);
    context->OMSetRenderTargets(1, &target, nullptr);
    context->OMSetDepthStencilState(depth_.Get(), 0);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(raster_.Get());
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs_.Get(), nullptr, 0);
    context->PSSetShader(ps_.Get(), nullptr, 0);
    context->Draw(3, 0);
}
