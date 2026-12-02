#include "renderer/ShaderManager.hpp"
#include <cassert>
#include <d3dcompiler.h>
#include <utility>

namespace {
constexpr const wchar_t* files[] = {L"toon.hlsl", L"blinn_phong.hlsl", L"studio.hlsl", L"pbr.hlsl",
                                    L"debug_material.hlsl"};
constexpr const char* names[] = {"Toon", "Blinn-Phong", "Studio", "PBR", "Debug"};
}

bool ShaderManager::Initialize(ID3D11Device* device, const std::filesystem::path& directory,
                               std::string& error) {
    if (!device) {
        error = "ShaderManager requires a D3D11 device";
        return false;
    }
    // 先在临时数组完成整组编译；任意入口失败都不提交半套Shader。
    decltype(pixels_) compiled;
    for (size_t i = 0; i < compiled.size(); ++i) {
        Microsoft::WRL::ComPtr<ID3DBlob> code, errors;
        const auto path = directory / files[i];
        UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#ifdef _DEBUG
        flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
        flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif
        // 各材质有相同PSMain输入输出约定，所以替换PS无需重建整个渲染流程。
        const HRESULT result = D3DCompileFromFile(path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                                  "PSMain", "ps_5_0", flags, 0, &code, &errors);
        if (FAILED(result)) {
            error = path.string() + ": " +
                    (errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()))
                            : "Shader compilation failed");
            return false;
        }

        if (FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                             &compiled[i]))) {
            error = path.string() + ": Cannot create pixel shader";
            return false;
        }
    }

    pixels_ = std::move(compiled);
    return true;
}

void ShaderManager::Bind(ID3D11DeviceContext* context, MaterialShading strategy) const {
    const auto index = static_cast<size_t>(strategy);
    assert(context && index < pixels_.size() && pixels_[index]);
    // 每次显式绑定，避免阴影/描边/后处理改变状态后误用缓存。
    context->PSSetShader(pixels_[index].Get(), nullptr, 0);
}

const char* ShaderManager::Name(MaterialShading strategy) {
    const auto index = static_cast<size_t>(strategy);
    return index < static_cast<size_t>(MaterialShading::Count) ? names[index] : "Unknown";
}
