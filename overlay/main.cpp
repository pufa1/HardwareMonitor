#include "OverlayClient.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <string>
#include <thread>

#include <d2d1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

class OverlayWindow {
public:
    bool Initialize() {
        if (!reader_.IsReady()) return false;

        WNDCLASSW windowClass{};
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpfnWndProc = &OverlayWindow::WndProc;
        windowClass.lpszClassName = L"HardwareMonitor.D3D11Overlay";
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        RegisterClassW(&windowClass);
        const int width = GetSystemMetrics(SM_CXSCREEN);
        const int height = GetSystemMetrics(SM_CYSCREEN);
        window_ = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            windowClass.lpszClassName, L"Hardware Monitor Overlay", WS_POPUP,
            0, 0, width, height, nullptr, nullptr, windowClass.hInstance, this);
        if (!window_) return false;
        SetLayeredWindowAttributes(window_, 0, 255, LWA_ALPHA);
        RegisterHotKey(window_, 9, MOD_CONTROL | MOD_SHIFT, 'O');
        if (!CreateDeviceResources()) return false;
        ShowWindow(window_, SW_SHOWNOACTIVATE);
        return true;
    }

    int Run() {
        MSG message{};
        while (running_) {
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) running_ = false;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (visible_) Render();
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        UnregisterHotKey(window_, 9);
        DestroyWindow(window_);
        return 0;
    }

private:
    static LRESULT CALLBACK WndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<OverlayWindow*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            self = static_cast<OverlayWindow*>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(window, message, wParam, lParam);
        if (message == WM_HOTKEY && wParam == 9) {
            self->visible_ = !self->visible_;
            ShowWindow(self->window_, self->visible_ ? SW_SHOWNOACTIVATE : SW_HIDE);
            return 0;
        }
        if (message == WM_NCHITTEST) return HTTRANSPARENT;
        if (message == WM_DESTROY) {
            self->running_ = false;
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    bool CreateDeviceResources() {
        D3D_FEATURE_LEVEL level{};
        const D3D_FEATURE_LEVEL levels[] = {
            D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                     levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                     &d3dDevice_, &level, &d3dContext_))) {
            return false;
        }
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                     d2dFactory_.ReleaseAndGetAddressOf()))) {
            return false;
        }
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(writeFactory_.ReleaseAndGetAddressOf())))) {
            return false;
        }
        RECT client{};
        GetClientRect(window_, &client);
        const auto properties = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              D2D1_ALPHA_MODE_PREMULTIPLIED));
        const auto size = D2D1::SizeU(
            static_cast<UINT>(client.right), static_cast<UINT>(client.bottom));
        if (FAILED(d2dFactory_->CreateHwndRenderTarget(
            properties, D2D1::HwndRenderTargetProperties(window_, size),
            &renderTarget_))) {
            return false;
        }
        renderTarget_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &whiteBrush_);
        renderTarget_->CreateSolidColorBrush(D2D1::ColorF(0.1f, 0.1f, 0.12f, 0.82f), &panelBrush_);
        renderTarget_->CreateSolidColorBrush(D2D1::ColorF(0.2f, 0.7f, 1.0f), &barBrush_);
        return SUCCEEDED(writeFactory_->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 16.0f, L"", &textFormat_));
    }

    void Render() {
        hardware_monitor::OverlaySnapshot snapshot{};
        if (!reader_.Read(snapshot) || !renderTarget_) return;
        std::wostringstream text;
        text << std::fixed << std::setprecision(1)
             << L"FPS " << snapshot.framesPerSecond
             << L"  1% " << snapshot.onePercentLowFps
             << L"  Frame " << snapshot.frameTimeMilliseconds << L" ms\n"
             << L"CPU " << snapshot.cpuPercent << L"%  GPU " << snapshot.gpuPercent
             << L"%  Temp " << snapshot.packageTemperatureCelsius << L" C\n"
             << L"RT " << snapshot.rapidTriggerTenthsMm / 10.0 << L" mm  LOD "
             << static_cast<unsigned>(snapshot.lodLevel);
        const std::wstring renderedText = text.str();
        const D2D1_RECT_F panel = D2D1::RectF(20.0f, 20.0f, 360.0f, 130.0f);
        renderTarget_->BeginDraw();
        renderTarget_->Clear(D2D1::ColorF(0, 0.0f));
        renderTarget_->FillRectangle(panel, panelBrush_.Get());
        renderTarget_->DrawText(renderedText.c_str(), static_cast<UINT32>(renderedText.size()),
                                 textFormat_.Get(), D2D1::RectF(32.0f, 30.0f, 350.0f, 115.0f),
                                 whiteBrush_.Get());
        const float fpsRatio = static_cast<float>(
            std::clamp(snapshot.framesPerSecond / 240.0, 0.0, 1.0));
        renderTarget_->FillRectangle(D2D1::RectF(32.0f, 118.0f, 32.0f + 310.0f * fpsRatio, 124.0f),
                                     barBrush_.Get());
        if (renderTarget_->EndDraw() == D2DERR_RECREATE_TARGET) {
            renderTarget_.Reset();
            CreateDeviceResources();
        }
    }

    hardware_monitor::OverlaySharedMemoryReader reader_;
    HWND window_ = nullptr;
    bool running_ = true;
    bool visible_ = true;
    ComPtr<ID3D11Device> d3dDevice_;
    ComPtr<ID3D11DeviceContext> d3dContext_;
    ComPtr<ID2D1Factory> d2dFactory_;
    ComPtr<ID2D1HwndRenderTarget> renderTarget_;
    ComPtr<ID2D1SolidColorBrush> whiteBrush_;
    ComPtr<ID2D1SolidColorBrush> panelBrush_;
    ComPtr<ID2D1SolidColorBrush> barBrush_;
    ComPtr<IDWriteFactory> writeFactory_;
    ComPtr<IDWriteTextFormat> textFormat_;
};

} // namespace

int main() {
    OverlayWindow overlay;
    return overlay.Initialize() ? overlay.Run() : 1;
}
