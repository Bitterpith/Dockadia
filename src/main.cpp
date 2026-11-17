#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>

#include "dxgi_glass.hpp"
#include "frost.hpp"

#include <algorithm>
#include <string_view>

namespace {
constexpr auto WindowClass = L"DockadiaPreview";
constexpr auto DxgiWindowClass = L"DockadiaDxgiOverlay";
constexpr auto RefreshMessage = WM_APP + 1;
constexpr auto TrayMessage = WM_APP + 2;
constexpr auto StyleMessage = WM_APP + 3;
constexpr auto DxgiResultMessage = WM_APP + 4;
constexpr auto DxgiFramesMessage = WM_APP + 5;
constexpr UINT_PTR RefreshTimer = 1;
constexpr UINT ExitCommand = 1;
constexpr UINT FrostedCommand = 2;
constexpr UINT LiquidCommand = 3;
constexpr UINT DxgiCommand = 4;
constexpr UINT DxgiGeometryIntervalMs = 250;
constexpr UINT IdleIntervalMs = 900;
constexpr UINT GdiMotionIntervalMs = 33;
constexpr UINT GdiSettlingIntervalMs = 100;
constexpr UINT GdiIdleProbeMs = 250;
constexpr ULONGLONG GdiMotionHoldMs = 250;
constexpr ULONGLONG GdiSettlingHoldMs = 700;
constexpr ULONGLONG FrameIdleReleaseMs = 3500;

enum class PreviewMode : UINT { Frosted = FrostedCommand, Liquid = LiquidCommand, Dxgi = DxgiCommand };

class Bitmap {
public:
    ~Bitmap() { Release(); }

    bool Resize(HDC compatible, int width, int height) {
        if (dc_ && width_ == width && height_ == height) {
            return true;
        }
        Release();
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        dc_ = CreateCompatibleDC(compatible);
        if (!dc_) {
            return false;
        }
        bitmap_ = CreateDIBSection(compatible, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap_) {
            Release();
            return false;
        }
        original_ = SelectObject(dc_, bitmap_);
        if (!original_ || original_ == HGDI_ERROR) {
            original_ = nullptr;
            Release();
            return false;
        }
        pixels_ = static_cast<std::uint32_t*>(bits);
        width_ = width;
        height_ = height;
        return true;
    }

    HDC Dc() const { return dc_; }
    std::span<std::uint32_t> Pixels() const {
        return {pixels_, static_cast<std::size_t>(width_) * height_};
    }

    void Release() {
        if (original_) {
            SelectObject(dc_, original_);
        }
        if (bitmap_) {
            DeleteObject(bitmap_);
        }
        if (dc_) {
            DeleteDC(dc_);
        }
        original_ = nullptr;
        bitmap_ = nullptr;
        dc_ = nullptr;
        pixels_ = nullptr;
        width_ = 0;
        height_ = 0;
    }

private:
    HDC dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ original_{};
    std::uint32_t* pixels_{};
    int width_ = 0;
    int height_ = 0;
};

bool UsesLightTaskbar() {
    DWORD light = 1;
    DWORD size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light != 0;
}

bool ScreenIsCovered(const RECT& screen) {
    const HWND foreground = GetForegroundWindow();
    RECT bounds{};
    if (!foreground || IsIconic(foreground) ||
        FAILED(DwmGetWindowAttribute(foreground, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)))) {
        return false;
    }
    const auto style = GetWindowLongPtrW(foreground, GWL_STYLE);
    return (!IsZoomed(foreground) || !(style & WS_CAPTION)) &&
           bounds.left <= screen.left + 2 && bounds.top <= screen.top + 2 &&
           bounds.right >= screen.right - 2 && bounds.bottom >= screen.bottom - 2;
}

bool FindBottomTaskbar(HWND& taskbar, RECT& bounds, RECT& screen) {
    taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    RECT window{};
    if (!taskbar || !IsWindowVisible(taskbar) || !GetWindowRect(taskbar, &window)) {
        return false;
    }
    const auto monitor = MonitorFromWindow(taskbar, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info) || !IntersectRect(&bounds, &window, &info.rcMonitor)) {
        return false;
    }
    screen = info.rcMonitor;
    const int height = bounds.bottom - bounds.top;
    return bounds.bottom == screen.bottom && bounds.left == screen.left && bounds.right == screen.right &&
           height >= 16 && height * 2 >= window.bottom - window.top && bounds.top > screen.top;
}

class Preview {
public:
    explicit Preview(PreviewMode mode) : mode_(mode) {}

    void Start(HWND layer) {
        layer_ = layer;
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        AddTrayIcon();
        SetInterval(GdiIdleProbeMs);
    }

    void Refresh(bool immediate = false) {
        HWND taskbar{};
        RECT bounds{}, screen{};
        if (!FindBottomTaskbar(taskbar, bounds, screen) || ScreenIsCovered(screen)) {
            StopDxgi();
            frame_.Release();
            if (IsWindowVisible(layer_)) {
                ShowWindow(layer_, SW_HIDE);
                material_.Reset();
            }
            SetInterval(IdleIntervalMs);
            return;
        }

        const bool moved = !EqualRect(&bounds, &lastBounds_);
        const int width = bounds.right - bounds.left;
        const int height = bounds.bottom - bounds.top;
        const int sourceBottom = bounds.top - 2;
        const bool frosted = mode_ == PreviewMode::Frosted;
        const int sourceDepth = frosted ? std::max(8, height / 4) : height;
        const int sourceTop = std::max(static_cast<int>(screen.top), sourceBottom - sourceDepth);
        const int sourceHeight = sourceBottom - sourceTop;
        if (mode_ == PreviewMode::Dxgi) {
            const RECT source{bounds.left, sourceTop, bounds.right, sourceBottom};
            RefreshDxgi(taskbar, bounds, source, immediate);
            return;
        }
        const int sampleWidth = std::clamp((width + 7) / 8, 1, 1024);
        const int sampleHeight = std::clamp((sourceHeight + 7) / 8, frosted ? 1 : 4, 28);
        const auto screenDc = GetDC(nullptr);
        if (!screenDc) {
            return;
        }
        bool changed = false;
        if (sourceHeight > 0 && sample_.Resize(screenDc, sampleWidth, sampleHeight)) {
            SetStretchBltMode(sample_.Dc(), HALFTONE);
            SetBrushOrgEx(sample_.Dc(), 0, 0, nullptr);
            if (StretchBlt(sample_.Dc(), 0, 0, sampleWidth, sampleHeight, screenDc, bounds.left, sourceTop,
                           width, sourceHeight, SRCCOPY)) {
                GdiFlush();
                const bool light = UsesLightTaskbar();
                const auto material = frosted ? GlassStyle::Frosted : GlassStyle::Liquid;
                changed = material_.Update(sample_.Pixels(), sampleWidth, sampleHeight, light, material);
                if (changed || moved || needsPaint_) {
                    needsPaint_ = !Present(screenDc, bounds, width, height, light);
                    if (!needsPaint_) {
                        lastBounds_ = bounds;
                        lastFrameTime_ = GetTickCount64();
                    }
                }
            }
        }
        ReleaseDC(nullptr, screenDc);
        // Windows retains the last submitted layered-window image after we release the source bitmap.
        if (frame_.Dc() && !needsPaint_ && GetTickCount64() - lastFrameTime_ >= FrameIdleReleaseMs) {
            frame_.Release();
        }
        if (!needsPaint_ && (!IsWindowVisible(layer_) || taskbar != lastTaskbar_ || moved || immediate)) {
            if (SetWindowPos(layer_, taskbar, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
                lastTaskbar_ = taskbar;
            }
        }

        UpdateInterval(changed || immediate || moved);
    }

    void AddTrayIcon() const {
        auto icon = TrayIcon();
        icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        icon.uCallbackMessage = TrayMessage;
        icon.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wcscpy_s(icon.szTip, L"Dockadia");
        Shell_NotifyIconW(NIM_ADD, &icon);
    }

    void SetMode(PreviewMode mode) {
        if (mode_ != mode) {
            StopDxgi();
            mode_ = mode;
            needsPaint_ = true;
            Refresh(true);
        }
    }

    void DxgiResult(WPARAM generation, HRESULT status) {
        if (!dxgiRunning_ || generation != dxgiGeneration_) {
            return;
        }
        if (FAILED(status)) {
            // Losing access to an output is expected during display reconfiguration.
            if (status == DXGI_ERROR_ACCESS_LOST) {
                StopDxgi();
                return;
            }
            UseGdiFallback(status);
            return;
        }
        dxgiReady_ = true;
        Refresh();
    }

    unsigned DxgiFrames() const { return dxgi_.FramesPresented(); }

    void ShowTrayMenu() {
        const auto menu = CreatePopupMenu();
        if (!menu) {
            return;
        }
        AppendMenuW(menu, MF_STRING, FrostedCommand, L"毛玻璃");
        AppendMenuW(menu, MF_STRING, LiquidCommand, L"液态玻璃");
        AppendMenuW(menu, MF_STRING, DxgiCommand, L"液态玻璃 · DXGI 实验");
        CheckMenuRadioItem(menu, FrostedCommand, DxgiCommand, static_cast<UINT>(mode_), MF_BYCOMMAND);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, ExitCommand, L"退出预览");
        POINT cursor{};
        GetCursorPos(&cursor);
        SetForegroundWindow(layer_);
        const auto command = TrackPopupMenu(menu, TPM_BOTTOMALIGN | TPM_RETURNCMD | TPM_NONOTIFY,
                                             cursor.x, cursor.y, 0, layer_, nullptr);
        DestroyMenu(menu);
        switch (command) {
        case FrostedCommand:
            SetMode(PreviewMode::Frosted);
            break;
        case LiquidCommand:
            SetMode(PreviewMode::Liquid);
            break;
        case DxgiCommand:
            SetMode(PreviewMode::Dxgi);
            break;
        case ExitCommand:
            PostMessageW(layer_, WM_CLOSE, 0, 0);
            break;
        }
    }

    void Stop() {
        StopDxgi();
        if (dxgiWindow_) {
            DestroyWindow(dxgiWindow_);
        }
        auto icon = TrayIcon();
        Shell_NotifyIconW(NIM_DELETE, &icon);
        KillTimer(layer_, RefreshTimer);
    }

    bool IsTaskbarCreated(UINT message) const { return taskbarCreated_ != 0 && message == taskbarCreated_; }

private:
    void RefreshDxgi(HWND taskbar, const RECT& bounds, const RECT& source, bool immediate) {
        const auto monitor = MonitorFromWindow(taskbar, MONITOR_DEFAULTTONEAREST);
        const bool light = UsesLightTaskbar();
        const bool positionChanged = !EqualRect(&bounds, &dxgiBounds_);
        if (!dxgiRunning_ || positionChanged || light != dxgiLight_ || taskbar != dxgiTaskbar_) {
            StopDxgi();
            if (!dxgiWindow_) {
                dxgiWindow_ = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT |
                                                 WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                             DxgiWindowClass, L"Dockadia DXGI", WS_POPUP,
                                             0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            }
            if (!dxgiWindow_) {
                UseGdiFallback(HRESULT_FROM_WIN32(GetLastError()));
                return;
            }
            const SIZE size{bounds.right - bounds.left, bounds.bottom - bounds.top};
            if (!SetWindowPos(dxgiWindow_, taskbar, bounds.left, bounds.top, size.cx, size.cy,
                              SWP_NOACTIVATE | SWP_HIDEWINDOW)) {
                UseGdiFallback(HRESULT_FROM_WIN32(GetLastError()));
                return;
            }
            dxgiBounds_ = bounds;
            dxgiTaskbar_ = taskbar;
            dxgiLight_ = light;
            dxgiRunning_ = true;
            dxgi_.Start({layer_, dxgiWindow_, monitor, source, size, light, DxgiResultMessage, ++dxgiGeneration_});
        }
        if (dxgiReady_ && (immediate || !IsWindowVisible(dxgiWindow_))) {
            if (!SetWindowPos(dxgiWindow_, taskbar, 0, 0, 0, 0,
                              SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW)) {
                UseGdiFallback(HRESULT_FROM_WIN32(GetLastError()));
                return;
            }
            ShowWindow(layer_, SW_HIDE);
            frame_.Release();
        }
        // Only check shell geometry on this timer. Desktop frames arrive via DXGI.
        SetInterval(DxgiGeometryIntervalMs);
    }

    void StopDxgi() {
        if (dxgiRunning_) {
            dxgiRunning_ = false;
            dxgiReady_ = false;
            ShowWindow(dxgiWindow_, SW_HIDE);
            dxgi_.Stop();
        }
    }

    void UseGdiFallback(HRESULT status) {
        wchar_t message[96]{};
        swprintf_s(message, L"Dockadia DXGI fallback (HRESULT 0x%08lX)\n", static_cast<unsigned long>(status));
        OutputDebugStringW(message);
        SetMode(PreviewMode::Liquid);
    }

    bool Present(HDC screen, const RECT& bounds, int width, int height, bool light) {
        if (!frame_.Resize(screen, width, height)) {
            return false;
        }
        material_.Paint(frame_.Pixels(), width, height, light);
        POINT position{bounds.left, bounds.top};
        POINT origin{};
        SIZE size{width, height};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        return UpdateLayeredWindow(layer_, nullptr, &position, &size, frame_.Dc(), &origin, 0, &blend, ULW_ALPHA);
    }

    NOTIFYICONDATAW TrayIcon() const {
        NOTIFYICONDATAW icon{};
        icon.cbSize = sizeof(icon);
        icon.hWnd = layer_;
        icon.uID = 1;
        return icon;
    }

    void UpdateInterval(bool activity) {
        // Hold the faster cadence between nearby changes so a brief pause does not stutter.
        const auto now = GetTickCount64();
        if (activity) {
            lastGdiActivity_ = now;
        }
        const auto quietFor = now - lastGdiActivity_;
        if (quietFor < GdiMotionHoldMs) {
            SetInterval(GdiMotionIntervalMs);
        } else if (quietFor < GdiSettlingHoldMs) {
            SetInterval(GdiSettlingIntervalMs);
        } else {
            SetInterval(GdiIdleProbeMs);
        }
    }

    void SetInterval(UINT interval) {
        if (interval_ != interval && SetTimer(layer_, RefreshTimer, interval, nullptr)) {
            interval_ = interval;
        }
    }

    HWND layer_{};
    HWND lastTaskbar_{};
    UINT taskbarCreated_{};
    UINT interval_{};
    ULONGLONG lastGdiActivity_ = 0;
    ULONGLONG lastFrameTime_ = 0;
    bool needsPaint_ = true;
    RECT lastBounds_{};
    Bitmap sample_;
    Bitmap frame_;
    GlassMaterial material_;
    PreviewMode mode_;
    DxgiGlass dxgi_;
    HWND dxgiWindow_{};
    HWND dxgiTaskbar_{};
    RECT dxgiBounds_{};
    WPARAM dxgiGeneration_{};
    bool dxgiRunning_{};
    bool dxgiReady_{};
    bool dxgiLight_{};
};

HWND refreshTarget{};

void CALLBACK ForegroundChanged(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    PostMessageW(refreshTarget, RefreshMessage, 0, 0);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto preview = reinterpret_cast<Preview*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!preview) {
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    if (preview->IsTaskbarCreated(message)) {
        preview->AddTrayIcon();
        preview->Refresh(true);
        return 0;
    }
    switch (message) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_TIMER:
        preview->Refresh();
        return 0;
    case RefreshMessage:
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        preview->Refresh(true);
        return 0;
    case StyleMessage:
        if (wparam >= FrostedCommand && wparam <= DxgiCommand) {
            preview->SetMode(static_cast<PreviewMode>(wparam));
        }
        return 0;
    case DxgiResultMessage:
        preview->DxgiResult(wparam, static_cast<HRESULT>(lparam));
        return 0;
    case DxgiFramesMessage:
        return preview->DxgiFrames();
    case TrayMessage:
        if (lparam == WM_RBUTTONUP || lparam == WM_LBUTTONUP) {
            preview->ShowTrayMenu();
        }
        return 0;
    case WM_DESTROY:
        preview->Stop();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
}

LRESULT CALLBACK DxgiWindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    if (message == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command, int) {
    const std::wstring_view option(command);
    if (option == L"--stop") {
        if (const auto running = FindWindowW(WindowClass, nullptr)) {
            PostMessageW(running, WM_CLOSE, 0, 0);
        }
        return 0;
    }
    const auto mode = option == L"--dxgi" ? PreviewMode::Dxgi :
                      option == L"--liquid" ? PreviewMode::Liquid : PreviewMode::Frosted;
    const auto singleInstance = CreateMutexW(nullptr, FALSE, L"Local\\DockadiaPreview");
    if (!singleInstance || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (singleInstance) {
            if (option == L"--dxgi" || option == L"--liquid" || option == L"--frosted") {
                if (const auto running = FindWindowW(WindowClass, nullptr)) {
                    PostMessageW(running, StyleMessage, static_cast<UINT>(mode), 0);
                }
            }
            CloseHandle(singleInstance);
        }
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW definition{};
    definition.lpfnWndProc = WindowProc;
    definition.hInstance = instance;
    definition.lpszClassName = WindowClass;
    Preview preview(mode);
    RegisterClassW(&definition);
    definition.lpfnWndProc = DxgiWindowProc;
    definition.lpszClassName = DxgiWindowClass;
    RegisterClassW(&definition);
    const auto layer = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                       WindowClass, L"Dockadia", WS_POPUP,
                                       0, 0, 1, 1, nullptr, nullptr, instance, &preview);
    if (!layer) {
        CloseHandle(singleInstance);
        return 1;
    }

    refreshTarget = layer;
    const auto foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                                                ForegroundChanged, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    preview.Start(layer);
    preview.Refresh(true);
    MSG message{};
    BOOL result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (foregroundHook) {
        UnhookWinEvent(foregroundHook);
    }
    CloseHandle(singleInstance);
    return result == -1 ? 1 : 0;
}
