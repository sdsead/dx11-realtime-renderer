#include "app/DisplaySettings.hpp"
#include "renderer/D3D11Renderer.hpp"

#include <windows.h>
#include <algorithm>
#include "imgui.h"
#include "imgui_impl_win32.h"
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {

constexpr wchar_t kWindowClass[] = L"DX11RealtimeRendererWindow";

LRESULT CALLBACK WindowProcedure(HWND window, UINT message, WPARAM w_param, LPARAM l_param) {
    // 这里响应窗口事件；绘制不放在消息回调中，而在下面的主循环中持续进行。
    if (message == WM_DPICHANGED) {
        const auto* rect = reinterpret_cast<const RECT*>(l_param);
        SetWindowPos(window, nullptr, rect->left, rect->top, rect->right - rect->left,
                     rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    if (message == WM_GETMINMAXINFO) {
        auto* bounds = reinterpret_cast<MINMAXINFO*>(l_param);
        const auto largest = DisplaySettings::FrameForClient({2560, 1440}, GetDpiForWindow(window));
        bounds->ptMaxTrackSize.x = (std::max)(bounds->ptMaxTrackSize.x, largest.right - largest.left);
        bounds->ptMaxTrackSize.y = (std::max)(bounds->ptMaxTrackSize.y, largest.bottom - largest.top);
        return 0;
    }

    // 将输入交给第三方UI后端，让按钮和滑块能接收鼠标、键盘事件。
    if (ImGui_ImplWin32_WndProcHandler(window, message, w_param, l_param)) {
        return 1;
    }

    if (message == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProc(window, message, w_param, l_param);
}

}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show_command) {
    // Windows图形程序的入口。先确定真实像素尺寸，避免系统DPI缩放把画面放糊。
    if (!DisplaySettings::EnableNativeDpi()) {
        MessageBoxW(nullptr,
                    L"Per-Monitor-V2 DPI awareness is required. Remove any app-specific legacy DPI override.",
                    L"Display configuration", MB_OK | MB_ICONERROR);
        return 1;
    }

    DisplaySettings::Size output;
    try {
        output = DisplaySettings::RequestedSize();
    } catch (const std::invalid_argument&) {
        MessageBoxW(nullptr, L"DX11_RESOLUTION must be 720p, 1080p or 1440p.", L"Display configuration",
                    MB_OK | MB_ICONERROR);
        return 1;
    }

    WNDCLASS window_class{};
    window_class.lpfnWndProc = WindowProcedure;
    window_class.hInstance = instance;
    window_class.lpszClassName = kWindowClass;
    window_class.hCursor = LoadCursor(nullptr, IDC_ARROW);

    if (!RegisterClass(&window_class)) {
        return 1;
    }

    RECT client_area = DisplaySettings::FrameForClient(output, GetDpiForSystem());
    HWND window = CreateWindowEx(0, kWindowClass, L"DX11 Realtime Renderer", WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT, CW_USEDEFAULT, client_area.right - client_area.left,
                                 client_area.bottom - client_area.top, nullptr, nullptr, instance, nullptr);
    if (!window) {
        return 1;
    }

    // CW_USEDEFAULT可能选择DPI与主显示器不同的显示器。
    if (!DisplaySettings::ResizeClient(window, output)) {
        return 1;
    }

    RECT physical_client{};
    GetClientRect(window, &physical_client);

    // 窗口提供显示位置；渲染器再建立DX11设备、资源和场景。
    D3D11Renderer renderer;
    if (!renderer.Initialize(window, physical_client.right - physical_client.left,
                             physical_client.bottom - physical_client.top)) {
        if (renderer.ContentError().empty()) {
            MessageBox(window, L"D3D11 initialization failed. Check debug output.", L"Error",
                       MB_OK | MB_ICONERROR);
        } else {
            MessageBoxA(window, renderer.ContentError().c_str(), "Error", MB_OK | MB_ICONERROR);
        }

        return 1;
    }

    ShowWindow(window, show_command);
    MSG message{};

    while (message.message != WM_QUIT) {
        // 有消息先处理消息；空闲时提交一帧。Render内部会更新动画并显示后缓冲。
        if (PeekMessage(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessage(&message);
        } else {
            renderer.Render();
        }
    }

    return static_cast<int>(message.wParam);
}
