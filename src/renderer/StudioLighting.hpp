#pragma once
#include <DirectXMath.h>
#include <string>

struct StudioMaterial {
    DirectX::XMFLOAT4 shade{.64f, .69f, .82f, 1};
    DirectX::XMFLOAT4 light{1.f, .96f, .91f, .78f};
    DirectX::XMFLOAT4 params{.24f, .16f, .12f, .025f}; // 明暗阈值、过渡柔和度、补光强度、边缘光强度。
};
