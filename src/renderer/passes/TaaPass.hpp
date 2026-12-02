#pragma once
#include <array>
#include <filesystem>
#include <d3d11.h>
#include <DirectXMath.h>
#include <wrl/client.h>

enum class TaaDebugView { 
    Resolved, 
    Velocity,               
    LinearDepth, 
    HistoryRejection 
};

struct TaaSettings {
    float history_weight = .9f;
    float depth_tolerance = .015f; //深度容差
    bool neighborhood_clip = true;
};

// 历史为去抖动、原输出分辨率的线性HDR颜色；不存曝光、GUI或抖动网格。
class TaaPass {
private:
    struct Surface {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    };

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    std::array<Surface, 2> colors_, guides_;
    Surface rejection_;

    //shader
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> resolve_, debug_;
    //缓存
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> raster_;              //光栅化状态
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> no_depth_;          //深度状态
    Microsoft::WRL::ComPtr<ID3D11SamplerState> linear_, point_;         //采样器
       
    //屏幕宽高
    UINT width_ = 0;
    UINT height_ = 0;

    UINT history_read_index_ = 0;

    bool valid_ = false;        //历史有效性
    unsigned frames_ = 0;       //帧计数器
    void Prepare(ID3D11DeviceContext* context);

public:
    bool Initialize(ID3D11Device* device, const std::filesystem::path& shader);
    bool Resize(ID3D11DeviceContext* context, UINT width, UINT height); 

    void Reset() {
        valid_ = false;
        frames_ = 0;
    }

    bool Valid() const {
        return valid_;
    }

    unsigned Frames() const {
        return frames_;
    }


    /**
     * @brief 执行时间抗锯齿（TAA）合成。
     *
     * 使用当前帧颜色、运动矢量和历史帧数据生成新的颜色。
     *
     * @param context D3D11 设备上下文。
     * @param color 当前帧的线性 HDR 颜色。
     * @param motion 当前帧运动矢量。
     * @param guide 当前帧辅助信息。
     * @param jitter_pixels 当前帧以像素为单位的抖动偏移。
     * @param settings TAA 算法参数。
     * @return TAA 合成后的颜色 SRV，资源由 TaaPass 管理。
     */
    ID3D11ShaderResourceView* Resolve(ID3D11DeviceContext* context, ID3D11ShaderResourceView* color,
                                      ID3D11ShaderResourceView* motion, ID3D11ShaderResourceView* guide,
                                      DirectX::XMFLOAT2 jitter_pixels, const TaaSettings& settings);


    void DrawDebug(ID3D11DeviceContext* context, ID3D11RenderTargetView* output,
                   ID3D11ShaderResourceView* motion, ID3D11ShaderResourceView* guide, TaaDebugView view);


};
