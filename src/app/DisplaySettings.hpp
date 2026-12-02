#pragma once
#include <windows.h>
#include <stdexcept>
#include <string_view>

namespace DisplaySettings {
// Size表示客户区的实际像素数，不含标题栏/边框，也不是SSAA内部渲染尺寸。
struct Size {
    UINT width;
    UINT height;
};

inline Size Preset(std::wstring_view name) {
    if (name == L"720p" || name == L"720") {
        return {1280, 720};
    }

    if (name == L"1080p" || name == L"1080" || name.empty()) {
        return {1920, 1080};
    }

    if (name == L"1440p" || name == L"1440") {
        return {2560, 1440};
    }

    throw std::invalid_argument("DX11_RESOLUTION must be 720p, 1080p or 1440p");
}

inline Size RequestedSize() {
    wchar_t value[32]{};
    GetEnvironmentVariableW(L"DX11_RESOLUTION", value, 32);
    return Preset(value);
}

inline bool EnableNativeDpi() {
    if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        return true;
    }

    return AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(),
                                        DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != FALSE;
}

inline RECT FrameForClient(Size size, UINT dpi, DWORD style = WS_OVERLAPPEDWINDOW, DWORD extended = 0) {
    // 由所需客户区反推整个窗口大小，不能直接把客户区尺寸当作外框尺寸。
    RECT rect{0, 0, static_cast<LONG>(size.width), static_cast<LONG>(size.height)};
    if (!AdjustWindowRectExForDpi(&rect, style, FALSE, extended, dpi)) {
        throw std::runtime_error("Cannot size native-DPI window");
    }

    return rect;
}

inline bool ResizeClient(HWND window, Size size) {
    auto rect = FrameForClient(size, GetDpiForWindow(window),
                               static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE)),
                               static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)));
    return SetWindowPos(window, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
}
}
