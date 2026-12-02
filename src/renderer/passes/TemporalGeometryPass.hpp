#pragma once
#include "renderer/Mesh.hpp"
#include <DirectXMath.h>
#include <filesystem>

struct TemporalCameraMatrices {
    DirectX::XMMATRIX view;
    DirectX::XMMATRIX projection;
    DirectX::XMMATRIX jittered_projection;
    DirectX::XMMATRIX previous_view;
    DirectX::XMMATRIX previous_projection;
};

// 刚体运动专用几何Pass。xy为无抖动UV速度，z为上一帧预期线性深度，w为有效标记。
// Guide为当前观察空间深度和对象身份；独立于SSAO，描边和镂空使用主Pass相同的覆盖规则。
class TemporalGeometryPass {
  public:
    bool Initialize(ID3D11Device* device, const std::filesystem::path& shader);
    bool Resize(ID3D11DeviceContext* context, UINT width, UINT height);
    void Begin(ID3D11DeviceContext* context);
    void Draw(ID3D11DeviceContext* context, const Mesh& mesh, const DirectX::XMMATRIX& world,
              const DirectX::XMMATRIX& previous_world, const TemporalCameraMatrices& camera, float object_id,
              UINT first = 0, UINT count = 0, ID3D11ShaderResourceView* alpha = nullptr,
              ID3D11SamplerState* sampler = nullptr, float cutoff = -1, float outline_width = 0);

    ID3D11ShaderResourceView* Motion() const {
        return motion_view_.Get();
    }

    ID3D11ShaderResourceView* Guide() const {
        return guide_view_.Get();
    }

  private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> motion_, guide_, depth_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> motion_target_, guide_target_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> motion_view_, guide_view_, opaque_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth_target_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> layout_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> solid_, outline_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth_state_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> point_;
    UINT width_ = 0;
    UINT height_ = 0;
};
