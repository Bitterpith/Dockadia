#pragma once

#include <windows.h>
#include <commctrl.h>

#include "themes/beat_grid/beat_grid_settings.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>

#pragma comment(lib, "comctl32.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace dockadia {

class LightPadPanel {
public:
    void LoadSettings() {
        auto& tuning = beat_grid::CurrentPadTuning();
        for (const auto& slider : Sliders)
            if (const auto value = ReadPercent(slider.key)) tuning.*slider.value = std::min(*value, slider.maximum);

        if (!ReadPercent(WaveKey)) {
            const auto shoulder = std::min(ReadPercent(L"Shoulders").value_or(100u), WaveMaximum);
            const auto ripple = std::min(ReadPercent(L"Ripple").value_or(100u), WaveMaximum);
            tuning.waveGlow = (shoulder + 2u * ripple + 1u) / 3u;
        }
    }

    bool Show() {
        if (!window_) {
            const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
            if (!InitCommonControlsEx(&controls)) return false;
            const auto instance = GetModuleHandleW(nullptr);
            WNDCLASSW cls{};
            cls.hInstance = instance;
            cls.lpfnWndProc = WindowProc;
            cls.lpszClassName = WindowClass;
            cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            cls.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
            if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

            POINT cursor{};
            GetCursorPos(&cursor);
            const auto window = CreateWindowExW(WindowExStyle, WindowClass, L"打击垫调节", WindowStyle,
                cursor.x, cursor.y, 420, 266, nullptr, nullptr, instance, this);
            if (!window) return false;
            MONITORINFO monitor{sizeof(monitor)};
            if (GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor)) {
                const auto bounds = WindowBounds();
                const auto width = bounds.right - bounds.left;
                const auto height = bounds.bottom - bounds.top;
                const auto& work = monitor.rcWork;
                const auto x = std::max(work.left, std::min(cursor.x - width / 2, work.right - width));
                const auto y = std::max(work.top, work.bottom - height - Scale(12));
                SetWindowPos(window_, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        ShowWindow(window_, SW_SHOWNORMAL);
        SetForegroundWindow(window_);
        return true;
    }

    bool HandleMessage(MSG& msg) const {
        return window_ && IsWindowVisible(window_) && IsDialogMessageW(window_, &msg);
    }

    void Close() {
        if (window_) DestroyWindow(window_);
    }

private:
    using Tuning = beat_grid::PadTuning;
    struct Slider { const wchar_t* label; const wchar_t* key; unsigned maximum; unsigned Tuning::*value; };
    static constexpr auto WaveKey = L"WaveGlow";
    static constexpr unsigned WaveMaximum = 300;
    static constexpr std::array Sliders{
        Slider{L"主亮点亮度", L"Brightness", 250, &Tuning::brightness},
        Slider{L"亮点饱和度", L"Saturation", 250, &Tuning::saturation},
        Slider{L"波纹柔光", WaveKey, WaveMaximum, &Tuning::waveGlow},
    };
    static constexpr int RowTop = 18;
    static constexpr int RowStep = 38;
    static constexpr int ResetTop = RowTop + RowStep * static_cast<int>(Sliders.size()) + 13;
    static constexpr auto SettingsKey = L"Software\\Dockadia\\LightPad";
    static constexpr auto WindowClass = L"DockadiaLightPadPanel";
    static constexpr DWORD WindowStyle = WS_CAPTION | WS_SYSMENU;
    static constexpr DWORD WindowExStyle = WS_EX_TOOLWINDOW | WS_EX_CONTROLPARENT;
    static constexpr int ResetCommand = 1;

    static std::optional<unsigned> ReadPercent(const wchar_t* name) {
        DWORD value{};
        DWORD size = sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER, SettingsKey, name, RRF_RT_REG_DWORD,
                         nullptr, &value, &size) != ERROR_SUCCESS) return std::nullopt;
        return static_cast<unsigned>(value);
    }

    void SaveSettings() const {
        HKEY key{};
        if (RegCreateKeyExW(HKEY_CURRENT_USER, SettingsKey, 0, nullptr, 0, KEY_SET_VALUE,
                            nullptr, &key, nullptr) != ERROR_SUCCESS) return;
        const auto& tuning = beat_grid::CurrentPadTuning();
        for (const auto& slider : Sliders) {
            const DWORD value = tuning.*slider.value;
            RegSetValueExW(key, slider.key, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
        }
        RegCloseKey(key);
    }

    int Scale(int value) const { return MulDiv(value, dpi_, 96); }

    RECT WindowBounds() const {
        RECT bounds{0, 0, Scale(408), Scale(ResetTop + 51)};
        AdjustWindowRectExForDpi(&bounds, WindowStyle, FALSE, WindowExStyle, dpi_);
        return bounds;
    }

    void UpdateValue(std::size_t index, unsigned value) {
        const auto text = std::to_wstring(value) + L"%";
        SetWindowTextW(rows_[index].result, text.c_str());
    }

    void SyncValues() {
        const auto& tuning = beat_grid::CurrentPadTuning();
        for (std::size_t i = 0; i < Sliders.size(); ++i) {
            const auto value = tuning.*Sliders[i].value;
            SendMessageW(rows_[i].track, TBM_SETPOS, TRUE, value);
            UpdateValue(i, value);
        }
    }

    HWND Child(const wchar_t* type, const wchar_t* text, DWORD style, int id = 0) {
        return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, window_,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    }

    bool CreateControls() {
        for (std::size_t i = 0; i < Sliders.size(); ++i) {
            auto& row = rows_[i];
            row.label = Child(L"STATIC", Sliders[i].label, SS_CENTERIMAGE);
            row.track = Child(TRACKBAR_CLASSW, Sliders[i].label, WS_TABSTOP | TBS_NOTICKS, 10 + static_cast<int>(i));
            row.result = Child(L"STATIC", L"", SS_RIGHT | SS_CENTERIMAGE);
            if (!row.label || !row.track || !row.result) return false;
            SendMessageW(row.track, TBM_SETRANGEMAX, FALSE, Sliders[i].maximum);
            SendMessageW(row.track, TBM_SETPAGESIZE, 0, 10);
        }
        reset_ = Child(L"BUTTON", L"恢复默认", WS_TABSTOP | BS_PUSHBUTTON, ResetCommand);
        if (!reset_) return false;
        SyncValues();
        Layout();
        return true;
    }

    void Layout() {
        const auto oldFont = font_;
        font_ = CreateFontW(-Scale(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH, L"Microsoft YaHei UI");
        const auto place = [&](HWND child, int x, int y, int width, int height) {
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font_ ? font_ : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
            MoveWindow(child, Scale(x), Scale(y), Scale(width), Scale(height), TRUE);
        };
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const int y = RowTop + RowStep * static_cast<int>(i);
            place(rows_[i].label, 20, y, 98, 26);
            place(rows_[i].track, 120, y, 206, 26);
            place(rows_[i].result, 334, y, 53, 26);
        }
        place(reset_, 283, ResetTop, 104, 30);
        if (oldFont) DeleteObject(oldFont);
    }

    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
            auto* panel = static_cast<LightPadPanel*>(create->lpCreateParams);
            panel->window_ = window;
            panel->dpi_ = GetDpiForWindow(window);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(panel));
        }
        auto* panel = reinterpret_cast<LightPadPanel*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!panel) return DefWindowProcW(window, message, wparam, lparam);
        switch (message) {
        case WM_CREATE: return panel->CreateControls() ? 0 : -1;
        case WM_DPICHANGED: {
            panel->dpi_ = HIWORD(wparam);
            const auto* proposed = reinterpret_cast<const RECT*>(lparam);
            const auto bounds = panel->WindowBounds();
            SetWindowPos(window, nullptr, proposed->left, proposed->top, bounds.right - bounds.left,
                         bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOACTIVATE);
            panel->Layout();
            return 0;
        }
        case WM_HSCROLL:
            for (std::size_t i = 0; i < Sliders.size(); ++i) {
                const auto track = panel->rows_[i].track;
                if (track != reinterpret_cast<HWND>(lparam)) continue;
                const auto value = static_cast<unsigned>(SendMessageW(track, TBM_GETPOS, 0, 0));
                beat_grid::CurrentPadTuning().*Sliders[i].value = value;
                panel->UpdateValue(i, value);
                if (LOWORD(wparam) != TB_THUMBTRACK) panel->SaveSettings();
                return 0;
            }
            break;
        case WM_COMMAND:
            if (LOWORD(wparam) == ResetCommand) {
                beat_grid::CurrentPadTuning() = {};
                panel->SyncValues();
                panel->SaveSettings();
                return 0;
            }
            break;
        case WM_CLOSE:
            panel->SaveSettings();
            ShowWindow(window, SW_HIDE);
            return 0;
        case WM_NCDESTROY:
            if (panel->font_) DeleteObject(panel->font_);
            panel->font_ = nullptr;
            panel->window_ = nullptr;
            break;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }

    struct Row { HWND label{}, track{}, result{}; };
    std::array<Row, Sliders.size()> rows_{};
    HWND window_{}, reset_{};
    HFONT font_{};
    UINT dpi_{96};
};

}
