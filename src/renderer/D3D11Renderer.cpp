#include "renderer/D3D11Renderer.hpp"
#include "model_profiles/ModelProfiles.hpp"
#include "model_profiles/CharacterPresets.hpp"
#include "model_profiles/StudioMaterialProfiles.hpp"
#include "renderer/passes/TemporalMath.hpp"
#include "app/DisplaySettings.hpp"
#include "assets/ObjLoader.hpp"
#include "assets/TextureLoader.hpp"
#include "scene/SceneGeometry.hpp"
#include "scene/VillageScene.hpp"

#include <d3dcompiler.h>
#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <iomanip>
#include <chrono>
#include <d3d11sdklayers.h>
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include "renderdoc/renderdoc_app.h"

namespace {
RENDERDOC_API_1_6_0* capture_api = nullptr;

// 与shaders/shared/shading_common.hlsli的b0逐字段对应，顺序和16字节打包必须一致。
// 这里存的是上传数据，不是可随意调整布局的普通业务对象。
struct SceneConstants {
    DirectX::XMFLOAT4X4 world;
    DirectX::XMFLOAT4X4 world_view_projection;
    DirectX::XMFLOAT4 camera_position;
    DirectX::XMFLOAT4 light_direction;
    DirectX::XMFLOAT4 material_color;
    DirectX::XMFLOAT4 texture_options;
    DirectX::XMFLOAT4X4 light_view_projection;
    DirectX::XMFLOAT4X4 normal_matrix;
    DirectX::XMFLOAT4 effects;
    DirectX::XMFLOAT4 specular_settings;
    DirectX::XMFLOAT4 studio_shade, studio_light, studio_params;
};

static_assert(sizeof(SceneConstants) == 400, "CPU/HLSL constant buffer layout changed");
struct PbrConstants {
    // 对应pbr.hlsl的b4：材质参数、主光、环境回退和IBL/风格化设置。
    DirectX::XMFLOAT4 material;
    DirectX::XMFLOAT4 light;
    DirectX::XMFLOAT4 ambient;
    DirectX::XMFLOAT4 environment;
};

static_assert(sizeof(PbrConstants) == 64, "PBR constant buffer layout changed");

constexpr float kCameraZoomSpeed = 4.0f;
constexpr float kCameraPanSpeed = 2.0f;
constexpr float kMinimumCameraDistance = 2.75f;
constexpr float kMaximumCameraDistance = 20.0f;
constexpr float kDefaultCameraDistance = 6.0f;
constexpr float kDefaultCameraYaw = 0.0f;
constexpr float kDefaultCameraPitch = -0.25f;
constexpr float kMouseSensitivity = 0.003f;
constexpr float kPitchLimit = DirectX::XM_PIDIV2 - 0.01f;

DirectX::XMVECTOR CameraForward(float yaw, float pitch) {
    const float cos_pitch = std::cos(pitch);
    return DirectX::XMVectorSet(std::sin(yaw) * cos_pitch, std::sin(pitch), std::cos(yaw) * cos_pitch, 0.0f);
}

bool CompileShader(const wchar_t* path, const char* entry_point, const char* target, ID3DBlob** bytecode) {
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    const UINT flags = D3DCOMPILE_ENABLE_STRICTNESS |
#ifdef _DEBUG
                       D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
                       D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif

    const HRESULT result = D3DCompileFromFile(path, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry_point,
                                              target, flags, 0, bytecode, errors.GetAddressOf());

    if (FAILED(result) && errors) {
        OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
    }

    return SUCCEEDED(result);
}

std::filesystem::path ExecutableDirectory() {
    wchar_t executable_path[MAX_PATH]{};
    GetModuleFileName(nullptr, executable_path, MAX_PATH);
    return std::filesystem::path(executable_path).parent_path();
}

} // 命名空间结束

D3D11Renderer::~D3D11Renderer() {
    if (gui_ready_) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
}

bool D3D11Renderer::Initialize(HWND window, unsigned int width, unsigned int height) {
    window_ = window;
    // 没有旧启动参数时直接进入最新角色。旧脚本仍可作为可选快捷方式。
    const wchar_t* content_variables[] = {L"DX11_SCENE", L"DX11_ASSET", L"DX11_MODEL", L"DX11_PORTRAIT",
                                          L"DX11_HAIR"};
    for (const auto* name : content_variables) {
        if (GetEnvironmentVariableW(name, nullptr, 0) > 0) {
            portrait_ = hair_mode_ = false;
            scene_selection_ = 0;
            shading_override_ = -1;
            ssao_settings_ = SsaoSettings{};
            showcase_preset_ = -1;
            break;
        }
    }

    wchar_t portrait_value[16]{};
    if (GetEnvironmentVariableW(L"DX11_PORTRAIT", portrait_value, 16)) {
        portrait_ = _wtoi(portrait_value) != 0;
    }

    if (GetEnvironmentVariableW(L"DX11_STUDIO", portrait_value, 16)) {
        studio_enabled_ = _wtoi(portrait_value) != 0;
    }

    if (GetEnvironmentVariableW(L"DX11_SHOW_UI", portrait_value, 16)) {
        show_gui_ = _wtoi(portrait_value) != 0;
    }

    if (GetEnvironmentVariableW(L"DX11_HAIR", portrait_value, 16)) {
        hair_mode_ = _wtoi(portrait_value) != 0;
    }

    if (GetEnvironmentVariableW(L"DX11_HAIR_PHYSICS", portrait_value, 16)) {
        physics_enabled_ = _wtoi(portrait_value) != 0;
    }

    if (GetEnvironmentVariableW(L"DX11_HAIR_COLLISIONS", portrait_value, 16)) {
        spring_settings_.collision = _wtoi(portrait_value) != 0;
    }

    if (GetEnvironmentVariableW(L"DX11_HEAD_AUTO", portrait_value, 16)) {
        auto_head_ = _wtoi(portrait_value) != 0;
    }

    wchar_t fixed_step_text[64]{};
    if (GetEnvironmentVariableW(L"DX11_FIXED_DT", fixed_step_text, 64)) {
        fixed_dt_ = wcstod(fixed_step_text, nullptr);
    }

    if (GetEnvironmentVariableW(L"DX11_HAIR_DEBUG", portrait_value, 16)) {
        hair_debug_ = _wtoi(portrait_value) != 0;
    }

    wchar_t strategy[32]{};
    if (GetEnvironmentVariableW(L"DX11_SHADING", strategy, 32)) {
        showcase_preset_ = -1;
        const wchar_t* names[] = {L"toon", L"blinn", L"studio", L"pbr"};

        for (int i = 0; i < 4; ++i) {
            if (wcscmp(strategy, names[i]) == 0) {
                shading_override_ = i;
            }
        }
    }

    wchar_t aa_value[8]{};
    if (GetEnvironmentVariableW(L"DX11_SSAA", aa_value, 8)) {
        ssaa_enabled_ = _wtoi(aa_value) != 0;
    }

    if (HMODULE module = GetModuleHandleW(L"renderdoc.dll")) {
        auto get_api = reinterpret_cast<pRENDERDOC_GetAPI>(GetProcAddress(module, "RENDERDOC_GetAPI"));
        if (get_api) {
            get_api(eRENDERDOC_API_Version_1_6_0, reinterpret_cast<void**>(&capture_api));
        }
    }
    // 依赖顺序：设备/后缓冲 -> 场景及Shader -> 后处理资源。
    // SSAO接收内部场景尺寸：启用SSAA时，它也要匹配放大后的几何像素网格。
    if (!CreateDeviceAndSwapChain(window, width, height) || !CreateRenderTarget() ||
        !CreateDepthBuffer(width, height) || !CreatePipeline() ||
        !ssaa_.Initialize(device_.Get(), ExecutableDirectory() / L"shaders/passes/ssaa.hlsl") ||
        !studio_backdrop_.Initialize(device_.Get(),
                                     ExecutableDirectory() / L"shaders/passes/studio_backdrop.hlsl") ||
        !ssao_.Initialize(device_.Get(), ExecutableDirectory() / L"shaders/passes/ssao.hlsl") ||
        !taa_.Initialize(device_.Get(), ExecutableDirectory() / L"shaders/passes/taa.hlsl") ||
        !temporal_geometry_.Initialize(device_.Get(),
                                       ExecutableDirectory() / L"shaders/passes/temporal_geometry.hlsl") ||
        !ssaa_.Resize(context_.Get(), width, height, ssaa_enabled_, NeedsHdr(), taa_enabled_) ||
        !ssao_.Resize(context_.Get(), ssaa_.Width(), ssaa_.Height())) {
        return false;
    }

    viewport_.Width = static_cast<float>(width);
    viewport_.Height = static_cast<float>(height);
    viewport_.MinDepth = 0.0f;
    viewport_.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &viewport_);
    previous_frame_time_ms_ = GetTickCount64();
    const auto environment_start = std::chrono::steady_clock::now();

    if (!environment_.Initialize(device_.Get(), context_.Get(),
                                 ExecutableDirectory() / L"shaders/passes/environment.hlsl")) {
        return false;
    }

    environment_prepare_ms_ =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - environment_start)
            .count();
    // 烘焙结束后恢复常规深度状态，后续各Pass显式设置目标和视口。
    context_->OMSetDepthStencilState(nullptr, 0);
    context_->RSSetViewports(1, &viewport_);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui_ImplWin32_Init(window_);
    ImGui_ImplDX11_Init(device_.Get(), context_.Get());
    gui_ready_ = true;
    UpdateGuiDpi();
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC adapter_description{};

    if (SUCCEEDED(device_.As(&dxgi_device)) && SUCCEEDED(dxgi_device->GetAdapter(&adapter)) &&
        SUCCEEDED(adapter->GetDesc(&adapter_description))) {
        WideCharToMultiByte(CP_UTF8, 0, adapter_description.Description, -1, adapter_name_, 256, nullptr,
                            nullptr);
    }
    // GPU时间戳异步回读；与CPU帧耗时/FPS不是同一个指标。
    D3D11_QUERY_DESC query{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    if (FAILED(device_->CreateQuery(&query, gpu_disjoint_.GetAddressOf()))) {
        return false;
    }

    query.Query = D3D11_QUERY_TIMESTAMP;
    if (FAILED(device_->CreateQuery(&query, gpu_start_.GetAddressOf())) ||
        FAILED(device_->CreateQuery(&query, gpu_end_.GetAddressOf()))) {
        return false;
    }

    for (auto& timestamp : pass_timestamps_) {
        if (FAILED(device_->CreateQuery(&query, timestamp.GetAddressOf()))) {
            return false;
        }
    }

    benchmark_enabled_ = GetEnvironmentVariableW(L"DX11_BENCHMARK", nullptr, 0) > 0;
    wchar_t profile_value[32]{};

    if (GetEnvironmentVariableW(L"DX11_BENCHMARK_FRAMES", profile_value, 32)) {
        benchmark_frames_ = static_cast<unsigned>(std::clamp(_wtoi(profile_value), 360, 12000));
    }
    // 正常显示保持VSync；仅显式性能测试允许关闭，Present耗时单独统计。
    if (GetEnvironmentVariableW(L"DX11_VSYNC", profile_value, 32)) {
        present_interval_ = _wtoi(profile_value) != 0;
    }

    wchar_t mode[32]{};
    if (GetEnvironmentVariableW(L"DX11_MODE", mode, 32)) {
        if (wcscmp(mode, L"unlit") == 0) {
            toon_ = false;
            shadows_ = false;
            outlines_ = false;
            ssao_enabled_ = false;
        }

        if (wcscmp(mode, L"normals") == 0) {
            debug_view_ = 1;
        }

        if (wcscmp(mode, L"uv") == 0) {
            debug_view_ = 2;
        }

        if (wcscmp(mode, L"texture") == 0) {
            show_uv_debug_texture_ = true;
        }

        if (wcscmp(mode, L"wire") == 0) {
            wireframe_ = true;
        }

        if (wcscmp(mode, L"ao") == 0) {
            debug_view_ = 3;
        }
    }

    wchar_t ao_value[32]{};
    if (GetEnvironmentVariableW(L"DX11_HIGHLIGHT_STRENGTH", ao_value, 32)) {
        highlight_strength_ = std::clamp(float(wcstod(ao_value, nullptr)), 0.f, 2.f);
    }

    if (GetEnvironmentVariableW(L"DX11_SSAO", ao_value, 32)) {
        ssao_enabled_ = _wtoi(ao_value) != 0;
    }

    if (GetEnvironmentVariableW(L"DX11_SSAO_STRENGTH", ao_value, 32)) {
        ssao_settings_.strength = std::clamp(float(wcstod(ao_value, nullptr)), 0.f, 1.f);
    }

    if (GetEnvironmentVariableW(L"DX11_SSAO_RADIUS", ao_value, 32)) {
        ssao_settings_.radius = std::clamp(float(wcstod(ao_value, nullptr)), 0.05f, 1.f);
    }

    if (GetEnvironmentVariableW(L"DX11_SSAO_BIAS", ao_value, 32)) {
        ssao_settings_.bias = std::clamp(float(wcstod(ao_value, nullptr)), 0.f, 0.05f);
    }

    wchar_t camera[32]{};
    if (scene_selection_ == 0 && GetEnvironmentVariableW(L"DX11_CAMERA", camera, 32) &&
        wcscmp(camera, L"character") == 0) {
        camera_target_ = {0.9f, 1.35f, -2.6f};
        camera_distance_ = 5.8f;
        camera_yaw_ = -0.25f;
        camera_pitch_ = -0.10f;
    }

    wchar_t textures[8]{};
    if (GetEnvironmentVariableW(L"DX11_TEXTURES", textures, 8)) {
        material_textures_enabled_ = _wtoi(textures) != 0;
    }

    wchar_t pbr_value[128]{};
    if (GetEnvironmentVariableW(L"DX11_IBL", pbr_value, 128)) {
        environment_enabled_ = _wtoi(pbr_value) != 0;
    }

    if (GetEnvironmentVariableW(L"DX11_ENV_STRENGTH", pbr_value, 128)) {
        environment_strength_ = std::clamp(float(wcstod(pbr_value, nullptr)), 0.f, 3.f);
    }

    if (GetEnvironmentVariableW(L"DX11_REFLECTION_STRENGTH", pbr_value, 128)) {
        reflection_strength_ = std::clamp(float(wcstod(pbr_value, nullptr)), 0.f, 3.f);
    }

    if (GetEnvironmentVariableW(L"DX11_PBR_STYLE", pbr_value, 128)) {
        pbr_style_ = std::clamp(float(wcstod(pbr_value, nullptr)), 0.f, 1.f);
    }

    if (GetEnvironmentVariableW(L"DX11_EXPOSURE", pbr_value, 128)) {
        exposure_ = std::clamp(float(wcstod(pbr_value, nullptr)), .1f, 8.f);
    }

    if (GetEnvironmentVariableW(L"DX11_PBR_LIGHT", pbr_value, 128)) {
        light_strength_ = std::clamp(float(wcstod(pbr_value, nullptr)), .1f, 20.f);
    }

    if (GetEnvironmentVariableW(L"DX11_PBR_METALLIC", pbr_value, 128)) {
        float value = std::clamp(float(wcstod(pbr_value, nullptr)), 0.f, 1.f);
        fallback_material_.metallic = value;

        for (auto& asset : model_materials_) {
            for (auto& material : asset.materials) {
                material.metallic = value;
            }
        }
    }

    if (GetEnvironmentVariableW(L"DX11_PBR_ROUGHNESS", pbr_value, 128)) {
        float value = std::clamp(float(wcstod(pbr_value, nullptr)), .045f, 1.f);
        fallback_material_.roughness = value;

        for (auto& asset : model_materials_) {
            for (auto& material : asset.materials) {
                material.roughness = value;
            }
        }
    }

    if (GetEnvironmentVariableW(L"DX11_PBR_MATERIAL", pbr_value, 128)) {
        std::wstring name(pbr_value);
        for (auto& asset : model_materials_) {
            for (auto& material : asset.materials) {
                if (std::wstring(material.name.begin(), material.name.end()) == name) {
                    material.shading = MaterialShading::Pbr;
                    material.follow_scene = false;
                }
            }
        }
    }

    wchar_t temporal_option[64]{};
    if (GetEnvironmentVariableW(L"DX11_TAA_DEMO", temporal_option, 64) && _wtoi(temporal_option)) {
        if (!ApplyShowcasePreset(ShowcasePreset::TemporalAA)) {
            return false;
        }
    }

    if (GetEnvironmentVariableW(L"DX11_AA", temporal_option, 64)) {
        const auto mode = wcscmp(temporal_option, L"taa") == 0
                              ? AAMode::TAA
                              : (wcscmp(temporal_option, L"ssaa") == 0 ? AAMode::SSAA : AAMode::None);
        if (!SetAAMode(mode)) {
            return false;
        }
    }

    if (GetEnvironmentVariableW(L"DX11_TAA_MOTION", temporal_option, 64)) {
        temporal_motion_ = static_cast<TemporalMotion>(std::clamp(_wtoi(temporal_option), 0, 3));
    }

    if (GetEnvironmentVariableW(L"DX11_TAA_VIEW", temporal_option, 64)) {
        temporal_debug_ = static_cast<TaaDebugView>(std::clamp(_wtoi(temporal_option), 0, 3));
    }

    if (GetEnvironmentVariableW(L"DX11_TAA_HISTORY", temporal_option, 64)) {
        taa_settings_.history_weight = std::clamp(float(wcstod(temporal_option, nullptr)), 0.f, .97f);
    }

    if (GetEnvironmentVariableW(L"DX11_TAA_CLIP", temporal_option, 64)) {
        taa_settings_.neighborhood_clip = _wtoi(temporal_option) != 0;
    }

    return true;
}

bool D3D11Renderer::CreateDeviceAndSwapChain(HWND window, unsigned int width, unsigned int height) {
    // 窗口后缓冲始终是输出分辨率；超采样另用离屏纹理，不靠这里的MSAA。
    DXGI_SWAP_CHAIN_DESC description{};
    description.BufferDesc.Width = width;
    description.BufferDesc.Height = height;
    description.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.OutputWindow = window;
    description.Windowed = TRUE;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    UINT flags = 0;
#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    D3D_FEATURE_LEVEL feature_level{};
    const D3D_FEATURE_LEVEL requested[] = {D3D_FEATURE_LEVEL_11_0};
    return SUCCEEDED(D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, requested, 1, D3D11_SDK_VERSION, &description,
        swap_chain_.GetAddressOf(), device_.GetAddressOf(), &feature_level, context_.GetAddressOf()));
}

bool D3D11Renderer::CreateRenderTarget() {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> back_buffer;
    if (FAILED(swap_chain_->GetBuffer(0, IID_PPV_ARGS(back_buffer.GetAddressOf())))) {
        return false;
    }

    D3D11_RENDER_TARGET_VIEW_DESC view_description{};
    // Shader输出线性颜色，写入此sRGB视图时由硬件编码，避免手动重复gamma校正。
    view_description.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    view_description.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    return SUCCEEDED(
        device_->CreateRenderTargetView(back_buffer.Get(), &view_description, render_target_.GetAddressOf()));
}

bool D3D11Renderer::CreateDepthBuffer(unsigned int width, unsigned int height) {
    D3D11_TEXTURE2D_DESC texture_description{};
    texture_description.Width = width;
    texture_description.Height = height;
    texture_description.MipLevels = 1;
    texture_description.ArraySize = 1;
    texture_description.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    texture_description.SampleDesc.Count = 1;
    texture_description.Usage = D3D11_USAGE_DEFAULT;
    texture_description.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    if (FAILED(device_->CreateTexture2D(&texture_description, nullptr, depth_texture_.GetAddressOf()))) {
        return false;
    }

    return SUCCEEDED(
        device_->CreateDepthStencilView(depth_texture_.Get(), nullptr, depth_view_.GetAddressOf()));
}

bool D3D11Renderer::CreatePipeline() {
    const std::filesystem::path executable_directory = ExecutableDirectory();
    const std::filesystem::path shader_path = executable_directory / L"shaders/passes/triangle.hlsl";
    Microsoft::WRL::ComPtr<ID3DBlob> vertex_bytecode;
    std::string shader_error;

    if (!CompileShader(shader_path.c_str(), "VSMain", "vs_5_0", vertex_bytecode.GetAddressOf()) ||
        FAILED(device_->CreateVertexShader(vertex_bytecode->GetBufferPointer(),
                                           vertex_bytecode->GetBufferSize(), nullptr, &vertex_shader_)) ||
        !shader_manager_.Initialize(device_.Get(), executable_directory / L"shaders/materials",
                                    shader_error)) {
        if (!shader_error.empty()) {
            OutputDebugStringA(shader_error.c_str());
        }

        return false;
    }

    // 输入布局把CPU顶点结构的字节偏移与HLSL的POSITION/NORMAL等语义连接起来。
    const D3D11_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, static_cast<UINT>(offsetof(MeshVertex, color)),
         D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, static_cast<UINT>(offsetof(MeshVertex, normal)),
         D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, static_cast<UINT>(offsetof(MeshVertex, uv)),
         D3D11_INPUT_PER_VERTEX_DATA, 0},
    };

    if (FAILED(device_->CreateInputLayout(elements, 4, vertex_bytecode->GetBufferPointer(),
                                          vertex_bytecode->GetBufferSize(), input_layout_.GetAddressOf()))) {
        return false;
    }

    // 动态网格多一个顶点流：slot 0仍是几何，slot 1是骨骼索引和权重。
    const D3D11_INPUT_ELEMENT_DESC skin_elements[] = {
        elements[0],
        elements[1],
        elements[2],
        elements[3],
        {"BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_UINT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    if (!CompileShader(shader_path.c_str(), "SkinVSMain", "vs_5_0",
                       vertex_bytecode.ReleaseAndGetAddressOf()) ||
        FAILED(device_->CreateVertexShader(vertex_bytecode->GetBufferPointer(),
                                           vertex_bytecode->GetBufferSize(), nullptr, &skin_vertex_)) ||
        FAILED(device_->CreateInputLayout(skin_elements, 6, vertex_bytecode->GetBufferPointer(),
                                          vertex_bytecode->GetBufferSize(), &skin_layout_))) {
        return false;
    }

    if (!CompileShader(shader_path.c_str(), "SkinShadowVS", "vs_5_0",
                       vertex_bytecode.ReleaseAndGetAddressOf()) ||
        FAILED(device_->CreateVertexShader(vertex_bytecode->GetBufferPointer(),
                                           vertex_bytecode->GetBufferSize(), nullptr, &skin_shadow_))) {
        return false;
    }

    if (!CompileShader(shader_path.c_str(), "SkinOutlineVS", "vs_5_0",
                       vertex_bytecode.ReleaseAndGetAddressOf()) ||
        FAILED(device_->CreateVertexShader(vertex_bytecode->GetBufferPointer(),
                                           vertex_bytecode->GetBufferSize(), nullptr, &skin_outline_))) {
        return false;
    }

    D3D11_BUFFER_DESC buffer_description{};
    buffer_description.ByteWidth = sizeof(SceneConstants);
    buffer_description.Usage = D3D11_USAGE_DEFAULT;
    buffer_description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

    if (FAILED(device_->CreateBuffer(&buffer_description, nullptr, constant_buffer_.GetAddressOf()))) {
        return false;
    }

    buffer_description.ByteWidth = sizeof(PbrConstants);
    if (FAILED(device_->CreateBuffer(&buffer_description, nullptr, &pbr_constants_))) {
        return false;
    }

    std::string texture_error;
    if (!LoadWicTexture(device_.Get(), executable_directory / L"model.png", texture_view_, texture_error)) {
        content_error_ = texture_error;
        return false;
    }

    wchar_t scene[32]{}, custom_model[1024]{};
    const DWORD scene_length = GetEnvironmentVariableW(L"DX11_SCENE", scene, 32);

    if (scene_length >= 32 || (scene[0] && wcscmp(scene, L"gallery") != 0 && wcscmp(scene, L"robot") != 0 &&
                               wcscmp(scene, L"village") != 0)) {
        content_error_ = "DX11_SCENE must be gallery, robot or village.";
        return false;
    }

    const bool custom = GetEnvironmentVariableW(L"DX11_MODEL", custom_model, 1024) != 0;
    const int selection =
        scene[0]
            ? (wcscmp(scene, L"gallery") == 0 ? 3 : (wcscmp(scene, L"robot") == 0 ? 1 : (custom ? 2 : 0)))
            : (custom ? 2 : scene_selection_);
    wchar_t asset_id[128]{};

    if (selection == 3) {
        if (!EnsureGallery()) {
            return false;
        }

        if (!GetEnvironmentVariableW(L"DX11_ASSET", asset_id, 128) && showcase_preset_ == 0) {
            wcscpy_s(asset_id, ModelProfiles::portrait_id_wide);
        }

        const std::wstring wide(asset_id);
        if (!wide.empty()) {
            const auto found =
                std::find_if(gallery_entries_.begin(), gallery_entries_.end(), [&](const GalleryEntry& e) {
                    return std::wstring(e.id.begin(), e.id.end()) == wide;
                });
            if (found == gallery_entries_.end()) {
                content_error_ = "Unknown DX11_ASSET.";
                return false;
            }

            gallery_selection_ = static_cast<int>(found - gallery_entries_.begin());
        }
    }

    const int startup_preset = showcase_preset_;
    if (!SelectContent(
            {selection, gallery_selection_, portrait_, hair_mode_, std::filesystem::path(custom_model)})) {
        return false;
    }

    showcase_preset_ = startup_preset;
    return CreateSampler() && CreateEffects();
}

bool D3D11Renderer::CreateScene() {
    const int selection = scene_selection_;
    if (selection == 1 || selection == 2) {
        return CreateLegacyScene();
    }

    VillageScene scene;
    std::string error;
    bool loaded = false;
    float gallery_height = 3;

    if (selection == 3) {
        const auto root = ExecutableDirectory() / L"assets" / L"gallery";
        GalleryScene gallery;
        auto entry = gallery_entries_[gallery_selection_];

        if (portrait_ && ModelProfiles::SupportsPortrait(entry.id)) {
            entry.path = ModelProfiles::portrait_model;
        }

        loaded = LoadGalleryScene(root, entry, gallery, error);
        scene.models = std::move(gallery.models);
        scene.objects = std::move(gallery.objects);
        scene.placed_triangles = gallery.placed_triangles;
        gallery_height = gallery.subject_height;
    } else {
        loaded = LoadVillageScene(ExecutableDirectory() / L"assets" / L"village", scene, error);
    }

    if (!loaded) {
        content_error_ = error;
        return false;
    }

    const bool animated = selection == 3 && portrait_ && hair_mode_ &&
                          ModelProfiles::SupportsPortrait(gallery_entries_[gallery_selection_].id);
    // 资源先存局部对象，全部成功后才替换成员，避免坏模型导致当前画面消失。
    SkinnedAsset staged_rig;
    SkinnedMesh staged_skin;

    if (animated) {
        if (!LoadSkinnedAsset(ExecutableDirectory() / ModelProfiles::portrait_skin,
                              scene.models[0].materials.size(), staged_rig, error)) {
            content_error_ = error;
            return false;
        }

        if (!staged_skin.Initialize(device_.Get(), staged_rig)) {
            return false;
        }

        scene.models[0].ranges = staged_rig.ranges;
    }

    std::vector<Mesh> meshes;
    std::vector<GpuAsset> assets;
    // 同一场景内相同路径的贴图共用SRV，不因多个材质引用而重复上传。
    std::map<std::filesystem::path, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> textures;
    std::size_t material_count = 0;
    const auto* character_preset =
        selection == 3 ? FindCharacterPreset(gallery_entries_[gallery_selection_].id) : nullptr;
    for (const auto& model : scene.models) {
        Mesh mesh;
        if (!mesh.Initialize(*device_.Get(), model.mesh)) {
            return false;
        }

        meshes.push_back(std::move(mesh));
        GpuAsset asset;
        asset.ranges = model.ranges;

        for (const auto& material : model.materials) {
            GpuMaterial gpu;
            gpu.color = {material.diffuse[0], material.diffuse[1], material.diffuse[2], 1};
            gpu.alpha_cutoff = material.alpha_cutoff;
            gpu.specular = {material.specular[0], material.specular[1], material.specular[2],
                            material.shininess};
            gpu.studio = MakeStudioMaterial(material.name);
            gpu.name = material.name;
            const bool portrait_character = selection == 3 && portrait_ &&
                                            ModelProfiles::SupportsPortrait(gallery_entries_[gallery_selection_].id);
            gpu.shading = portrait_character ? MaterialShading::Studio : MaterialShading::Toon;
            // 只有显式PBR标量才决定金属度；旧Ks/Ns仍供Blinn/Studio使用。
            gpu.metallic = material.metallic;
            gpu.roughness = material.roughness;
            // 仅给角色主体应用参数表，不能把同场景的地面也染成角色材质。
            // 全局Shading覆盖依然优先；Material default时使用角色自己的PBR策略。
            if (character_preset && assets.empty()) {
                if (const auto* style = character_preset->FindMaterial(material.name)) {
                    gpu.studio = style->studio;
                    gpu.metallic = 0.f;
                    gpu.roughness = style->roughness;
                    gpu.color.x *= style->albedo_gain;
                    gpu.color.y *= style->albedo_gain;
                    gpu.color.z *= style->albedo_gain;
                    gpu.shading = MaterialShading::Pbr;
                    gpu.follow_scene = false;
                }
            }

            if (!material.diffuse_texture.empty()) {
                auto found = textures.find(material.diffuse_texture);
                if (found == textures.end()) {
                    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture;
                    if (!LoadWicTexture(device_.Get(), material.diffuse_texture, texture, error)) {
                        content_error_ = error;
                        return false;
                    }

                    found = textures.emplace(material.diffuse_texture, std::move(texture)).first;
                }

                gpu.texture = found->second;
            }

            asset.materials.push_back(std::move(gpu));
        }

        material_count += asset.ranges.size();
        assets.push_back(std::move(asset));
    }
    // 所有资源就绪后再替换，加载失败不破坏当前模型或骨骼。
    ClearHairState();
    if (animated) {
        rig_asset_ = std::move(staged_rig);
        skinned_mesh_ = std::move(staged_skin);
        skeleton_ = std::make_unique<Skeleton>(rig_asset_);
        spring_ = std::make_unique<SpringBoneSystem>(*skeleton_);
        skinned_mesh_.UploadPose(context_.Get(), skeleton_->Palette());
    }

    meshes_ = std::move(meshes);
    model_materials_ = std::move(assets);
    render_objects_ = std::move(scene.objects);
    gallery_subject_height_ = gallery_height;
    showcase_ = true;
    scene_triangles_ = scene.placed_triangles;
    scene_materials_ = material_count;
    scene_textures_ = textures.size();
    scene_radius_ = 0;
    outline_width_ = IsPortrait() ? 0.0015f : (selection == 3 ? 0.006f : 0.008f);
    light_direction_ = IsPortrait() ? DirectX::XMFLOAT3{-3, -4, 6} : DirectX::XMFLOAT3{-6, -12, 8};
    // 灯光仍来自现有方向光，角色预设只改变方向；切走后恢复目标场景的基准。
    if (character_preset) {
        light_direction_ = character_preset->light_direction;
    }

    ResetCamera();
    return true;
}

bool D3D11Renderer::IsPortrait() const {
    return portrait_ && scene_selection_ == 3 && !gallery_entries_.empty() &&
           ModelProfiles::SupportsPortrait(gallery_entries_[gallery_selection_].id);
}

bool D3D11Renderer::IsHairActive() const {
    return hair_mode_ && IsPortrait() && skeleton_ && spring_;
}

DirectX::XMMATRIX D3D11Renderer::ObjectWorld(const RenderObject& object) const {
    // 骨骼在原始资源空间计算；display再把它对齐到静态展示模型的尺寸和位置。
    auto world = object.transform.WorldMatrix();
    if (IsHairActive() && object.mesh_index == 0) {
        world = DirectX::XMLoadFloat4x4(&rig_asset_.display) * world;
    }

    return world;
}

void D3D11Renderer::BindObjectVertex(const RenderObject& object, ID3D11VertexShader* regular,
                                     ID3D11VertexShader* skin) {
    const bool dynamic = IsHairActive() && object.mesh_index == 0;
    context_->IASetInputLayout(dynamic ? skin_layout_.Get() : input_layout_.Get());
    context_->VSSetShader(dynamic ? skin : regular, nullptr, 0);
}

void D3D11Renderer::DrawObjectRange(const RenderObject& object, UINT first, UINT count) {
    if (IsHairActive() && object.mesh_index == 0) {
        skinned_mesh_.DrawRange(*context_.Get(), first, count);
    } else {
        meshes_[object.mesh_index].DrawRange(*context_.Get(), first, count);
    }
}

MaterialShading D3D11Renderer::ShadingFor(const GpuMaterial& material) const {
    // 优先级：法线/UV调试 -> 全局覆盖 -> 不跟随场景的独立材质 -> 场景默认。
    if (debug_view_ == 1 || debug_view_ == 2) {
        return MaterialShading::Debug;
    }

    if (shading_override_ >= 0) {
        return static_cast<MaterialShading>(shading_override_);
    }

    if (!material.follow_scene) {
        return material.shading;
    }

    if (!toon_) {
        return MaterialShading::BlinnPhong;
    }

    if (material.shading == MaterialShading::Studio && !studio_enabled_) {
        return MaterialShading::Toon;
    }

    return material.shading;
}

bool D3D11Renderer::NeedsHdr() const {
    // 按实际策略决定是否保留HDR中间结果；关闭SSAA不代表可以省掉PBR的HDR缓冲。
    if (debug_view_ != 0) {
        return false;
    }

    if (ShadingFor(fallback_material_) == MaterialShading::Pbr) {
        return true;
    }

    for (const auto& asset : model_materials_) {
        for (const auto& material : asset.materials) {
            if (ShadingFor(material) == MaterialShading::Pbr) {
                return true;
            }
        }
    }

    return false;
}

void D3D11Renderer::BindMaterial(const GpuMaterial& material) {
    // 每个材质范围绘制前选择PS；公共b0由绘制循环上传，PBR另外使用b4。
    const auto strategy = ShadingFor(material);
    shader_manager_.Bind(context_.Get(), strategy);
    ++material_draws_[static_cast<size_t>(strategy)];

    if (strategy == MaterialShading::Pbr) {
        PbrConstants constants{
            {material.metallic, material.roughness, 0, 0},
            {1.f, .96f, .91f, light_strength_},
            {.03f, .035f, .045f, 0},
            {environment_strength_, reflection_strength_, pbr_style_, environment_enabled_ ? 1.f : 0.f}};
        context_->UpdateSubresource(pbr_constants_.Get(), 0, nullptr, &constants, 0, 0);
        auto* buffer = pbr_constants_.Get();
        context_->PSSetConstantBuffers(4, 1, &buffer);
    }
}

void D3D11Renderer::UpdateHair(double delta) {
    // 绘制帧率不固定，模拟仍按60Hz推进；积累余量，限制卡顿后的追赶步数。
    if (!IsHairActive() || hair_paused_) {
        return;
    }

    hair_accumulator_ += (std::min)(delta, .1);
    const double step = 1.0 / 60;
    int steps = 0;

    while (hair_accumulator_ + 1e-7 >= step && steps++ < 8) {
        hair_accumulator_ -= step;
        hair_time_ += step;
        current_head_yaw_ = auto_head_ ? head_range_ * float(std::sin(hair_time_ * 2)) : head_yaw_degrees_;
        // 每步先恢复基础转头姿态，再叠加头发模拟；模拟尾端历史跨步保留。
        skeleton_->BeginPose(DirectX::XMConvertToRadians(current_head_yaw_));
        if (physics_enabled_) {
            spring_->Step(*skeleton_, float(step), spring_settings_);
        } else {
            spring_->Reset(*skeleton_);
        }
    }
    // 一帧只上传最终姿态，后续阴影、AO、主着色和描边共用它，避免各画各的。
    skinned_mesh_.UploadPose(context_.Get(), skeleton_->Palette());
}

void D3D11Renderer::ResetCamera() {
    ResetTemporalHistory("camera reset");
    fov_degrees_ = 45.f;

    if (IsPortrait()) {
        camera_target_ = {0, gallery_subject_height_ * .77f, 0};
        camera_distance_ = 2.9f;
        camera_yaw_ = -.27f;
        camera_pitch_ = -.02f;
        fov_degrees_ = 32.f;
        rotating_camera_ = false;
        return;
    }

    if (scene_selection_ == 3) {
        camera_target_ = {0, gallery_subject_height_ * .5f, 0};
        camera_distance_ = 6.4f;
        camera_yaw_ = -0.18f;
        camera_pitch_ = gallery_entries_[gallery_selection_].category.find("character") != std::string::npos
                            ? -.08f
                            : -.35f;
        rotating_camera_ = false;
        return;
    }

    camera_target_ = scene_selection_ == 0 ? DirectX::XMFLOAT3{0, 1.3f, 1.0f}
                                           : (scene_selection_ == 1 ? DirectX::XMFLOAT3{0, 0.3f, 0}
                                                                    : DirectX::XMFLOAT3{0, 0, 0});
    camera_distance_ =
        scene_selection_ == 0 ? 18.5f : (scene_selection_ == 1 ? 8.5f : kDefaultCameraDistance);
    camera_yaw_ = scene_selection_ == 0 ? -0.35f : kDefaultCameraYaw;
    camera_pitch_ = scene_selection_ == 0 ? -0.32f : kDefaultCameraPitch;
    rotating_camera_ = false;
}

bool D3D11Renderer::CreateLegacyScene() {
    MeshData mesh;
    showcase_ = scene_selection_ == 1;

    if (showcase_) {
        mesh = MakeSphere();
    } else {
        std::string mesh_error;
        if (!LoadObj(custom_model_path_, mesh, mesh_error)) {
            content_error_ = mesh_error;
            return false;
        }
    }

    float asset_radius = 0;
    for (const auto& vertex : mesh.vertices) {
        const auto* p = vertex.position;
        asset_radius = (std::max)(asset_radius, std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]));
    }

    if (!showcase_ && asset_radius > 0.0001f) {
        for (auto& vertex : mesh.vertices) {
            for (float& axis : vertex.position) {
                axis *= 1.7f / asset_radius;
            }
        }
    }

    std::vector<Mesh> staged_meshes(1);
    if (!staged_meshes.back().Initialize(*device_.Get(), mesh)) {
        return false;
    }

    std::vector<RenderObject> staged_objects = {
        {0, {{-2.1f, 0.0f, 0.5f}, {0.0f, DirectX::XM_PI + 0.45f, 0.0f}, {0.85f, 0.85f, 0.85f}}},
        {0, {{0.0f, 0.0f, 0.0f}, {0.0f, DirectX::XM_PI, 0.0f}, {1.15f, 1.15f, 1.15f}}},
        {0, {{2.1f, 0.0f, 0.5f}, {0.0f, DirectX::XM_PI - 0.45f, 0.0f}, {0.85f, 0.85f, 0.85f}}},
    };

    MeshData ground;
    ground.vertices = {{{-8, -1.4f, -8}, {1, 1, 1}, {0, 1, 0}, {0, 0}},
                       {{-8, -1.4f, 8}, {1, 1, 1}, {0, 1, 0}, {0, 1}},
                       {{8, -1.4f, 8}, {1, 1, 1}, {0, 1, 0}, {1, 1}},
                       {{8, -1.4f, -8}, {1, 1, 1}, {0, 1, 0}, {1, 0}}};
    ground.indices = {0, 1, 2, 0, 2, 3};
    staged_meshes.emplace_back();

    if (!staged_meshes.back().Initialize(*device_.Get(), ground)) {
        return false;
    }

    ClearHairState();
    meshes_ = std::move(staged_meshes);
    render_objects_ = std::move(staged_objects);
    render_objects_.push_back({1, {}, {0.20f, 0.25f, 0.32f, 1}, false});

    if (showcase_) {
        render_objects_.clear();
        const DirectX::XMFLOAT4 ivory{0.72f, 0.76f, 0.80f, 1}, teal{0.035f, 0.36f, 0.42f, 1},
            dark{0.018f, 0.035f, 0.055f, 1}, orange{0.85f, 0.24f, 0.045f, 1};
        auto part = [&](DirectX::XMFLOAT3 position, DirectX::XMFLOAT3 scale, DirectX::XMFLOAT4 color) {
            render_objects_.push_back({0, {position, {0, 0, 0}, scale}, color});
        };

        part({0, -0.05f, 0}, {0.75f, 0.85f, 0.48f}, teal);
        part({0, 1.12f, 0}, {0.85f, 0.65f, 0.6f}, ivory);
        part({0, 1.13f, -0.46f}, {0.68f, 0.34f, 0.22f}, dark);
        part({-0.26f, 1.15f, -0.66f}, {0.11f, 0.12f, 0.035f}, orange);
        part({0.26f, 1.15f, -0.66f}, {0.11f, 0.12f, 0.035f}, orange);
        part({0, 0, -0.46f}, {0.28f, 0.28f, 0.07f}, orange);
        part({0, 1.91f, 0}, {0.06f, 0.27f, 0.06f}, dark);
        part({0, 2.16f, 0}, {0.14f, 0.14f, 0.14f}, orange);

        for (float sign : {-1.f, 1.f}) {
            part({sign * 1.02f, 0.25f, 0}, {0.25f, 0.5f, 0.25f}, ivory);
            part({sign * 1.05f, -0.28f, -0.08f}, {0.24f, 0.23f, 0.25f}, orange);
            part({sign * 0.40f, -0.94f, 0}, {0.23f, 0.35f, 0.25f}, dark);
            part({sign * 0.40f, -1.23f, -0.13f}, {0.32f, 0.17f, 0.42f}, ivory);
        }

        part({-2.4f, -0.7f, 0.3f}, {0.65f, 0.65f, 0.65f}, orange);
        part({2.4f, -0.65f, 0.7f}, {0.7f, 0.7f, 0.7f}, teal);
        render_objects_.push_back({1, {}, {0.20f, 0.25f, 0.32f, 1}, false});
        camera_distance_ = 8.5f;
        camera_target_ = {0, 0.3f, 0};
    }

    scene_radius_ = 0;
    for (const auto& object : render_objects_) {
        if (object.mesh_index == 1) {
            continue;
        }

        const auto p = object.transform.position, s = object.transform.scale;
        const float extent = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z) +
                             (showcase_ ? 1.f : 1.7f) * (std::max)({s.x, s.y, s.z});
        scene_radius_ = (std::max)(scene_radius_, extent + 0.15f);
    }

    model_materials_.clear();
    model_materials_.resize(meshes_.size());
    scene_triangles_ = 0;

    for (const auto& object : render_objects_) {
        scene_triangles_ += object.mesh_index == 1 ? 2 : mesh.indices.size() / 3;
    }

    scene_materials_ = 0;
    scene_textures_ = 0;
    outline_width_ = 0.015f;
    light_direction_ = {7, -12, 8};
    ResetCamera();
    return true;
}

bool D3D11Renderer::CreateEffects() {
    const auto path = ExecutableDirectory() / L"shaders/passes/triangle.hlsl";
    Microsoft::WRL::ComPtr<ID3DBlob> code;

    if (!CompileShader(path.c_str(), "ShadowVS", "vs_5_0", code.GetAddressOf()) ||
        FAILED(device_->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                           shadow_shader_.GetAddressOf()))) {
        return false;
    }

    code.Reset();
    if (!CompileShader(path.c_str(), "OutlineVS", "vs_5_0", code.GetAddressOf()) ||
        FAILED(device_->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                           outline_shader_.GetAddressOf()))) {
        return false;
    }

    code.Reset();
    if (!CompileShader(path.c_str(), "OutlinePS", "ps_5_0", code.GetAddressOf()) ||
        FAILED(device_->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                          outline_pixel_.GetAddressOf()))) {
        return false;
    }

    code.Reset();
    if (!CompileShader(path.c_str(), "ShadowPS", "ps_5_0", code.GetAddressOf()) ||
        FAILED(device_->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                          shadow_pixel_.GetAddressOf()))) {
        return false;
    }

    D3D11_TEXTURE2D_DESC texture{};
    texture.Width = texture.Height = 2048;
    texture.MipLevels = texture.ArraySize = 1;
    texture.Format = DXGI_FORMAT_R32_TYPELESS;
    texture.SampleDesc.Count = 1;
    texture.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(device_->CreateTexture2D(&texture, nullptr, shadow_texture_.GetAddressOf()))) {
        return false;
    }

    D3D11_DEPTH_STENCIL_VIEW_DESC depth{};
    depth.Format = DXGI_FORMAT_D32_FLOAT;
    depth.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;

    if (FAILED(
            device_->CreateDepthStencilView(shadow_texture_.Get(), &depth, shadow_depth_.GetAddressOf()))) {
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R32_FLOAT;
    srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srv.Texture2D.MipLevels = 1;

    if (FAILED(device_->CreateShaderResourceView(shadow_texture_.Get(), &srv, shadow_view_.GetAddressOf()))) {
        return false;
    }

    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    sampler.BorderColor[0] = sampler.BorderColor[1] = sampler.BorderColor[2] = sampler.BorderColor[3] = 1;
    sampler.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;

    if (FAILED(device_->CreateSamplerState(&sampler, shadow_sampler_.GetAddressOf()))) {
        return false;
    }

    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;

    if (FAILED(device_->CreateRasterizerState(&raster, solid_state_.GetAddressOf()))) {
        return false;
    }

    raster.FillMode = D3D11_FILL_WIREFRAME;
    if (FAILED(device_->CreateRasterizerState(&raster, wire_state_.GetAddressOf()))) {
        return false;
    }

    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_FRONT;
    raster.FrontCounterClockwise = FALSE;

    if (FAILED(device_->CreateRasterizerState(&raster, outline_state_.GetAddressOf()))) {
        return false;
    }

    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthBias = 1200;
    raster.SlopeScaledDepthBias = 1.5f;
    return SUCCEEDED(device_->CreateRasterizerState(&raster, shadow_state_.GetAddressOf()));
}

bool D3D11Renderer::CreateSampler() {
    D3D11_SAMPLER_DESC sampler_description{};
    sampler_description.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler_description.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    sampler_description.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    sampler_description.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sampler_description.MaxLOD = D3D11_FLOAT32_MAX;
    return SUCCEEDED(device_->CreateSamplerState(&sampler_description, sampler_.GetAddressOf()));
}

void D3D11Renderer::UpdateCamera(float delta_time) {
    if (GetForegroundWindow() != window_ || ImGui::GetIO().WantCaptureMouse ||
        ImGui::GetIO().WantCaptureKeyboard) {
        rotating_camera_ = false;
        return;
    }

    if (GetAsyncKeyState('R') & 0x8000) {
        ResetCamera();
        return;
    }

    POINT mouse_position{};
    GetCursorPos(&mouse_position);

    if (GetAsyncKeyState(VK_RBUTTON) & 0x8000) {
        if (rotating_camera_) {
            camera_yaw_ += static_cast<float>(mouse_position.x - last_mouse_position_.x) * kMouseSensitivity;
            camera_pitch_ -=
                static_cast<float>(mouse_position.y - last_mouse_position_.y) * kMouseSensitivity;
            camera_pitch_ = std::clamp(camera_pitch_, -kPitchLimit, kPitchLimit);
        }

        last_mouse_position_ = mouse_position;
        rotating_camera_ = true;
    } else {
        rotating_camera_ = false;
    }

    const DirectX::XMVECTOR forward = CameraForward(camera_yaw_, camera_pitch_);
    const DirectX::XMVECTOR up = DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
    const DirectX::XMVECTOR right = DirectX::XMVector3Normalize(DirectX::XMVector3Cross(up, forward));

    float zoom_direction = 0.0f;
    if (GetAsyncKeyState('W') & 0x8000) {
        zoom_direction -= 1.0f;
    }

    if (GetAsyncKeyState('S') & 0x8000) {
        zoom_direction += 1.0f;
    }

    camera_distance_ = std::clamp(camera_distance_ + zoom_direction * kCameraZoomSpeed * delta_time,
                                  scene_selection_ == 0 ? 2.0f : kMinimumCameraDistance,
                                  scene_selection_ == 0 ? 40.0f : kMaximumCameraDistance);

    DirectX::XMVECTOR movement = DirectX::XMVectorZero();

    const auto add_movement = [&](int key, DirectX::FXMVECTOR direction) {
        if (GetAsyncKeyState(key) & 0x8000) {
            movement = DirectX::XMVectorAdd(movement, direction);
        }
    };

    add_movement('D', right);
    add_movement('A', DirectX::XMVectorNegate(right));
    add_movement('E', up);
    add_movement('Q', DirectX::XMVectorNegate(up));

    if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(movement)) > 0.0f) {
        const DirectX::XMVECTOR target = DirectX::XMLoadFloat3(&camera_target_);
        movement = DirectX::XMVector3Normalize(movement);
        movement = DirectX::XMVectorScale(movement, kCameraPanSpeed * delta_time);
        DirectX::XMStoreFloat3(&camera_target_, DirectX::XMVectorAdd(target, movement));
    }
    // 相机平移后，也要保持观察点位于所有展示物体的包围球之外。
    auto eye = DirectX::XMVectorSubtract(DirectX::XMLoadFloat3(&camera_target_),
                                         DirectX::XMVectorScale(forward, camera_distance_));
    float eye_radius = DirectX::XMVectorGetX(DirectX::XMVector3Length(eye));

    if (scene_selection_ != 0 && eye_radius < scene_radius_) {
        auto direction = eye_radius > 0.0001f ? DirectX::XMVectorScale(eye, 1.f / eye_radius)
                                              : DirectX::XMVectorNegate(forward);
        eye = DirectX::XMVectorScale(direction, scene_radius_);
    }

    DirectX::XMStoreFloat3(&camera_target_,
                           DirectX::XMVectorAdd(eye, DirectX::XMVectorScale(forward, camera_distance_)));
}

void D3D11Renderer::UpdateGuiDpi() {
    const float scale = GetDpiForWindow(window_) / 96.f;
    if (!gui_ready_ || scale <= 0 || std::abs(scale - gui_dpi_scale_) < .001f) {
        return;
    }

    ImGui::GetStyle().ScaleAllSizes(scale / (gui_dpi_scale_ > 0 ? gui_dpi_scale_ : 1.f));
    auto& io = ImGui::GetIO();
    io.Fonts->Clear();
    ImFontConfig font;
    font.SizePixels = 13.f * scale;
    io.Fonts->AddFontDefault(&font);
    ImGui_ImplDX11_InvalidateDeviceObjects();
    gui_dpi_scale_ = scale;
}

void D3D11Renderer::Render() {
    // 一帧导览：窗口/输入/动画 -> 阴影 -> SSAO几何与估计 -> 主着色/描边
    // -> SSAA降采样和HDR色调映射 -> 原分辨率UI -> Present。
    if (capture_api && frames_ == 4) {
        capture_api->StartFrameCapture(nullptr, nullptr);
    }

    RECT client{};
    GetClientRect(window_, &client);
    const UINT width = client.right - client.left;
    const UINT height = client.bottom - client.top;

    if (IsIconic(window_) || !width || !height) {
        temporal_was_minimized_ = true;
        Sleep(16);
        return;
    }

    if (temporal_was_minimized_) {
        ResetTemporalHistory("window restored");
        temporal_was_minimized_ = false;
    }

    if ((width != static_cast<UINT>(viewport_.Width) || height != static_cast<UINT>(viewport_.Height)) &&
        !Resize(width, height)) {
        MessageBoxW(window_, L"Failed to resize rendering resources.", L"Renderer", MB_OK);
        PostMessageW(window_, WM_CLOSE, 0, 0);
        return;
    }

    const auto cpu_start = std::chrono::steady_clock::now();
    if (gpu_pending_) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
        UINT64 begin = 0, end = 0;

        if (context_->GetData(gpu_disjoint_.Get(), &disjoint, sizeof(disjoint),
                              D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            context_->GetData(gpu_start_.Get(), &begin, sizeof(begin), D3D11_ASYNC_GETDATA_DONOTFLUSH) ==
                S_OK &&
            context_->GetData(gpu_end_.Get(), &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
            if (!disjoint.Disjoint && disjoint.Frequency) {
                gpu_ms_ = double(end - begin) * 1000.0 / disjoint.Frequency;
                std::array<UINT64, 10> ticks{};
                ticks.front() = begin;
                ticks.back() = end;
                bool ready = true;

                for (size_t i = 0; i < pass_timestamps_.size(); ++i) {
                    ready =
                        ready && context_->GetData(pass_timestamps_[i].Get(), &ticks[i + 1], sizeof(UINT64),
                                                   D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
                }

                if (ready) {
                    pending_profile_.gpu = gpu_ms_;
                    for (size_t i = 0; i < 9; ++i) {
                        pending_profile_.passes[i] =
                            double(ticks[i + 1] - ticks[i]) * 1000.0 / disjoint.Frequency;
                    }

                    latest_profile_ = pending_profile_;
                    if (benchmark_enabled_ && pending_profile_.frame >= benchmark_warmup_) {
                        profile_samples_.push_back(pending_profile_);
                    }
                }
            }

            gpu_pending_ = false;
        }
    }
    // 未取回上一份计时结果时不覆盖查询；DONOTFLUSH避免为计时强行等待GPU。
    const bool measure = !gpu_pending_;
    if (measure) {
        pending_profile_ = ProfileSample{};
        pending_profile_.frame = frames_;
        context_->Begin(gpu_disjoint_.Get());
        context_->End(gpu_start_.Get());
    }

    UpdateGuiDpi();
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    // 先处理控件，再更新动画和绘制，使本帧选择能参与本帧资源/策略判断。
    DrawControls(width, height);
    const ULONGLONG current_time_ms = GetTickCount64();
    const float delta_time = static_cast<float>(current_time_ms - previous_frame_time_ms_) / 1000.0f;
    previous_frame_time_ms_ = current_time_ms;
    UpdateCamera((std::min)(delta_time, 0.1f));
    UpdateHair(fixed_dt_ > 0 ? fixed_dt_ : delta_time);
    UpdateTemporalDemo(fixed_dt_ > 0 ? fixed_dt_ : delta_time);

    const bool uv_debug_key_down =
        GetForegroundWindow() == window_ && (GetAsyncKeyState(VK_F3) & 0x8000) != 0;
    if (uv_debug_key_down && !uv_debug_key_down_) {
        show_uv_debug_texture_ = !show_uv_debug_texture_;
    }

    uv_debug_key_down_ = uv_debug_key_down;
    for (int i = 0; i < 8; ++i) {
        const int keys[] = {VK_F1, VK_F2, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9};
        const bool down = GetForegroundWindow() == window_ && (GetAsyncKeyState(keys[i]) & 0x8000);

        if (down && !effect_keys_[i]) {
            if (i == 0) {
                wireframe_ = !wireframe_;
            }

            if (i == 1) {
                toon_ = !toon_;
            }

            if (i == 2) {
                outlines_ = !outlines_;
            }

            if (i == 3) {
                shadows_ = !shadows_;
            }

            if (i == 4) {
                debug_view_ = (debug_view_ + 1) % 4;
            }

            if (i == 5) {
                ssao_enabled_ = !ssao_enabled_;
            }

            if (i == 6) {
                show_gui_ = !show_gui_;
            }

            if (i == 7) {
                shading_override_ = shading_override_ == 3 ? -1 : shading_override_ + 1;
                showcase_preset_ = -1;
            }
        }

        effect_keys_[i] = down;
    }

    if (ssaa_.Hdr() != NeedsHdr() &&
        !ssaa_.Resize(context_.Get(), width, height, ssaa_enabled_, NeedsHdr(), taa_enabled_)) {
        PostMessageW(window_, WM_CLOSE, 0, 0);
        return;
    }
    // 有SSAA或HDR时先画到浮点离屏缓冲；两者都关闭时直接写窗口后缓冲。
    auto* scene_target = ssaa_.Target() ? ssaa_.Target() : render_target_.Get();
    auto* scene_depth = ssaa_.Depth() ? ssaa_.Depth() : depth_view_.Get();
    D3D11_VIEWPORT scene_viewport{0, 0, float(ssaa_.Width()), float(ssaa_.Height()), 0, 1};
    const float clear_color[] = {0.045f, 0.065f, 0.095f, 1.0f};
    context_->OMSetRenderTargets(1, &scene_target, scene_depth);
    context_->ClearRenderTargetView(scene_target, clear_color);
    context_->ClearDepthStencilView(scene_depth, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

    if (IsPortrait() && studio_enabled_ && debug_view_ == 0 && !wireframe_) {
        studio_backdrop_.Draw(context_.Get(), scene_target, ssaa_.Width(), ssaa_.Height());
        context_->OMSetRenderTargets(1, &scene_target, scene_depth);
    }

    const DirectX::XMVECTOR camera_forward = CameraForward(camera_yaw_, camera_pitch_);
    const DirectX::XMVECTOR camera_target = DirectX::XMLoadFloat3(&camera_target_);
    const DirectX::XMVECTOR camera_position =
        DirectX::XMVectorSubtract(camera_target, DirectX::XMVectorScale(camera_forward, camera_distance_));
    // 当前DX11项目使用左手视空间，相机前方为+Z，投影后的深度范围为[0,1]。
    // 顶点着色器输出裁剪坐标；透视除法、裁剪和光栅化由GPU固定阶段完成。
    const DirectX::XMMATRIX view = DirectX::XMMatrixLookToLH(camera_position, camera_forward,
                                                             DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    DirectX::XMMATRIX projection = DirectX::XMMatrixPerspectiveFovLH(
        DirectX::XMConvertToRadians(fov_degrees_), viewport_.Width / viewport_.Height, 0.1f, 100.0f);

    const auto unjittered_projection = projection;
    const bool run_taa = taa_enabled_ && !wireframe_ && debug_view_ == 0 && !IsHairActive();
    const auto signature = TemporalSignature();

    if (signature != temporal_signature_) {
        ResetTemporalHistory("render settings");
        temporal_signature_ = signature;
    }

    if (run_taa) {
        temporal_jitter_pixels_ = TemporalMath::Jitter(temporal_jitter_++);
        projection = TemporalMath::JitterProjection(projection, temporal_jitter_pixels_, width, height);
    } else {
        temporal_jitter_pixels_ = {0, 0};
        if (taa_.Valid()) {
            ResetTemporalHistory("TAA bypass");
        }
    }

    context_->IASetInputLayout(input_layout_.Get());
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(vertex_shader_.Get(), nullptr, 0);
    ID3D11Buffer* constant_buffer = constant_buffer_.Get();
    context_->VSSetConstantBuffers(0, 1, &constant_buffer);
    shader_manager_.Bind(context_.Get(), MaterialShading::Toon);
    context_->PSSetConstantBuffers(0, 1, &constant_buffer);
    ID3D11ShaderResourceView* texture_view = texture_view_.Get();
    context_->PSSetShaderResources(0, 1, &texture_view);
    ID3D11SamplerState* sampler = sampler_.Get();
    context_->PSSetSamplers(0, 1, &sampler);

    ProfileMark(0, measure); // 清屏/背景结束，阴影开始。
    // 阴影Pass：从平行光方向用正交投影记录最近深度，之后主着色比较可见性。
    const auto light_vector = DirectX::XMVector3Normalize(DirectX::XMLoadFloat3(&light_direction_));
    const auto light_up = std::abs(DirectX::XMVectorGetY(light_vector)) > 0.99f
                              ? DirectX::XMVectorSet(0, 0, 1, 0)
                              : DirectX::XMVectorSet(0, 1, 0, 0);
    const auto light_center =
        scene_selection_ == 3
            ? DirectX::XMVectorSet(0, 1.2f, 0, 0)
            : (scene_selection_ == 0 ? DirectX::XMVectorSet(0, 2, 2, 0) : DirectX::XMVectorZero());
    const float light_distance = scene_selection_ == 0 ? 24.f : 16.f;
    const float light_extent = scene_selection_ == 3 ? 12.f : (scene_selection_ == 0 ? 28.f : 22.f);
    const auto light_view_projection =
        DirectX::XMMatrixLookAtLH(
            DirectX::XMVectorSubtract(light_center, DirectX::XMVectorScale(light_vector, light_distance)),
            light_center, light_up) *
        DirectX::XMMatrixOrthographicLH(light_extent, light_extent, 0.1f,
                                        scene_selection_ == 0 ? 60.f : 40.f);
    ID3D11ShaderResourceView* empty = nullptr;
    // 同一纹理不能一边当采样输入SRV、一边当深度输出DSV，写阴影前先解绑。
    context_->PSSetShaderResources(1, 1, &empty);
    context_->OMSetDepthStencilState(nullptr, 0); // AO调试全屏Pass可能关闭过深度；阴影显式恢复。
    context_->OMSetRenderTargets(0, nullptr, shadow_depth_.Get());
    context_->ClearDepthStencilView(shadow_depth_.Get(), D3D11_CLEAR_DEPTH, 1, 0);
    D3D11_VIEWPORT shadow_viewport{0, 0, 2048, 2048, 0, 1};
    context_->RSSetViewports(1, &shadow_viewport);
    context_->RSSetState(shadow_state_.Get());
    context_->VSSetShader(shadow_shader_.Get(), nullptr, 0);
    context_->PSSetShader(nullptr, nullptr, 0);
    context_->PSSetConstantBuffers(0, 1, &constant_buffer);
    context_->PSSetSamplers(0, 1, &sampler);

    if (shadows_) {
        for (const auto& object : render_objects_) {
            BindObjectVertex(object, shadow_shader_.Get(), skin_shadow_.Get());
            SceneConstants constants{};
            DirectX::XMStoreFloat4x4(&constants.world_view_projection,
                                     DirectX::XMMatrixTranspose(ObjectWorld(object) * light_view_projection));
            const auto& asset = model_materials_[object.mesh_index];

            if (asset.ranges.empty()) {
                context_->PSSetShader(nullptr, nullptr, 0);
                context_->UpdateSubresource(constant_buffer_.Get(), 0, nullptr, &constants, 0, 0);
                meshes_[object.mesh_index].Draw(*context_.Get());
            } else {
                for (const auto& range : asset.ranges) {
                    const auto& material = asset.materials[range.material_index];
                    // 镂空材质仍需PS做alpha丢弃，否则发片透明区域也会投出实心阴影。
                    const bool cutout = material.alpha_cutoff >= 0 && material.texture;
                    constants.texture_options = {0, 0, cutout ? 1.f : 0.f, material.alpha_cutoff};
                    auto* alpha = material.texture ? material.texture.Get() : texture_view;
                    context_->PSSetShaderResources(4, 1, &alpha);
                    context_->PSSetShader(cutout ? shadow_pixel_.Get() : nullptr, nullptr, 0);
                    context_->UpdateSubresource(constant_buffer_.Get(), 0, nullptr, &constants, 0, 0);
                    DrawObjectRange(object, range.first_index, range.index_count);
                }
            }
        }
    }

    ProfileMark(1, measure);
    if (run_taa) {
        DrawTemporalGeometry(view, unjittered_projection, projection);
    }

    ProfileMark(2, measure);
    // SSAO先画相机视角的法线/线性深度，再计算并保边滤波；它不代替光源阴影。
    const bool render_ao = ssao_enabled_ && ((debug_view_ == 0 && !wireframe_) || debug_view_ == 3);
    if (render_ao) {
        ssao_.BeginGeometry(context_.Get());
        for (const auto& object : render_objects_) {
            const auto& asset = model_materials_[object.mesh_index];
            if (asset.ranges.empty()) {
                ssao_.DrawGeometry(context_.Get(), meshes_[object.mesh_index], object.transform.WorldMatrix(),
                                   view, projection);
            } else {
                for (const auto& range : asset.ranges) {
                    const auto& material = asset.materials[range.material_index];
                    if (IsHairActive() && object.mesh_index == 0) {
                        ssao_.DrawSkinnedGeometry(context_.Get(), skinned_mesh_, ObjectWorld(object), view,
                                                  projection, range.first_index, range.index_count,
                                                  material.texture.Get(), sampler_.Get(),
                                                  material.alpha_cutoff);
                    } else {
                        ssao_.DrawGeometry(context_.Get(), meshes_[object.mesh_index], ObjectWorld(object),
                                           view, projection, range.first_index, range.index_count,
                                           material.texture.Get(), sampler_.Get(), material.alpha_cutoff);
                    }
                }
            }
        }
    }

    ProfileMark(3, measure);
    if (render_ao) {
        ssao_.Evaluate(context_.Get(), projection, ssao_settings_);
    }

    ProfileMark(4, measure);
    // 全屏AO会改动管线状态；回到主着色时显式恢复目标、深度、视口和Shader。
    context_->OMSetRenderTargets(1, &scene_target, scene_depth);
    context_->OMSetDepthStencilState(nullptr, 0);
    context_->RSSetViewports(1, &scene_viewport);
    context_->IASetInputLayout(input_layout_.Get());
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(vertex_shader_.Get(), nullptr, 0);
    shader_manager_.Bind(context_.Get(), MaterialShading::Toon);
    context_->VSSetConstantBuffers(0, 1, &constant_buffer);
    context_->PSSetConstantBuffers(0, 1, &constant_buffer);
    context_->PSSetShaderResources(0, 1, &texture_view);
    context_->PSSetSamplers(0, 1, &sampler);
    ssao_.BindForLighting(context_.Get(), render_ao, ssao_settings_);
    environment_.Bind(context_.Get());
    context_->RSSetState(wireframe_ ? wire_state_.Get() : solid_state_.Get());
    auto* shadow_resource = shadow_view_.Get();
    auto* shadow_sampler = shadow_sampler_.Get();
    context_->PSSetShaderResources(1, 1, &shadow_resource);
    context_->PSSetSamplers(1, 1, &shadow_sampler);
    material_draws_.fill(0);

    for (const RenderObject& object : render_objects_) {
        if (IsPortrait() && studio_enabled_ && object.mesh_index == 1 && debug_view_ == 0 && !wireframe_) {
            continue;
        }

        BindObjectVertex(object, vertex_shader_.Get(), skin_vertex_.Get());
        const DirectX::XMMATRIX world = ObjectWorld(object);
        // DirectXMath按行向量组合W*V*P；HLSL默认列主序存储，上传时转置保持含义。
        // 法线需要逆转置：这里存inverse(world)，由HLSL列主序读取形成所需转置。
        SceneConstants constants{};
        DirectX::XMStoreFloat4x4(&constants.world, DirectX::XMMatrixTranspose(world));
        DirectX::XMStoreFloat4x4(&constants.world_view_projection,
                                 DirectX::XMMatrixTranspose(world * view * projection));
        DirectX::XMStoreFloat4(&constants.camera_position, DirectX::XMVectorSetW(camera_position, 1.0f));
        constants.light_direction = {light_direction_.x, light_direction_.y, light_direction_.z, 0};
        constants.material_color =
            showcase_ ? object.color
                      : (object.mesh_index == 1
                             ? DirectX::XMFLOAT4{0.20f, 0.25f, 0.32f, 1}
                             : DirectX::XMFLOAT4{base_color_[0], base_color_[1], base_color_[2], 1});
        DirectX::XMStoreFloat4x4(&constants.light_view_projection,
                                 DirectX::XMMatrixTranspose(light_view_projection));
        DirectX::XMStoreFloat4x4(&constants.normal_matrix, DirectX::XMMatrixInverse(nullptr, world));
        constants.effects = {toon_ ? 1.f : 0.f, shadows_ ? 1.f : 0.f, static_cast<float>(debug_view_),
                             outline_width_};
        if (IsHairActive() && object.mesh_index == 0) {
            constants.effects.w /= std::abs(rig_asset_.display._11);
        }

        constants.texture_options = {show_uv_debug_texture_ ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
        if (scene_selection_ == 0) {
            const auto scale = object.transform.scale;
            constants.effects.w /= (std::max)({scale.x, scale.y, scale.z});
        }

        const auto tint = constants.material_color;
        const auto& asset = model_materials_[object.mesh_index];

        if (asset.ranges.empty()) {
            context_->PSSetShaderResources(0, 1, &texture_view);
            // 程序化地面使用哑光材质；原机器人保留适度高光。
            const float strength = object.mesh_index == 1 ? 0.f : ((scene_selection_ == 1) ? .12f : .02f);
            constants.specular_settings = {strength * highlight_strength_, strength * highlight_strength_,
                                           strength * highlight_strength_,
                                           scene_selection_ == 1 ? 64.f : 32.f};
            context_->PSSetShaderResources(4, 1, &texture_view);
            constants.studio_shade = fallback_material_.studio.shade;
            constants.studio_light = fallback_material_.studio.light;
            constants.studio_params = fallback_material_.studio.params;
            context_->UpdateSubresource(constant_buffer_.Get(), 0, nullptr, &constants, 0, 0);
            BindMaterial(fallback_material_);
            meshes_[object.mesh_index].Draw(*context_.Get());
        } else {
            for (const auto& range : asset.ranges) {
                // 一个范围对应一次材质绑定与DrawIndexed；共享顶点不要求材质也相同。
                const auto& material = asset.materials[range.material_index];
                constants.material_color = {tint.x * material.color.x, tint.y * material.color.y,
                                            tint.z * material.color.z, 1};
                constants.specular_settings = {
                    material.specular.x * highlight_strength_, material.specular.y * highlight_strength_,
                    material.specular.z * highlight_strength_, material.specular.w};
                constants.studio_shade = material.studio.shade;
                constants.studio_light = material.studio.light;
                constants.studio_params = material.studio.params;
                const bool textured =
                    material_textures_enabled_ && material.texture && !show_uv_debug_texture_;
                constants.texture_options.y = textured ? 1.f : 0.f;
                constants.texture_options.z = material.alpha_cutoff >= 0 && material.texture ? 1.f : 0.f;
                constants.texture_options.w = material.alpha_cutoff;
                auto* resource = textured ? material.texture.Get() : texture_view;
                context_->PSSetShaderResources(0, 1, &resource);
                auto* alpha = material.texture ? material.texture.Get() : texture_view;
                context_->PSSetShaderResources(4, 1, &alpha);
                context_->UpdateSubresource(constant_buffer_.Get(), 0, nullptr, &constants, 0, 0);
                BindMaterial(material);
                DrawObjectRange(object, range.first_index, range.index_count);
            }
        }

        if (outlines_ && !wireframe_ && object.draw_outline && debug_view_ == 0) {
            // 反向外壳描边：沿法线膨胀后剔除正面，仅让外露的背面形成轮廓线。
            // 同样使用蒙皮和alpha裁剪，避免轮廓与动态头发脱节。
            BindObjectVertex(object, outline_shader_.Get(), skin_outline_.Get());
            context_->PSSetShader(outline_pixel_.Get(), nullptr, 0);
            context_->RSSetState(outline_state_.Get());

            if (asset.ranges.empty()) {
                constants.texture_options.z = 0;
                context_->UpdateSubresource(constant_buffer_.Get(), 0, nullptr, &constants, 0, 0);
                meshes_[object.mesh_index].Draw(*context_.Get());
            } else {
                for (const auto& range : asset.ranges) {
                    const auto& material = asset.materials[range.material_index];
                    constants.texture_options.z = material.alpha_cutoff >= 0 && material.texture ? 1.f : 0.f;
                    constants.texture_options.w = material.alpha_cutoff;
                    auto* alpha = material.texture ? material.texture.Get() : texture_view;
                    context_->PSSetShaderResources(4, 1, &alpha);
                    context_->UpdateSubresource(constant_buffer_.Get(), 0, nullptr, &constants, 0, 0);
                    DrawObjectRange(object, range.first_index, range.index_count);
                }
            }

            BindObjectVertex(object, vertex_shader_.Get(), skin_vertex_.Get());
            shader_manager_.Bind(context_.Get(), MaterialShading::Toon);
            context_->RSSetState(solid_state_.Get());
        }
    }

    if (debug_view_ == 3) {
        ssao_.DrawDebug(context_.Get(), scene_target, ssao_settings_, render_ao);
    }

    ProfileMark(5, measure); // 主着色与交错描边合并统计。
    ID3D11ShaderResourceView* resolved = nullptr;
    if (run_taa) {
        resolved = taa_.Resolve(context_.Get(), ssaa_.Color(), temporal_geometry_.Motion(),
                                temporal_geometry_.Guide(), temporal_jitter_pixels_, taa_settings_);
    }

    ProfileMark(6, measure);
    // TAA历史保留线性HDR，曝光/ACES只在输出时应用一次；GUI不进入历史。
    if (ssaa_.Target()) {
        ssaa_.Resolve(context_.Get(), render_target_.Get(), exposure_, resolved);
    }

    if (run_taa && temporal_debug_ != TaaDebugView::Resolved) {
        taa_.DrawDebug(context_.Get(), render_target_.Get(), temporal_geometry_.Motion(),
                       temporal_geometry_.Guide(), temporal_debug_);
    }

    ProfileMark(7, measure);
    DirectX::XMStoreFloat4x4(&temporal_previous_view_, view);
    DirectX::XMStoreFloat4x4(&temporal_previous_projection_, unjittered_projection);
    temporal_previous_worlds_.resize(render_objects_.size());

    for (size_t i = 0; i < render_objects_.size(); ++i) {
        DirectX::XMStoreFloat4x4(&temporal_previous_worlds_[i], ObjectWorld(render_objects_[i]));
    }

    temporal_previous_valid_ = run_taa;
    if (IsHairActive() && hair_debug_ && show_gui_) {
        const auto transform = ObjectWorld(render_objects_[0]) * view * projection;
        auto project = [&](DirectX::XMFLOAT3 p, ImVec2& screen) {
            auto clip = DirectX::XMVector4Transform(DirectX::XMVectorSet(p.x, p.y, p.z, 1), transform);
            const float w = DirectX::XMVectorGetW(clip);

            if (w <= .001f) {
                return false;
            }

            screen = {(DirectX::XMVectorGetX(clip) / w * .5f + .5f) * viewport_.Width,
                      (-DirectX::XMVectorGetY(clip) / w * .5f + .5f) * viewport_.Height};
            return true;
        };

        auto* draw = ImGui::GetForegroundDrawList();

        for (const auto& segment : spring_->Segments()) {
            ImVec2 a, b;
            if (project(skeleton_->Position(segment.node), a) && project(segment.current, b)) {
                draw->AddLine(a, b, IM_COL32(250, 210, 65, 220), 1.5f);
                draw->AddCircleFilled(b, 2, IM_COL32(250, 210, 65, 220));
            }
        }

        for (const auto& collider : rig_asset_.colliders) {
            DirectX::XMFLOAT3 center;
            DirectX::XMStoreFloat3(&center,
                                   DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&collider.offset),
                                                                    skeleton_->World(collider.node)));
            for (int plane = 0; plane < 3; ++plane) {
                for (int i = 0; i < 24; ++i) {
                    auto point = [&](int j) {
                        float angle = j * DirectX::XM_2PI / 24;
                        auto p = center;
                        float* coordinates = &p.x;
                        coordinates[plane] += collider.radius * std::cos(angle);
                        coordinates[(plane + 1) % 3] += collider.radius * std::sin(angle);
                        return p;
                    };

                    ImVec2 a, b;

                    if (project(point(i), a) && project(point(i + 1), b)) {
                        draw->AddLine(a, b, IM_COL32(85, 235, 160, 130));
                    }
                }
            }
        }
    }
    // GUI永远在窗口分辨率绘制，不参与降采样。
    context_->OMSetRenderTargets(1, render_target_.GetAddressOf(), nullptr);
    context_->RSSetViewports(1, &viewport_);
    ImGui::Render();

    if (show_gui_) {
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }

    if (capture_api && frames_ == 4) {
        capture_api->EndFrameCapture(nullptr, nullptr);
    }

    if (measure) {
        context_->End(gpu_end_.Get());
        context_->End(gpu_disjoint_.Get());
        gpu_pending_ = true;
        pending_profile_.cpu_submit =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpu_start).count();
    }

    ++frames_;
    wchar_t sequence_folder[1024]{};

    if (GetEnvironmentVariableW(L"DX11_SEQUENCE", sequence_folder, 1024) && frames_ % 3 == 0) {
        std::wostringstream name;
        name << L"frame-" << std::setw(4) << std::setfill(L'0') << frames_ << L".bmp";
        Capture(std::filesystem::path(sequence_folder) / name.str());
    }

    wchar_t benchmark[1024]{};
    if (frames_ == benchmark_frames_ && GetEnvironmentVariableW(L"DX11_BENCHMARK", benchmark, 1024)) {
        std::ofstream report{std::filesystem::path(benchmark)};
        report << "frame,gpu_ms,cpu_submit_ms,present_ms,setup_ms,shadow_ms,temporal_geometry_ms,ao_geometry_"
                  "ms,ao_filter_ms,main_outline_ms,taa_resolve_ms,resolve_ms,gui_ms\n";
        for (const auto& sample : profile_samples_) {
            report << sample.frame << ',' << sample.gpu << ',' << sample.cpu_submit << ',' << sample.present;
            for (double pass : sample.passes) {
                report << ',' << pass;
            }

            report << '\n';
        }

        auto metadata_path = std::filesystem::path(benchmark);
        metadata_path += L".txt";
        std::ofstream metadata(metadata_path);
        metadata << "Adapter: " << adapter_name_ << "\nResolution: " << viewport_.Width << 'x'
                 << viewport_.Height << "\nScene: "
                 << (scene_selection_ == 3
                         ? "gallery"
                         : (scene_selection_ == 0 ? "village" : (scene_selection_ == 1 ? "robot" : "custom")))
                 << "\nObjects/triangles/materials/textures: " << render_objects_.size() << '/'
                 << scene_triangles_ << '/' << scene_materials_ << '/' << scene_textures_
                 << "\nAA mode: " << (taa_enabled_ ? "taa" : (ssaa_enabled_ ? "ssaa" : "none"))
                 << "\nTemporal motion: " << static_cast<int>(temporal_motion_) << "\nFixed dt: " << fixed_dt_
                 << "\nTemporal simulation time: " << temporal_time_
                 << "\nSSAA: " << (ssaa_enabled_ ? "2x dimensions, 4 samples/pixel" : "off")
                 << "\nInternal resolution: " << ssaa_.Width() << 'x' << ssaa_.Height()
                 << "\nSSAO: " << (ssao_enabled_ ? "on" : "off")
                 << "\nAO samples: 16\nAO resolution: half\nAO radius/bias/strength: "
                 << ssao_settings_.radius << '/' << ssao_settings_.bias << '/' << ssao_settings_.strength
                 << "\nAsset: " << (scene_selection_ == 3 ? gallery_entries_[gallery_selection_].id : "n/a")
                 << "\nIBL enabled/diffuse/reflection/style: " << environment_enabled_ << '/'
                 << environment_strength_ << '/' << reflection_strength_ << '/' << pbr_style_
                 << "\nEnvironment CPU preparation/submission ms (not GPU bake time): "
                 << environment_prepare_ms_ << "\nVSync interval: " << present_interval_
                 << "\nWarmup: " << benchmark_warmup_ << " frames\nRun: " << benchmark_frames_
                 << " frames\nValid timestamp samples: " << profile_samples_.size()
                 << "\nGPU timestamp scope: setup/background, shadow, temporal geometry, AO geometry, AO "
                    "evaluate+filter, main+outline, TAA resolve, resolve/ACES, GUI; excludes Present and "
                    "captures.\n"
                 << "CPU submit: Render work excluding Present/file IO; not total CPU frame time. GPU "
                    "intervals may include command submission bubbles.\n";
        PostMessageW(window_, WM_CLOSE, 0, 0);
    }

    static unsigned frame_number = 0;
    wchar_t capture_frame_text[32]{};
    unsigned capture_frame = 5;

    if (GetEnvironmentVariableW(L"DX11_CAPTURE_FRAME", capture_frame_text, 32)) {
        capture_frame = (std::max)(5, _wtoi(capture_frame_text));
    }

    if (++frame_number == capture_frame) {
        wchar_t capture_path[1024]{};
        if (GetEnvironmentVariableW(L"DX11_CAPTURE", capture_path, 1024)) {
            Capture(capture_path);
            auto metadata_path = std::filesystem::path(capture_path);
            metadata_path += L".scene.txt";
            std::ofstream metadata(metadata_path);
            metadata
                << "Scene: "
                << (scene_selection_ == 3
                        ? "gallery"
                        : (scene_selection_ == 0 ? "village" : (scene_selection_ == 1 ? "robot" : "custom")))
                << "\nAsset: " << (scene_selection_ == 3 ? gallery_entries_[gallery_selection_].id : "n/a")
                << "\nObjects: " << render_objects_.size() << "\nTriangles: " << scene_triangles_
                << "\nMaterials: " << scene_materials_ << "\nTextures: " << scene_textures_
                << "\nShading override: "
                << (shading_override_ < 0
                        ? "Material default"
                        : ShaderManager::Name(static_cast<MaterialShading>(shading_override_)))
                << "\nMaterial draws Toon/Blinn/Studio/PBR/Debug: " << material_draws_[0] << '/'
                << material_draws_[1] << '/' << material_draws_[2] << '/' << material_draws_[3] << '/'
                << material_draws_[4] << "\nHDR: " << (ssaa_.Hdr() ? "on (ACES)" : "off")
                << "\nExposure: " << exposure_ << "\nPBR light strength: " << light_strength_
                << "\nIBL enabled/diffuse/reflection/style: " << environment_enabled_ << '/'
                << environment_strength_ << '/' << reflection_strength_ << '/' << pbr_style_
                << "\nHighlight strength: " << highlight_strength_
                << "\nPortrait: " << (IsPortrait() ? "on" : "off")
                << "\nStudio: " << (IsPortrait() && studio_enabled_ ? "on" : "off")
                << "\nUI: " << (show_gui_ ? "on" : "off") << "\nHair rig: " << (IsHairActive() ? "on" : "off")
                << "\nHair physics: " << (IsHairActive() && physics_enabled_ ? "on" : "off")
                << "\nHair time/head yaw: " << hair_time_ << ',' << current_head_yaw_
                << "\nHair length error: " << (IsHairActive() ? spring_->MaximumLengthError(*skeleton_) : 0)
                << "\nCamera target: " << camera_target_.x << ',' << camera_target_.y << ','
                << camera_target_.z << "\nCamera distance/yaw/pitch/fov: " << camera_distance_ << ','
                << camera_yaw_ << ',' << camera_pitch_ << ',' << fov_degrees_
                << "\nWindow DPI: " << GetDpiForWindow(window_) << "\nDPI awareness: "
                << (AreDpiAwarenessContextsEqual(GetWindowDpiAwarenessContext(window_),
                                                 DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)
                        ? "PerMonitorV2"
                        : "other")
                << "\nOutput: " << viewport_.Width << 'x' << viewport_.Height
                << "\nInternal: " << ssaa_.Width() << 'x' << ssaa_.Height()
                << "\nHDR: " << (ssaa_.Hdr() ? "on" : "off")
                << "\nAA mode: " << (taa_enabled_ ? "taa" : (ssaa_enabled_ ? "ssaa" : "none"))
                << "\nTAA history frames/resets: " << taa_.Frames() << '/' << temporal_resets_
                << "\nTAA reset reason: " << temporal_reset_reason_
                << "\nTAA motion: " << static_cast<int>(temporal_motion_) << "\nFixed dt: " << fixed_dt_
                << "\nTemporal simulation time: " << temporal_time_
                << "\nSSAA: " << (ssaa_enabled_ ? "on" : "off")
                << "\nSSAO: " << (ssao_enabled_ ? "on" : "off") << '\n';
            Microsoft::WRL::ComPtr<ID3D11InfoQueue> info;

            if (SUCCEEDED(device_.As(&info))) {
                auto log_path = std::filesystem::path(capture_path);
                log_path += L".validation.txt";
                std::ofstream log(log_path);
                unsigned errors = 0, warnings = 0;

                for (UINT64 i = 0; i < info->GetNumStoredMessages(); ++i) {
                    SIZE_T size = 0;
                    info->GetMessage(i, nullptr, &size);
                    std::vector<char> bytes(size);
                    auto* message = reinterpret_cast<D3D11_MESSAGE*>(bytes.data());

                    if (SUCCEEDED(info->GetMessage(i, message, &size))) {
                        if (message->Severity <= D3D11_MESSAGE_SEVERITY_ERROR) {
                            ++errors;
                        }

                        if (message->Severity == D3D11_MESSAGE_SEVERITY_WARNING) {
                            ++warnings;
                        }

                        if (message->Severity <= D3D11_MESSAGE_SEVERITY_WARNING) {
                            log << message->pDescription << '\n';
                        }
                    }
                }

                log << "Errors: " << errors << "\nWarnings: " << warnings << '\n';
            }

            PostMessageW(window_, WM_CLOSE, 0, 0);
        }
    }
    // 提交到显示系统；前面的Draw只是向GPU排队，Present不是CPU逐像素绘图。
    const auto present_start = std::chrono::steady_clock::now();
    const HRESULT presented = swap_chain_->Present(present_interval_, 0);

    if (measure) {
        pending_profile_.present =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - present_start)
                .count();
    }

    if (FAILED(presented)) {
        MessageBoxW(window_, L"Presentation failed. Check GPU/device availability.", L"Renderer", MB_OK);
        PostMessageW(window_, WM_CLOSE, 0, 0);
    }
}

bool D3D11Renderer::Capture(const std::filesystem::path& path) {
    // 显示纹理不能直接作为普通CPU数组读取，先复制到可读的staging资源再Map。
    Microsoft::WRL::ComPtr<ID3D11Texture2D> back, staging;
    if (FAILED(swap_chain_->GetBuffer(0, IID_PPV_ARGS(back.GetAddressOf())))) {
        return false;
    }

    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;

    if (FAILED(device_->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) {
        return false;
    }

    context_->CopyResource(staging.Get(), back.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};

    if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }

    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + desc.Width * desc.Height * 4;
    info.biSize = sizeof(info);
    info.biWidth = desc.Width;
    info.biHeight = -static_cast<LONG>(desc.Height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<char*>(&file), sizeof(file));
    output.write(reinterpret_cast<char*>(&info), sizeof(info));
    std::vector<unsigned char> row(desc.Width * 4);

    for (UINT y = 0; y < desc.Height; ++y) {
        // GPU每行可能有对齐填充，必须用RowPitch；同时将RGBA换成BMP所需BGRA。
        const auto* source = static_cast<unsigned char*>(mapped.pData) + y * mapped.RowPitch;
        for (UINT x = 0; x < desc.Width; ++x) {
            row[x * 4] = source[x * 4 + 2];
            row[x * 4 + 1] = source[x * 4 + 1];
            row[x * 4 + 2] = source[x * 4];
            row[x * 4 + 3] = 255;
        }

        output.write(reinterpret_cast<char*>(row.data()), row.size());
    }

    context_->Unmap(staging.Get(), 0);
    auto metadata_path = path;
    metadata_path += L".render.txt";
    std::ofstream metadata(metadata_path);
    metadata << "Output: " << desc.Width << 'x' << desc.Height << "\nInternal: " << ssaa_.Width() << 'x'
             << ssaa_.Height() << "\nAA mode: " << (taa_enabled_ ? "taa" : (ssaa_enabled_ ? "ssaa" : "none"))
             << "\nTAA history frames/resets: " << taa_.Frames() << '/' << temporal_resets_
             << "\nTAA reset reason: " << temporal_reset_reason_
             << "\nTAA motion: " << static_cast<int>(temporal_motion_)
             << "\nSSAA: " << (ssaa_enabled_ ? "on" : "off") << "\nSSAO: " << (ssao_enabled_ ? "on" : "off")
             << "\nSSAO geometry: " << ssao_.Width() << 'x' << ssao_.Height() << "\nScene: "
             << (scene_selection_ == 0 ? "village" : (scene_selection_ == 1 ? "robot" : "custom")) << '\n';
    return output.good();
}

bool D3D11Renderer::Resize(unsigned int width, unsigned int height) {
    // ResizeBuffers前释放旧后缓冲引用；窗口、场景与AO尺寸按依赖顺序一起更新。
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    render_target_.Reset();
    depth_view_.Reset();
    depth_texture_.Reset();

    if (FAILED(swap_chain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0)) ||
        !CreateRenderTarget() || !CreateDepthBuffer(width, height) ||
        !ssaa_.Resize(context_.Get(), width, height, ssaa_enabled_, NeedsHdr(), taa_enabled_) ||
        !ssao_.Resize(context_.Get(), ssaa_.Width(), ssaa_.Height()) ||
        (taa_enabled_ && (!taa_.Resize(context_.Get(), width, height) ||
                          !temporal_geometry_.Resize(context_.Get(), width, height)))) {
        return false;
    }

    viewport_.Width = static_cast<float>(width);
    viewport_.Height = static_cast<float>(height);
    context_->RSSetViewports(1, &viewport_);
    ResetTemporalHistory("resize");
    return true;
}
