#include "renderer/passes/TaaPass.hpp"
#include <d3dcompiler.h>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace {
struct Constants {
    DirectX::XMFLOAT4 screen, jitter, settings;
};

static_assert(sizeof(Constants) == 48, "TAA CPU/HLSL layout mismatch");

void Unbind(ID3D11DeviceContext* context) {
    ID3D11ShaderResourceView* empty[6]{};
    context->PSSetShaderResources(0, 6, empty);
    context->OMSetRenderTargets(0, nullptr, nullptr);
}

/**
 * @brief 编译指定的 HLSL Shader。
 *
 * 根据指定的入口函数和 Shader Model 编译 HLSL 文件。
 * 编译失败时将错误信息输出到调试器。
 *
 * @param path HLSL 源文件路径。
 * @param entry Shader 入口函数名称。
 * @param target Shader 编译目标。
 * @param code 输出参数，接收编译生成的 Shader 字节码。
 * @return true 编译成功；false 编译失败。
 */
bool Compile(const std::filesystem::path& path, const char* entry, const char* target,
             ComPtr<ID3DBlob>& code) {
    ComPtr<ID3DBlob> errors;    //错误缓存
    UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;

#ifdef _DEBUG
    flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
    flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif

    const HRESULT result = D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry,
                                              target, flags, 0, code.ReleaseAndGetAddressOf(), &errors);
    if (FAILED(result) && errors) {
        OutputDebugStringA(static_cast<const char*>(errors -> GetBufferPointer()));
    }

    return SUCCEEDED(result);
}
} // namespace

bool TaaPass::Initialize(ID3D11Device* device, const std::filesystem::path& shader) {
    device_ = device;
    ComPtr<ID3DBlob> code;

    if (!Compile(shader, "FullscreenVS", "vs_5_0", code) ||
        FAILED(
            device -> CreateVertexShader(code -> GetBufferPointer(), code -> GetBufferSize(), nullptr, &vertex_))) {
        return false;
    }

    if (!Compile(shader, "ResolvePS", "ps_5_0", code) ||
        FAILED(
            device -> CreatePixelShader(code -> GetBufferPointer(), code -> GetBufferSize(), nullptr, &resolve_))) {
        return false;
    }

    if (!Compile(shader, "DebugPS", "ps_5_0", code) ||
        FAILED(
            device -> CreatePixelShader(code -> GetBufferPointer(), code -> GetBufferSize(), nullptr, &debug_))) {
        return false;
    }

    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = sizeof(Constants);
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

    if (FAILED(device -> CreateBuffer(&buffer, nullptr, &constants_))) {
        return false;
    }

    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = FALSE;

    if (FAILED(device->CreateRasterizerState(&raster, &raster_)) ||
        FAILED(device->CreateDepthStencilState(&depth, &no_depth_))) {
        return false;
    }

    D3D11_SAMPLER_DESC sampler{};

    sampler.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;

    if (FAILED(device->CreateSamplerState(&sampler, &linear_))) {
        return false;
    }

    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    return SUCCEEDED(device -> CreateSamplerState(&sampler, &point_));
}

bool TaaPass::Resize(ID3D11DeviceContext* context, UINT width, UINT height) {
    if (!width || !height) {
        return false;
    }

    std::array<Surface, 2> colors, guides;
    Surface rejection;
    auto create_surface = [&](DXGI_FORMAT format, Surface& surface) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = format;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        return SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, &surface.texture)) &&
               SUCCEEDED(device_->CreateRenderTargetView(surface.texture.Get(), nullptr, &surface.target)) &&
               SUCCEEDED(device_->CreateShaderResourceView(surface.texture.Get(), nullptr, &surface.view));
    };

    for (unsigned i = 0; i < 2; ++i) {
        if (!create_surface(DXGI_FORMAT_R16G16B16A16_FLOAT, colors[i]) ||
            !create_surface(DXGI_FORMAT_R32G32_FLOAT, guides[i])) {
            return false;
        }
    }

    if (!create_surface(DXGI_FORMAT_R8G8B8A8_UNORM, rejection)) {
        return false;
    }

    Unbind(context);
    colors_ = std::move(colors);
    guides_ = std::move(guides);
    rejection_ = std::move(rejection);
    width_ = width;
    height_ = height;
    history_read_index_ = 0;
    Reset();
    const float zero[4]{};

    for (auto& surface : colors_) {
        context->ClearRenderTargetView(surface.target.Get(), zero);
    }

    for (auto& surface : guides_) {
        context->ClearRenderTargetView(surface.target.Get(), zero);
    }

    context->ClearRenderTargetView(rejection_.target.Get(), zero);
    return true;
}

void TaaPass::Prepare(ID3D11DeviceContext* context) {
    Unbind(context);
    D3D11_VIEWPORT viewport{0, 0, float(width_), float(height_), 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(raster_.Get());
    context->OMSetDepthStencilState(no_depth_.Get(), 0);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->GSSetShader(nullptr, nullptr, 0);
    context->VSSetShader(vertex_.Get(), nullptr, 0);
    auto* buffer = constants_.Get();
    context->PSSetConstantBuffers(7, 1, &buffer);
    ID3D11SamplerState* samplers[] = {linear_.Get(), point_.Get()};
    context->PSSetSamplers(0, 2, samplers);
}

ID3D11ShaderResourceView* TaaPass::Resolve(ID3D11DeviceContext* context, ID3D11ShaderResourceView* color,
                                           ID3D11ShaderResourceView* motion, ID3D11ShaderResourceView* guide,
                                           DirectX::XMFLOAT2 jitter, const TaaSettings& settings) {
    Prepare(context);
    const unsigned write_index = 1 - history_read_index_;
    ID3D11RenderTargetView* targets[] = {colors_[write_index].target.Get(), guides_[write_index].target.Get(),
                                         rejection_.target.Get()};
    context->OMSetRenderTargets(3, targets, nullptr);
    context->PSSetShader(resolve_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* inputs[] = {color, motion, guide, colors_[history_read_index_].view.Get(),
                                          guides_[history_read_index_].view.Get()};
    context->PSSetShaderResources(0, 5, inputs);
    Constants data{
        {float(width_), float(height_), 1.f / width_, 1.f / height_},
        {jitter.x / width_, jitter.y / height_, valid_ ? 1.f : 0.f, 0},
        {settings.history_weight, settings.depth_tolerance, settings.neighborhood_clip ? 1.f : 0.f, 0}};
    context->UpdateSubresource(constants_.Get(), 0, nullptr, &data, 0, 0);
    context->Draw(3, 0);
    Unbind(context);
    history_read_index_ = write_index;
    valid_ = true;
    ++frames_;
    return colors_[history_read_index_].view.Get();
}

void TaaPass::DrawDebug(ID3D11DeviceContext* context, ID3D11RenderTargetView* output,
                        ID3D11ShaderResourceView* motion, ID3D11ShaderResourceView* guide,
                        TaaDebugView view) {
    Prepare(context);
    context->OMSetRenderTargets(1, &output, nullptr);
    context->PSSetShader(debug_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* inputs[] = {nullptr, motion, guide, nullptr, nullptr, rejection_.view.Get()};
    context->PSSetShaderResources(0, 6, inputs);
    Constants data{{float(width_), float(height_), 1.f / width_, 1.f / height_},
                   {0, 0, 0, 0},
                   {0, 0, 0, float(static_cast<unsigned>(view))}};
    context->UpdateSubresource(constants_.Get(), 0, nullptr, &data, 0, 0);
    context->Draw(3, 0);
    Unbind(context);
}
