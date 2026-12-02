#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <filesystem>

class StudioBackdrop {
  public:
    bool Initialize(ID3D11Device* device, const std::filesystem::path& shader);
    void Draw(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, UINT width, UINT height);

  private:
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth_;
};
