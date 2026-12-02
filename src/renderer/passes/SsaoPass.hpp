#pragma once
#include "renderer/Mesh.hpp"
#include "renderer/SkinnedMesh.hpp"
#include <DirectXMath.h>
#include <filesystem>

struct SsaoSettings {
    // radius/bias是视空间长度；strength是主着色中环境项的遮蔽混合强度。
    float radius = 0.35f;
    float bias = 0.015f;
    float strength = 0.8f;
};

// 独立的相机深度/法线、半分辨率 AO 和保边降噪模块。
// Geometry 必须先完成，再 Evaluate；随后主着色只读取 Visibility。
class SsaoPass {
  public:
    bool Initialize(ID3D11Device* device, const std::filesystem::path& shader);
    bool Resize(ID3D11DeviceContext* context, UINT width, UINT height);
    void BeginGeometry(ID3D11DeviceContext* context);
    void DrawGeometry(ID3D11DeviceContext* context, const Mesh& mesh, const DirectX::XMMATRIX& world,
                      const DirectX::XMMATRIX& view, const DirectX::XMMATRIX& projection,
                      UINT first_index = 0, UINT index_count = 0,
                      ID3D11ShaderResourceView* alpha_texture = nullptr,
                      ID3D11SamplerState* alpha_sampler = nullptr, float alpha_cutoff = -1.0f);
    void Evaluate(ID3D11DeviceContext* context, const DirectX::XMMATRIX& projection,
                  const SsaoSettings& settings);
    void DrawSkinnedGeometry(ID3D11DeviceContext* context, const SkinnedMesh& mesh,
                             const DirectX::XMMATRIX& world, const DirectX::XMMATRIX& view,
                             const DirectX::XMMATRIX& projection, UINT first_index, UINT index_count,
                             ID3D11ShaderResourceView* alpha_texture, ID3D11SamplerState* alpha_sampler,
                             float alpha_cutoff);
    void BindForLighting(ID3D11DeviceContext* context, bool enabled, const SsaoSettings& settings);
    void DrawDebug(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, const SsaoSettings& settings,
                   bool enabled);
    UINT Width() const {
        return width_;
    }

    UINT Height() const {
        return height_;
    }

  private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> geometry_texture_, depth_texture_, raw_texture_,
        filtered_texture_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> geometry_target_, raw_target_, filtered_target_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth_target_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> geometry_view_, raw_view_, filtered_view_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> opaque_alpha_view_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> geometry_vs_, fullscreen_vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> geometry_ps_, ao_ps_, blur_ps_, debug_ps_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> geometry_layout_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> skinned_layout_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> skinned_vs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> geometry_constants_, evaluation_constants_, lighting_constants_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> point_sampler_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_state_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> geometry_depth_, no_depth_;
    UINT width_ = 0;
    UINT height_ = 0;
    UINT ao_width_ = 0;
    UINT ao_height_ = 0;
    void Fullscreen(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, ID3D11PixelShader* shader,
                    UINT width, UINT height);
    void PrepareGeometry(ID3D11DeviceContext* context, const DirectX::XMMATRIX& world,
                         const DirectX::XMMATRIX& view, const DirectX::XMMATRIX& projection,
                         ID3D11ShaderResourceView* alpha_texture, ID3D11SamplerState* alpha_sampler,
                         float alpha_cutoff);
};
