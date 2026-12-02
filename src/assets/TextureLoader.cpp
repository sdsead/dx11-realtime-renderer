#include "assets/TextureLoader.hpp"

#include <windows.h>
#include <wincodec.h>

#include <cstdint>
#include <limits>
#include <vector>

namespace {

class ComApartment {
    // WIC基于Windows COM；本作用域仅配对释放自己成功取得的初始化引用。
  public:
    ComApartment() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {
    }

    ~ComApartment() {
        if (SUCCEEDED(result_)) {
            CoUninitialize();
        }
    }

    bool IsAvailable() const {
        return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE;
    }

  private:
    HRESULT result_;
};

bool Fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

} // 命名空间结束

bool LoadWicTexture(ID3D11Device* device, const std::filesystem::path& path,
                    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>& texture_view, std::string& error) {
    // 流程：WIC解码文件 -> 统一RGBA8 -> 上传GPU纹理 -> 建立供Shader采样的SRV。
    if (!device) {
        return Fail(error, "WIC texture load failed: device is null");
    }

    ComApartment apartment;
    if (!apartment.IsAvailable()) {
        return Fail(error, "WIC texture load failed: COM initialization failed");
    }

    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.GetAddressOf())))) {
        return Fail(error, "WIC texture load failed: cannot create WIC factory");
    }

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf()))) {
        return Fail(error, "WIC texture load failed: cannot decode " + path.string());
    }

    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) {
        return Fail(error, "WIC texture load failed: image has no first frame");
    }

    UINT width = 0;
    UINT height = 0;

    if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0) {
        return Fail(error, "WIC texture load failed: invalid image dimensions");
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(converter.GetAddressOf())) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return Fail(error, "WIC texture load failed: cannot convert image to RGBA8");
    }

    constexpr UINT bytes_per_pixel = 4;
    if (width > (std::numeric_limits<UINT>::max)() / bytes_per_pixel) {
        return Fail(error, "WIC texture load failed: image row is too large");
    }

    const UINT row_pitch = width * bytes_per_pixel;
    const std::uint64_t image_size = static_cast<std::uint64_t>(row_pitch) * height;

    if (image_size > (std::numeric_limits<UINT>::max)()) {
        return Fail(error, "WIC texture load failed: image is too large");
    }

    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(image_size));
    if (FAILED(converter->CopyPixels(nullptr, row_pitch, static_cast<UINT>(image_size), pixels.data()))) {
        return Fail(error, "WIC texture load failed: cannot copy image pixels");
    }

    D3D11_TEXTURE2D_DESC texture_description{};
    texture_description.Width = width;
    texture_description.Height = height;
    texture_description.MipLevels = 0;
    texture_description.ArraySize = 1;
    // 这里加载的是颜色贴图：采样时硬件将sRGB解码为线性值供光照运算。
    // 法线、粗糙度等数据贴图不应直接套用这一sRGB格式。
    texture_description.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    texture_description.SampleDesc.Count = 1;
    texture_description.Usage = D3D11_USAGE_DEFAULT;
    texture_description.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    texture_description.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&texture_description, nullptr, texture.GetAddressOf())) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), nullptr,
                                                texture_view.ReleaseAndGetAddressOf()))) {
        return Fail(error, "WIC texture load failed: cannot create D3D11 texture");
    }

    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(context.GetAddressOf());
    context->UpdateSubresource(texture.Get(), 0, nullptr, pixels.data(), row_pitch, 0);
    // 自动生成逐级缩小的贴图，供远处/斜视采样过滤，减少纹理闪烁与锯齿。
    context->GenerateMips(texture_view.Get());

    error.clear();
    return true;
}
