#pragma once
#include <array>
#include <d3d11.h>
#include <filesystem>
#include <string>
#include <wrl/client.h>

enum class MaterialShading { Toon, BlinnPhong, Studio, Pbr, Debug, Count };
// 枚举顺序同时对应.cpp中的文件名/名称表；新增策略时需要一起注册。

// 由渲染器持有，GPU资源随对应设备管理；不是全局单例。
class ShaderManager {
  public:
    // 初始化编译全部材质PS，运行时Bind只切换现有GPU对象，不读取/重编源文件。
    bool Initialize(ID3D11Device* device, const std::filesystem::path& directory, std::string& error);
    void Bind(ID3D11DeviceContext* context, MaterialShading strategy) const;
    static const char* Name(MaterialShading strategy);

  private:
    std::array<Microsoft::WRL::ComPtr<ID3D11PixelShader>, static_cast<size_t>(MaterialShading::Count)>
        pixels_;
};
