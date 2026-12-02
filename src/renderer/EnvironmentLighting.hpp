#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <filesystem>

// 启动时预积分程序化摄影棚；每帧只绑定三张纹理，不执行卷积。
// 辐照度存E/pi，预过滤反射按感知粗糙度分mip，LUT存split-sum的A/B。
class EnvironmentLighting {
  public:
    bool Initialize(ID3D11Device* device, ID3D11DeviceContext* context, const std::filesystem::path& shader);
    void Bind(ID3D11DeviceContext* context) const;
    static constexpr unsigned ReflectionMips = 8;

  private:
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> irradiance_, reflection_, brdf_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
};
