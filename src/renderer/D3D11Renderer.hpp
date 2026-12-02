#pragma once

#include "renderer/Mesh.hpp"
#include "renderer/ShaderManager.hpp"
#include "renderer/EnvironmentLighting.hpp"
#include "scene/SceneTypes.hpp"
#include "renderer/passes/SsaoPass.hpp"
#include "renderer/passes/SsaaPass.hpp"
#include "renderer/passes/TaaPass.hpp"
#include "renderer/passes/TemporalGeometryPass.hpp"
#include "scene/GalleryScene.hpp"
#include "renderer/StudioLighting.hpp"
#include "renderer/passes/StudioBackdrop.hpp"
#include "renderer/SkinnedMesh.hpp"
#include "animation/SpringBoneSystem.hpp"
#include <memory>
#include <cstdint>

#include <windows.h>

#include <vector>

#include <d3d11.h>
#include <DirectXMath.h>
#include <wrl/client.h>

// 主渲染器拥有设备、场景和各Pass，负责调用顺序；具体着色与模拟由各模块实现。
// 阅读入口：Initialize建立资源，Render提交一帧，ShowcaseController负责内容切换。
class D3D11Renderer {
    friend struct TemporalIntegrationValidation;

  public:
    ~D3D11Renderer();
    bool Initialize(HWND window, unsigned int width, unsigned int height);
    void Render();
    bool Resize(unsigned int width, unsigned int height);
    bool Capture(const std::filesystem::path& path);
    const std::string& ContentError() const {
        return content_error_;
    }
    // 预设是同一程序内的一组配置，不是六套独立的渲染器。
    enum class ShowcasePreset {
        CharacterPbr,
        CharacterStudio,
        Portrait,
        Gallery,
        Village,
        Robot,
        TemporalAA,
        Count
    };

    bool ApplyShowcasePreset(ShowcasePreset preset);
    bool LoadCustomModel(const std::filesystem::path& path);

  private:
    bool CreateDeviceAndSwapChain(HWND window, unsigned int width, unsigned int height);
    bool CreateRenderTarget();
    bool CreateDepthBuffer(unsigned int width, unsigned int height);
    bool CreatePipeline();
    bool CreateScene();
    bool CreateLegacyScene();
    struct ContentSelection {
        // 将相互依赖的场景、模型、取景和动画选项一起交给SelectContent处理。
        int scene;
        int gallery;
        bool portrait;
        bool animated;
        std::filesystem::path custom_model;
    };

    ContentSelection CurrentContent() const;
    bool SelectContent(ContentSelection requested);
    bool EnsureGallery();
    void ClearHairState();
    void DrawControls(UINT width, UINT height);
    void DrawSceneTab();
    void DrawLookTab();
    void DrawQualityTab(UINT width, UINT height);
    void DrawCharacterTab();
    void DrawDebugWindow(UINT width, UINT height);
    int showcase_preset_ = 0;
    std::string content_error_;
    std::filesystem::path custom_model_path_;
    void ResetCamera();
    bool IsPortrait() const;
    bool portrait_ = true;
    bool studio_enabled_ = true;
    bool show_gui_ = true;
    float fov_degrees_ = 45.f;
    StudioBackdrop studio_backdrop_;
    bool hair_mode_ = true, physics_enabled_ = true, auto_head_ = true, hair_paused_ = false,
         hair_debug_ = false;
    float head_yaw_degrees_ = 0;
    float head_range_ = 20;
    float current_head_yaw_ = 0;
    double hair_accumulator_ = 0;
    double hair_time_ = 0;
    double fixed_dt_ = 0;
    SpringSettings spring_settings_;
    // Skeleton引用rig_asset_；ClearHairState必须先销毁模拟器/骨架，再替换资源。
    SkinnedAsset rig_asset_;
    std::unique_ptr<Skeleton> skeleton_;
    std::unique_ptr<SpringBoneSystem> spring_;
    SkinnedMesh skinned_mesh_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> skin_vertex_, skin_shadow_, skin_outline_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> skin_layout_;
    bool IsHairActive() const;
    DirectX::XMMATRIX ObjectWorld(const RenderObject& object) const;
    void UpdateHair(double delta);
    void BindObjectVertex(const RenderObject& object, ID3D11VertexShader* regular,
                          ID3D11VertexShader* skinned);
    void DrawObjectRange(const RenderObject& object, UINT first, UINT count);
    struct GpuMaterial {
        DirectX::XMFLOAT4 color{1, 1, 1, 1};
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture;
        float alpha_cutoff = -1.f;
        DirectX::XMFLOAT4 specular{.02f, .02f, .02f, 32.f};
        StudioMaterial studio;
        std::string name;
        MaterialShading shading = MaterialShading::Toon;
        bool follow_scene = true;
        float metallic = 0.f;
        float roughness = .7f;
    };

    struct GpuAsset {
        // 一个模型共享几何缓冲；ranges指定各次DrawIndexed使用哪份材质。
        std::vector<ObjRange> ranges;
        std::vector<GpuMaterial> materials;
    };

    std::vector<GpuAsset> model_materials_;
    ShaderManager shader_manager_;
    GpuMaterial fallback_material_;
    // -1使用逐材质策略，非负值全局覆盖；调试视图还有更高优先级。
    int shading_override_ = 3;
    float exposure_ = 1.f;
    float light_strength_ = 3.5f;
    EnvironmentLighting environment_;
    bool environment_enabled_ = true;
    float environment_strength_ = .4f;
    float reflection_strength_ = .8f;
    float pbr_style_ = 1.f;
    double environment_prepare_ms_ = 0;
    Microsoft::WRL::ComPtr<ID3D11Buffer> pbr_constants_;
    std::array<UINT, static_cast<size_t>(MaterialShading::Count)> material_draws_{};
    MaterialShading ShadingFor(const GpuMaterial& material) const;
    void BindMaterial(const GpuMaterial& material);
    bool NeedsHdr() const;
    int scene_selection_ = 3; // 0：村落，1：机器人，2：自定义OBJ，3：资源展示。
    std::vector<GalleryEntry> gallery_entries_;
    int gallery_selection_ = 0;
    float gallery_subject_height_ = 3;
    bool material_textures_enabled_ = true;
    float highlight_strength_ = 1.f;
    std::size_t scene_triangles_ = 0;
    std::size_t scene_materials_ = 0;
    std::size_t scene_textures_ = 0;
    bool CreateSampler();
    bool CreateEffects();
    Microsoft::WRL::ComPtr<ID3D11Texture2D> shadow_texture_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> shadow_depth_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> shadow_view_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> shadow_sampler_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> shadow_shader_, outline_shader_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> outline_pixel_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> shadow_pixel_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> solid_state_, wire_state_, outline_state_, shadow_state_;
    bool toon_ = true;
    bool outlines_ = true;
    bool shadows_ = true;
    bool wireframe_ = false;
    bool ssao_enabled_ = true;
    bool ssaa_enabled_ = true;
    SsaaPass ssaa_;
    TaaPass taa_;
    TemporalGeometryPass temporal_geometry_;
    TaaSettings taa_settings_;
    bool taa_enabled_ = false, temporal_previous_valid_ = false, temporal_demo_ = false,
         temporal_was_minimized_ = false;
    enum class AAMode { None, SSAA, TAA };
    enum class TemporalMotion { Static, CameraOrbit, RigidCharacter, MovingOccluder };
    unsigned temporal_jitter_ = 0, temporal_resets_ = 0;
    TaaDebugView temporal_debug_ = TaaDebugView::Resolved;
    TemporalMotion temporal_motion_ = TemporalMotion::Static;
    double temporal_time_ = 0;
    float temporal_camera_yaw_ = 0;
    DirectX::XMFLOAT2 temporal_jitter_pixels_{};
    DirectX::XMFLOAT4X4 temporal_previous_view_{}, temporal_previous_projection_{};
    std::vector<DirectX::XMFLOAT4X4> temporal_previous_worlds_;
    std::vector<Transform> temporal_base_transforms_;
    std::uint64_t temporal_signature_ = 0;
    std::string temporal_reset_reason_ = "initial";
    bool SetAAMode(AAMode mode);
    void ResetTemporalHistory(const char* reason);
    bool AddTemporalOccluder();
    void UpdateTemporalDemo(double dt);
    void DrawTemporalGeometry(const DirectX::XMMATRIX& view, const DirectX::XMMATRIX& projection,
                              const DirectX::XMMATRIX& jittered_projection);
    std::uint64_t TemporalSignature() const;
    float ObjectOutlineWidth(const RenderObject& object) const;
    SsaoPass ssao_;
    SsaoSettings ssao_settings_{.15f, .015f, .35f};
    bool effect_keys_[8]{};
    unsigned int debug_view_ = 0;
    float scene_radius_ = 4.0f;
    bool gui_ready_ = false;
    float gui_dpi_scale_ = 0.f;
    void UpdateGuiDpi();
    float outline_width_ = 0.015f;
    float base_color_[3] = {0.62f, 0.42f, 0.22f};
    bool showcase_ = true;
    Microsoft::WRL::ComPtr<ID3D11Query> gpu_disjoint_, gpu_start_, gpu_end_;
    bool gpu_pending_ = false;
    double gpu_ms_ = 0;
    // 查询未完成时跳过测量，不Flush、不等待GPU；样本保留实际提交帧号。
    struct ProfileSample {
        unsigned frame = 0;
        double gpu = 0;
        double cpu_submit = 0;
        double present = 0;
        std::array<double, 9> passes{};
    };

    std::array<Microsoft::WRL::ComPtr<ID3D11Query>, 8> pass_timestamps_;
    ProfileSample pending_profile_, latest_profile_;
    std::vector<ProfileSample> profile_samples_;
    bool benchmark_enabled_ = false;
    unsigned benchmark_frames_ = 1200, benchmark_warmup_ = 180;
    unsigned present_interval_ = 1;
    void ProfileMark(unsigned boundary, bool measure) {
        if (measure) {
            context_->End(pass_timestamps_[boundary].Get());
        }
    }

    unsigned int frames_ = 0;
    char adapter_name_[256]{};
    DirectX::XMFLOAT3 light_direction_{7, -12, 8};
    void UpdateCamera(float delta_time);

    HWND window_ = nullptr;
    // Device创建GPU资源，Context绑定状态/提交命令，SwapChain负责向窗口呈现。
    // ComPtr自动管理DX11接口引用，通常无需手动Release。
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swap_chain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> render_target_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> depth_texture_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth_view_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex_shader_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> input_layout_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constant_buffer_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> texture_view_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    std::vector<Mesh> meshes_;
    std::vector<RenderObject> render_objects_;
    D3D11_VIEWPORT viewport_{};
    DirectX::XMFLOAT3 camera_target_{0.0f, 0.0f, 0.0f};
    float camera_distance_ = 6.0f;
    float camera_yaw_ = 0.0f;
    float camera_pitch_ = -0.25f;
    POINT last_mouse_position_{};
    bool rotating_camera_ = false;
    bool show_uv_debug_texture_ = false;
    bool uv_debug_key_down_ = false;
    ULONGLONG previous_frame_time_ms_ = 0;
};
