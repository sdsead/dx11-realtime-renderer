#pragma once

#include <cstddef>

#include <DirectXMath.h>

struct Transform {
    DirectX::XMFLOAT3 position{0.0f, 0.0f, 0.0f};
    DirectX::XMFLOAT3 rotation{0.0f, 0.0f, 0.0f};
    DirectX::XMFLOAT3 scale{1.0f, 1.0f, 1.0f};

    DirectX::XMMATRIX WorldMatrix() const {
        // 本项目CPU使用行向量：p * S * R * T，即先缩放、再旋转、最后平移。
        // rotation为弧度；上传给HLSL时的矩阵存储转置由渲染器处理。
        return DirectX::XMMatrixScaling(scale.x, scale.y, scale.z) *
               DirectX::XMMatrixRotationRollPitchYaw(rotation.x, rotation.y, rotation.z) *
               DirectX::XMMatrixTranslation(position.x, position.y, position.z);
    }
};

struct RenderObject {
    // 场景中的一个摆放实例：索引引用共享网格，变换和颜色属于该实例。
    std::size_t mesh_index = 0;
    Transform transform;
    DirectX::XMFLOAT4 color{0.62f, 0.42f, 0.22f, 1};
    bool draw_outline = true;
};
