#pragma once

#include <d3d11.h>
#include <filesystem>
#include <wrl/client.h>

// 2×宽高的线性场景缓冲 + 四样本精确平均。窗口后缓冲仍为原尺寸。
// Resize后，调用方使用Target/Depth/Width/Height绘制整个场景，再Resolve；
// GUI必须在Resolve之后绘制。PBR即使关闭SSAA也分配原尺寸HDR缓冲。
class SsaaPass {
  public:
    bool Initialize(ID3D11Device* device, const std::filesystem::path& shader);
    bool Resize(ID3D11DeviceContext* context, UINT width, UINT height, bool enabled, bool hdr = false,
                bool offscreen = false);
    void Resolve(ID3D11DeviceContext* context, ID3D11RenderTargetView* output, float exposure = 1.f,
                 ID3D11ShaderResourceView* input = nullptr);
    ID3D11RenderTargetView* Target() const {
        return target_.Get();
    }

    ID3D11DepthStencilView* Depth() const {
        return depth_.Get();
    }

    UINT Width() const {
        return width_;
    }

    UINT Height() const {
        return height_;
    }

    ID3D11ShaderResourceView* Color() const {
        return view_.Get();
    }

    bool Hdr() const {
        return hdr_;
    }

    void SetHdrOutput(bool enabled) {
        hdr_ = enabled;
    }

  private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> color_, depth_texture_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> no_depth_;
    UINT output_width_ = 0;
    UINT output_height_ = 0;
    UINT width_ = 0;
    UINT height_ = 0;
    bool enabled_ = false;
    bool hdr_ = false;
    Microsoft::WRL::ComPtr<ID3D11Buffer> output_constants_;
};
