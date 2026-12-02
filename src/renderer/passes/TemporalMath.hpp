#pragma once
#include <DirectXMath.h>

namespace TemporalMath {
inline float Halton(unsigned index, unsigned base) {
    float result = 0;
    float weight = 1;

    while (index) {
        weight /= float(base);
        result += weight * float(index % base);
        index /= base;
    }

    return result;
}

// 单位为输出像素，正X向右、正Y向下；历史输出使用不抖动的像素网格。
inline DirectX::XMFLOAT2 Jitter(unsigned frame) {
    const unsigned sample = frame % 8 + 1;
    return {Halton(sample, 2) - .5f, Halton(sample, 3) - .5f};
}

inline DirectX::XMMATRIX JitterProjection(DirectX::FXMMATRIX projection, DirectX::XMFLOAT2 pixels,
                                          unsigned width, unsigned height) {
    DirectX::XMFLOAT4X4 result;
    DirectX::XMStoreFloat4x4(&result, projection);
    result._31 += 2 * pixels.x / float(width);
    result._32 -= 2 * pixels.y / float(height);
    return DirectX::XMLoadFloat4x4(&result);
}

inline DirectX::XMFLOAT2 ClipToUv(DirectX::FXMVECTOR clip) {
    const float w = DirectX::XMVectorGetW(clip);
    return {DirectX::XMVectorGetX(clip) / w * .5f + .5f, -DirectX::XMVectorGetY(clip) / w * .5f + .5f};
}

} // namespace TemporalMath
