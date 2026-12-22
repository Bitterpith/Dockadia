#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <appmodel.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.h>

#include "resources.h"
#include "scene_catalog.hpp"
#include "scene_host.hpp"
#include "taskbar/background.hpp"
#include "taskbar/background_protocol.hpp"
#include "taskbar/taskbar_windows.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {
constexpr auto WindowClass = dockadia::PreviewWindow;
constexpr auto TrayWindowClass = L"DockadiaTrayHost";
constexpr auto RefreshMessage = WM_APP + 1;
constexpr auto TrayMessage = WM_APP + 2;
constexpr auto SceneMessage = WM_APP + 6;
constexpr UINT_PTR RefreshTimer = 1;
constexpr UINT_PTR SceneTimer = 2;
constexpr UINT ExitCommand = 1;
constexpr UINT StartupMenuCommand = 6;
constexpr UINT SceneCommand = 100;
constexpr std::size_t DefaultSceneIndex = 0;
constexpr auto PreferencesPath = L"Software\\Dockadia";
constexpr auto StartupPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr auto StartupValue = L"Dockadia";
constexpr DWORD StartupCommandLimit = 260;
constexpr auto ScenePreference = L"SelectedScene";
constexpr UINT SceneGeometryIntervalMs = 500;
constexpr UINT IdleIntervalMs = 900;
constexpr ULONGLONG MenuSampleDelayMs = 220;

using FrameClock = std::chrono::steady_clock;
using FrameDeadline = FrameClock::time_point;

const wchar_t* Localize(dockadia::UiText text) {
    static const bool chinese = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
    return chinese ? text.chinese : text.english;
}

constexpr dockadia::UiText StartupError{
    L"无法更改开机自启动设置。", L"Couldn't change the startup setting."};

std::wstring ReadPreference(const wchar_t* key) {
    wchar_t command[64]{};
    DWORD bytes = sizeof(command);
    if (RegGetValueW(HKEY_CURRENT_USER, PreferencesPath, key, RRF_RT_REG_SZ,
                     nullptr, command, &bytes) != ERROR_SUCCESS) return {};
    return command;
}

void WritePreference(const wchar_t* key, std::wstring_view command) {
    const std::wstring value(command);
    const auto bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    RegSetKeyValueW(HKEY_CURRENT_USER, PreferencesPath, key, REG_SZ, value.c_str(), bytes);
}

using dockadia::BeatGridStyle;
constexpr auto StylePreference = L"BeatGridStyle";

const wchar_t* StyleName(BeatGridStyle style) {
    switch (style) {
    case BeatGridStyle::FireworkPair: return L"pair";
    case BeatGridStyle::FireworkTrio: return L"trio";
    default: return L"classic-pair";
    }
}

BeatGridStyle LoadBeatGridStyle() {
    const auto scene = ReadPreference(ScenePreference);
    if (scene == L"--beat-grid-classic" || scene == L"--beat-grid-classic-firework" || scene == L"--beat-grid-pair") {
        const auto style = scene == L"--beat-grid-pair" ? BeatGridStyle::FireworkPair : BeatGridStyle::ClassicFireworkPair;
        WritePreference(StylePreference, StyleName(style));
        WritePreference(ScenePreference, L"--beat-grid");
        return style;
    }
    const auto name = ReadPreference(StylePreference);
    if (name == StyleName(BeatGridStyle::FireworkPair)) return BeatGridStyle::FireworkPair;
    if (name == StyleName(BeatGridStyle::FireworkTrio)) return BeatGridStyle::FireworkTrio;
    return BeatGridStyle::ClassicFireworkPair;
}

using winrt::Windows::ApplicationModel::StartupTask;
using winrt::Windows::ApplicationModel::StartupTaskState;

bool HasPackageIdentity() {
    UINT32 length{};
    return GetCurrentPackageFullName(&length, nullptr) != APPMODEL_ERROR_NO_PACKAGE;
}

winrt::fire_and_forget ChangePackagedStartup(StartupTask task, bool enable) {
    try {
        if (!enable) {
            task.Disable();
            co_return;
        }
        const auto state = co_await task.RequestEnableAsync();
        if (state == StartupTaskState::Enabled || state == StartupTaskState::EnabledByPolicy) co_return;
    } catch (const winrt::hresult_error&) {}
    MessageBoxW(nullptr, Localize(StartupError), L"Dockadia", MB_OK | MB_ICONWARNING);
}

std::wstring StartupCommandLine() {
    wchar_t path[StartupCommandLimit - 1]{};
    const auto length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!length || length == ARRAYSIZE(path)) return {};
    return L"\"" + std::wstring(path, length) + L"\"";
}

std::wstring RegisteredStartupCommand() {
    wchar_t registered[StartupCommandLimit + 1]{};
    DWORD bytes = sizeof(registered);
    return RegGetValueW(HKEY_CURRENT_USER, StartupPath, StartupValue, RRF_RT_REG_SZ,
                        nullptr, registered, &bytes) == ERROR_SUCCESS ? registered : L"";
}

bool SetStartupRegistration(const std::wstring& command, bool enabled) {
    if (enabled) {
        if (command.empty()) return false;
        const auto bytes = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t));
        return RegSetKeyValueW(HKEY_CURRENT_USER, StartupPath, StartupValue, REG_SZ,
                               command.c_str(), bytes) == ERROR_SUCCESS;
    }
    const auto result = RegDeleteKeyValueW(HKEY_CURRENT_USER, StartupPath, StartupValue);
    return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
}

void RepairMovedStartupRegistration() {
    const auto registered = RegisteredStartupCommand();
    if (registered.size() <= 2 || registered.front() != L'"' ||
        registered.find(L'"', 1) != registered.size() - 1) return;

    const auto oldPath = registered.substr(1, registered.size() - 2);
    if (GetFileAttributesW(oldPath.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    const DWORD error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
        SetStartupRegistration(StartupCommandLine(), true);
}

bool UsesLightTaskbar() {
    DWORD light = 1;
    DWORD size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light != 0;
}

bool TaskbarIsLeftAligned() {
    DWORD alignment = 1;
    DWORD size = sizeof(alignment);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                 L"TaskbarAl", RRF_RT_REG_DWORD, nullptr, &alignment, &size);
    return alignment == 0;
}

bool ScreenIsCovered(const RECT& screen, HWND taskbar, const RECT& physicalBar, dockadia::TaskbarEdge edge) {
    const auto bar = dockadia::ToSceneRect(physicalBar, edge);
    const LONG y = (bar.top + bar.bottom) / 2;
    const LONG inset = std::min(45L, (bar.right - bar.left) / 4);
    const auto coverAt = [&](LONG x) {
        const auto pixel = dockadia::ToScreenRect(RECT{x, y, x + 1, y + 1}, edge);
        return GetAncestor(WindowFromPoint({pixel.left, pixel.top}), GA_ROOT);
    };
    const auto cover = coverAt(bar.left + inset);
    if (!cover || cover == taskbar || cover == GetShellWindow() || cover == GetDesktopWindow() ||
        coverAt(bar.right - inset - 1) != cover) return false;
    wchar_t name[32]{};
    GetClassNameW(cover, name, ARRAYSIZE(name));
    if (std::wstring_view(name) == L"WorkerW" || std::wstring_view(name) == L"Progman") return false;
    RECT bounds{};
    if (FAILED(DwmGetWindowAttribute(cover, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)))) return false;
    const auto style = GetWindowLongPtrW(cover, GWL_STYLE);
    return !(IsZoomed(cover) && (style & WS_CAPTION)) && bounds.left <= screen.left + 2 &&
           bounds.top <= screen.top + 2 && bounds.right >= screen.right - 2 && bounds.bottom >= screen.bottom - 2;
}

bool ReadTaskbarBounds(HWND taskbar, HMONITOR& monitor, RECT& bounds, RECT& screen, dockadia::TaskbarEdge& edge) {
    RECT window{};
    monitor = MonitorFromWindow(taskbar, MONITOR_DEFAULTTONEAREST);
    if (!IsWindowVisible(taskbar) || !GetWindowRect(taskbar, &window)) {
        return false;
    }
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info) || !IntersectRect(&bounds, &window, &info.rcMonitor)) {
        return false;
    }
    screen = info.rcMonitor;
    using dockadia::TaskbarEdge;
    for (const auto candidate : {TaskbarEdge::Bottom, TaskbarEdge::Top, TaskbarEdge::Left, TaskbarEdge::Right}) {
        const auto b = dockadia::ToSceneRect(bounds, candidate);
        const auto m = dockadia::ToSceneRect(screen, candidate);
        const auto whole = dockadia::ToSceneRect(window, candidate);
        const auto thickness = b.bottom - b.top;
        if (std::abs(b.bottom-m.bottom) <= 2 && std::abs(b.left-m.left) <= 2 &&
            std::abs(b.right-m.right) <= 2 && b.top > m.top && thickness >= 16 &&
            thickness >= whole.bottom-whole.top-2) {
            edge = candidate;
            return true;
        }
    }
    return false;
}

struct TaskbarTarget {
    explicit TaskbarTarget(HWND window, bool secondary) : window(window), secondary(secondary) {}

    HWND window;
    bool secondary;
    HMONITOR monitor{};
    dockadia::TaskbarBackground background;
    dockadia::SceneHost scene;
    FrameDeadline nextFrame{};
    ULONGLONG unavailableSince{};
};

std::vector<HWND> TaskbarWindows() {
    const auto main = FindWindowW(dockadia::PrimaryTaskbarWindow, nullptr);
    DWORD explorer{};
    if (!GetWindowThreadProcessId(main, &explorer)) return {};
    std::vector<HWND> windows{main};
    for (HWND current{}; (current = FindWindowExW(nullptr, current, dockadia::SecondaryTaskbarWindow, nullptr));) {
        DWORD process{};
        if (GetWindowThreadProcessId(current, &process) && process == explorer) windows.push_back(current);
    }
    return windows;
}

class Preview {
public:
    Preview() {
        const auto scenes = dockadia::SceneCatalog();
        lastGlass_ = static_cast<std::size_t>(std::ranges::find(scenes, true, &dockadia::SceneEntry::glass) - scenes.begin());
    }

    ~Preview() {
        if (preciseTimer_) CloseHandle(preciseTimer_);
    }

    const bool packaged_ = HasPackageIdentity();
    winrt::Windows::Foundation::IAsyncOperation<StartupTask> pendingStartupTask_{nullptr};
    StartupTask startupTask_{nullptr};

    const wchar_t* MissingComponentNotice() const {
        if (packaged_) return Localize({L"缺少任务栏组件，请重新安装 Dockadia。",
                                        L"The taskbar component is missing. Reinstall Dockadia."});
        return Localize({L"缺少任务栏组件。请完整解压 Dockadia 压缩包，再运行 Dockadia.exe。",
                         L"The taskbar component is missing. Extract all files from the Dockadia ZIP, then run Dockadia.exe."});
    }

    void Start(HWND window, HWND tray) {
        window_ = window;
        tray_ = tray;
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        AddTrayIcon();
        if (dockadia::TaskbarComponentMissing()) {
            auto icon = TrayIcon();
            icon.uFlags = NIF_INFO;
            icon.dwInfoFlags = NIIF_WARNING | NIIF_RESPECT_QUIET_TIME;
            wcscpy_s(icon.szInfoTitle, L"Dockadia");
            wcscpy_s(icon.szInfo, MissingComponentNotice());
            Shell_NotifyIconW(NIM_MODIFY, &icon);
        } else {
            if (packaged_) {
                try { pendingStartupTask_ = StartupTask::GetAsync(L"DockadiaStartup"); }
                catch (const winrt::hresult_error&) {}
            } else {
                RepairMovedStartupRegistration();
            }
        }
        SetInterval(SceneGeometryIntervalMs);
    }

    void Refresh(bool verify = false) {
        if (!selected_) return;
        SyncTargets();
        const bool light = UsesLightTaskbar();
        const bool leftAligned = TaskbarIsLeftAligned();
        const auto now = GetTickCount64();
        const auto frameNow = FrameClock::now();
        const bool glass = dockadia::SceneCatalog()[selectedScene_].glass;
        const auto foreground = GetForegroundWindow();
        const auto changedMonitor = foreground != foreground_
            ? MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL) : nullptr;
        foreground_ = foreground;
        bool anyVisible = false;
        for (auto& target : targets_) {
            RECT bounds{}, screen{};
            dockadia::TaskbarEdge edge{};
            const bool visible = ReadTaskbarBounds(target.window, target.monitor, bounds, screen, edge);
            const bool exposed = visible && !ScreenIsCovered(screen, target.window, bounds, edge);
            bounds = dockadia::ToSceneRect(bounds, edge);
            screen = dockadia::ToSceneRect(screen, edge);
            anyVisible |= exposed;
            const dockadia::SceneLayout layout{bounds.right - bounds.left, bounds.bottom - bounds.top,
                light, leftAligned, {}, bounds.left, bounds.top, screen.top,
                reinterpret_cast<std::uintptr_t>(target.window), target.secondary, GetDpiForWindow(target.window), edge, beatGridStyle_};
            const bool running = target.scene.Refresh(target.background, window_, target.window, layout,
                                                       visible, exposed, verify);
            if (!exposed || target.scene.IsApplied(target.background)) target.unavailableSince = 0;
            else if (!target.unavailableSince) target.unavailableSince = now;
            if (!running) target.nextFrame = {};
            else if (glass && changedMonitor && target.monitor == changedMonitor) target.nextFrame = frameNow;
            else if (target.nextFrame == FrameDeadline{})
                target.nextFrame = frameNow + std::chrono::milliseconds(target.scene.FrameIntervalMs());
        }
        ScheduleFrames();
        SetInterval(anyVisible ? SceneGeometryIntervalMs : IdleIntervalMs);
    }

    void SurfaceLost(std::uint64_t id) {
        const auto target = std::ranges::find_if(targets_, [id](const auto& item) {
            return item.background.MatchesSurface(id);
        });
        if (target == targets_.end()) return;
        target->background.ForgetSurface();
        Refresh();
    }

    bool WatchLocation(HWND window) const {
        return window == GetForegroundWindow() || std::ranges::find(targets_, window, &TaskbarTarget::window) != targets_.end();
    }

    void AddTrayIcon() const {
        auto icon = TrayIcon();
        icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        icon.uCallbackMessage = TrayMessage;
        const auto dpi = GetDpiForWindow(window_);
        const auto trayIcon = static_cast<HICON>(LoadImageW(
            GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_DOCKADIA), IMAGE_ICON,
            GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi), 0));
        icon.hIcon = trayIcon ? trayIcon : LoadIconW(nullptr, IDI_APPLICATION);
        wcscpy_s(icon.szTip, L"Dockadia");
        Shell_NotifyIconW(NIM_ADD, &icon);
        if (trayIcon) {
            DestroyIcon(trayIcon);
        }
    }

    void SelectScene(std::size_t index, bool remember) {
        const auto scenes = dockadia::SceneCatalog();
        if (index >= scenes.size()) return;
        if (selected_ && selectedScene_ == index) {
            if (remember) WritePreference(ScenePreference, scenes[index].command);
            return;
        }
        std::vector<std::unique_ptr<dockadia::Scene>> prepared;
        prepared.reserve(targets_.size());
        for (std::size_t i = 0; i < targets_.size(); ++i) {
            auto scene = LoadScene(index);
            if (!scene) return;
            prepared.push_back(std::move(scene));
        }
        CancelFrameTimer();
        auto next = prepared.begin();
        for (auto& target : targets_) {
            target.background.ReleaseIcon();
            target.scene.Select(std::move(*next++));
            target.nextFrame = {};
            target.unavailableSince = 0;
        }
        selectedScene_ = index;
        selected_ = true;
        if (scenes[index].glass) lastGlass_ = index;
        if (remember) WritePreference(ScenePreference, scenes[index].command);
        Refresh(true);
    }

    void TrayClick(LPARAM event) {
        if (menuOpen_) return;
        if (event == WM_RBUTTONUP) {
            ShowTrayMenu();
            return;
        }
        if (event != WM_LBUTTONUP || !selected_) return;
        if (dockadia::SceneCatalog()[selectedScene_].command == L"--beat-grid") {
            beatGridStyle_ = NextBeatGridStyle(beatGridStyle_);
            WritePreference(StylePreference, StyleName(beatGridStyle_));
            Refresh();
            return;
        }
        POINT cursor{};
        GetCursorPos(&cursor);
        const auto monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONULL);
        auto target = std::ranges::find(targets_, monitor, &TaskbarTarget::monitor);
        if (target == targets_.end()) {
            target = std::ranges::find(targets_, false, &TaskbarTarget::secondary);
        }
        if (target != targets_.end() && target->scene.Interact()) {
            target->nextFrame = FrameClock::now();
            ScheduleFrames();
        }
    }

    void AdvanceScene() {
        const auto now = FrameClock::now();
        if (frameDeadline_ == FrameDeadline{}) return;
        CancelFrameTimer();
        for (auto& target : targets_) {
            if (target.nextFrame == FrameDeadline{} || target.nextFrame > now) continue;
            target.nextFrame = target.scene.Tick(target.background)
                ? now + std::chrono::milliseconds(target.scene.FrameIntervalMs()) : FrameDeadline{};
        }
        ScheduleFrames();
    }

    HANDLE SceneFrameTimer() const { return preciseTimerRunning_ ? preciseTimer_ : nullptr; }

    void ShowTrayMenu() {
        const auto menu = CreatePopupMenu();
        if (!menu) {
            return;
        }
        const auto scenes = dockadia::SceneCatalog();
        for (UINT i = 0; i < scenes.size(); ++i) {
            AppendMenuW(menu, MF_STRING, SceneCommand + i, Localize(scenes[i].label));
            if (scenes[i].glass && i + 1 < scenes.size() && !scenes[i + 1].glass)
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        const UINT selected = SceneCommand + static_cast<UINT>(selectedScene_);
        CheckMenuRadioItem(menu, selected, selected, selected, MF_BYCOMMAND);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        const auto now = GetTickCount64();
        const wchar_t* notice = nullptr;
        if (dockadia::TaskbarComponentMissing()) notice = MissingComponentNotice();
        else if (std::ranges::any_of(targets_, [now](const auto& target) {
            return target.unavailableSince && now - target.unavailableSince >= 5000;
        })) notice = Localize({L"暂时无法应用主题", L"Theme temporarily unavailable"});
        if (notice) {
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, notice);
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        StartupTask task{nullptr};
        bool startupEnabled = false, startupAvailable = false;
        std::wstring startupCommand;
        if (packaged_) {
            try {
                if (pendingStartupTask_ && pendingStartupTask_.Status() == winrt::Windows::Foundation::AsyncStatus::Completed) {
                    startupTask_ = pendingStartupTask_.GetResults();
                    pendingStartupTask_ = nullptr;
                }
                task = startupTask_;
                if (task) {
                    const auto state = task.State();
                    startupEnabled = state == StartupTaskState::Enabled || state == StartupTaskState::EnabledByPolicy;
                    startupAvailable = state == StartupTaskState::Enabled || state == StartupTaskState::Disabled;
                }
            } catch (const winrt::hresult_error&) {}
        } else {
            startupCommand = StartupCommandLine();
            startupAvailable = !startupCommand.empty();
            startupEnabled = startupAvailable && CompareStringOrdinal(RegisteredStartupCommand().c_str(), -1,
                startupCommand.c_str(), -1, TRUE) == CSTR_EQUAL;
        }
        AppendMenuW(menu, MF_STRING | (startupEnabled ? MF_CHECKED : MF_UNCHECKED) |
                    (startupAvailable ? MF_ENABLED : MF_GRAYED), StartupMenuCommand,
                    Localize({L"开机自启动", L"Start with Windows"}));
        AppendMenuW(menu, MF_STRING, ExitCommand, Localize({L"退出", L"Exit"}));
        POINT cursor{};
        GetCursorPos(&cursor);
        menuOpen_ = true;
        // The native menu pumps window messages but does not wait on our frame handle.
        if (preciseTimerRunning_) {
            CancelFrameTimer();
            ScheduleFrames();
        }
        ShowWindow(tray_, SW_SHOWNOACTIVATE);
        SetForegroundWindow(tray_);
        UINT anchor = TPM_BOTTOMALIGN;
        for (const auto& target : targets_) {
            RECT bounds{}, screen{};
            HMONITOR monitor{};
            dockadia::TaskbarEdge edge{};
            if (!ReadTaskbarBounds(target.window, monitor, bounds, screen, edge) || !PtInRect(&screen, cursor)) continue;
            if (edge == dockadia::TaskbarEdge::Top) anchor = TPM_TOPALIGN;
            if (dockadia::Vertical(edge))
                anchor = TPM_VCENTERALIGN | (edge == dockadia::TaskbarEdge::Right ? TPM_RIGHTALIGN : TPM_LEFTALIGN);
            break;
        }
        const auto command = TrackPopupMenu(menu, anchor | TPM_RETURNCMD | TPM_NONOTIFY,
                                             cursor.x, cursor.y, 0, tray_, nullptr);
        ShowWindow(tray_, SW_HIDE);
        PostMessageW(tray_, WM_NULL, 0, 0);
        menuOpen_ = false;
        DestroyMenu(menu);
        if (!selected_) return;
        // Menu dismissal can leave a fading popup in the glass sampling strip.
        dockadia::desktopSampleAfterMs = GetTickCount64() + MenuSampleDelayMs;
        PostMessageW(window_, RefreshMessage, 0, 0);
        if (command >= SceneCommand && command - SceneCommand < scenes.size()) {
            const auto index = command - SceneCommand;
            const bool returnToGlass = selected_ && index == selectedScene_ &&
                index != DefaultSceneIndex && !scenes[index].glass;
            SelectScene(returnToGlass ? lastGlass_ : index, true);
            return;
        }
        switch (command) {
        case StartupMenuCommand:
            if (packaged_) {
                if (task && startupAvailable) ChangePackagedStartup(task, !startupEnabled);
            } else if (!SetStartupRegistration(startupCommand, !startupEnabled)) {
                MessageBoxW(nullptr, Localize(StartupError), L"Dockadia", MB_OK | MB_ICONWARNING);
            }
            break;
        case ExitCommand:
            PostMessageW(window_, WM_CLOSE, 0, 0);
            break;
        }
    }

    void Stop() {
        selected_ = false;
        if (menuOpen_) EndMenu();
        CancelFrameTimer();
        for (auto& target : targets_) Disconnect(target);
        targets_.clear();
        auto icon = TrayIcon();
        Shell_NotifyIconW(NIM_DELETE, &icon);
        KillTimer(window_, RefreshTimer);
    }

    bool IsTaskbarCreated(UINT message) const { return taskbarCreated_ != 0 && message == taskbarCreated_; }

private:
    static std::unique_ptr<dockadia::Scene> LoadScene(std::size_t index) {
        auto scene = dockadia::SceneCatalog()[index].create();
        if (!scene->Load()) {
            OutputDebugStringW(L"Dockadia: scene art could not be loaded\n");
            return {};
        }
        return scene;
    }

    void Disconnect(TaskbarTarget& target) {
        target.scene.Select(nullptr);
        target.background.Restore(window_);
    }

    void SyncTargets() {
        const auto windows = TaskbarWindows();
        targets_.remove_if([&](auto& target) {
            if (std::ranges::find(windows, target.window) != windows.end()) return false;
            Disconnect(target);
            return true;
        });
        for (const auto window : windows) {
            const bool secondary = window != windows.front();
            const auto existing = std::ranges::find(targets_, window, &TaskbarTarget::window);
            if (existing != targets_.end()) {
                existing->secondary = secondary;
                continue;
            }
            auto scene = LoadScene(selectedScene_);
            if (!scene) continue;
            auto& target = targets_.emplace_back(window, secondary);
            target.scene.Select(std::move(scene));
        }
    }

    NOTIFYICONDATAW TrayIcon() const {
        NOTIFYICONDATAW icon{};
        icon.cbSize = sizeof(icon);
        icon.hWnd = tray_;
        icon.uID = 1;
        return icon;
    }

    void SetInterval(UINT interval) {
        if (interval_ != interval && SetTimer(window_, RefreshTimer, interval, nullptr)) {
            interval_ = interval;
        }
    }

    void CancelFrameTimer() {
        if (preciseTimerRunning_) {
            CancelWaitableTimer(preciseTimer_);
            preciseTimerRunning_ = false;
        } else if (frameDeadline_ != FrameDeadline{}) {
            KillTimer(window_, SceneTimer);
        }
        frameDeadline_ = {};
    }

    void ScheduleFrames() {
        FrameDeadline next{};
        for (const auto& target : targets_) {
            if (target.nextFrame != FrameDeadline{} && (next == FrameDeadline{} || target.nextFrame < next))
                next = target.nextFrame;
        }
        if (next == frameDeadline_) return;
        CancelFrameTimer();
        if (next == FrameDeadline{}) return;
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(next - FrameClock::now()).count();
        const auto delay = static_cast<UINT>(std::max<std::int64_t>(1, remaining));

        // WM_TIMER often rounds the short interval up by a full system tick.
        if (!menuOpen_ && delay <= 16) {
            if (!preciseTimer_) {
                preciseTimer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                      TIMER_MODIFY_STATE | SYNCHRONIZE);
            }
            const LARGE_INTEGER firstTick{.QuadPart = -static_cast<LONGLONG>(delay) * 10'000};
            preciseTimerRunning_ = preciseTimer_ &&
                SetWaitableTimer(preciseTimer_, &firstTick, 0, nullptr, nullptr, FALSE);
        }
        if (preciseTimerRunning_ || SetTimer(window_, SceneTimer, delay, nullptr)) frameDeadline_ = next;
    }

    HWND window_{};
    HWND tray_{};
    HWND foreground_{};
    UINT taskbarCreated_{};
    UINT interval_{};
    bool menuOpen_{}, selected_{};
    std::list<TaskbarTarget> targets_;
    BeatGridStyle beatGridStyle_{LoadBeatGridStyle()};
    std::size_t selectedScene_{}, lastGlass_{};
    FrameDeadline frameDeadline_{};
    HANDLE preciseTimer_{};
    bool preciseTimerRunning_{};
};

HWND refreshTarget{};
bool refreshQueued{};

void RequestRefresh() {
    if (!refreshQueued && refreshTarget)
        refreshQueued = PostMessageW(refreshTarget, RefreshMessage, 0, 0) != FALSE;
}

void CALLBACK ForegroundChanged(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    RequestRefresh();
}

void CALLBACK LocationChanged(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!window || object != OBJID_WINDOW || child != CHILDID_SELF || !refreshTarget) return;
    const auto preview = reinterpret_cast<Preview*>(GetWindowLongPtrW(refreshTarget, GWLP_USERDATA));
    if (preview && preview->WatchLocation(window)) RequestRefresh();
}

LRESULT CALLBACK TrayWindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    const auto preview = reinterpret_cast<Preview*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (preview && message == TrayMessage) {
        preview->TrayClick(lparam);
        return 0;
    }
    if (preview && preview->IsTaskbarCreated(message)) {
        preview->AddTrayIcon();
        RequestRefresh();
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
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
    switch (message) {
    case WM_TIMER:
        if (wparam == RefreshTimer) {
            preview->Refresh();
        } else if (wparam == SceneTimer && !preview->SceneFrameTimer()) {
            preview->AdvanceScene();
        }
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
    case WM_DPICHANGED:
        preview->Refresh(true);
        return 0;
    case RefreshMessage:
        refreshQueued = false;
        preview->Refresh();
        return 0;
    case dockadia::BackgroundSurfaceLost:
        preview->SurfaceLost(static_cast<std::uint64_t>(wparam));
        return 0;
    case SceneMessage: {
        const auto scenes = dockadia::SceneCatalog();
        const auto entry = std::ranges::find(scenes, wparam, &dockadia::SceneEntry::commandId);
        if (entry != scenes.end()) preview->SelectScene(static_cast<std::size_t>(entry - scenes.begin()), true);
        return 0;
    }
    case WM_DESTROY:
        preview->Stop();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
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
    const auto sceneOption = option == L"--mist-glow-auto" ? std::wstring_view(L"--mist-glow") : option;
    const auto scenes = dockadia::SceneCatalog();
    const auto entry = std::ranges::find(scenes, sceneOption, &dockadia::SceneEntry::command);
    const auto scene = static_cast<std::size_t>(entry - scenes.begin());
    const auto singleInstance = CreateMutexW(nullptr, FALSE, L"Local\\DockadiaPreview");
    if (!singleInstance || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (singleInstance) {
            if (const auto running = FindWindowW(WindowClass, nullptr)) {
                if (entry != scenes.end()) {
                    PostMessageW(running, SceneMessage, entry->commandId, 0);
                }
            }
            CloseHandle(singleInstance);
        }
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSEXW definition{.cbSize = sizeof(WNDCLASSEXW)};
    definition.lpfnWndProc = WindowProc;
    definition.hInstance = instance;
    definition.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_DOCKADIA));
    definition.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_DOCKADIA), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    definition.lpszClassName = WindowClass;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    Preview preview;
    RegisterClassExW(&definition);
    const auto window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, WindowClass, L"Dockadia", WS_POPUP,
                                        0, 0, 0, 0, nullptr, nullptr, instance, &preview);
    if (!window) {
        CloseHandle(singleInstance);
        return 1;
    }
    auto trayDefinition = definition;
    trayDefinition.lpfnWndProc = TrayWindowProc;
    trayDefinition.lpszClassName = TrayWindowClass;
    RegisterClassExW(&trayDefinition);
    // The menu owns focus while the controller stays hidden.
    const auto tray = CreateWindowExW(WS_EX_TOOLWINDOW, TrayWindowClass, L"", WS_POPUP,
                                      0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!tray) {
        DestroyWindow(window);
        CloseHandle(singleInstance);
        return 1;
    }
    SetWindowLongPtrW(tray, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&preview));

    refreshTarget = window;
    const auto foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                                                ForegroundChanged, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    const auto locationHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                                              LocationChanged, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    preview.Start(window, tray);
    if (entry != scenes.end()) {
        preview.SelectScene(scene, true);
    } else {
        const auto saved = std::ranges::find(scenes, ReadPreference(ScenePreference), &dockadia::SceneEntry::command);
        preview.SelectScene(saved != scenes.end() ? static_cast<std::size_t>(saved - scenes.begin()) : DefaultSceneIndex, false);
    }
    bool failed = false;
    for (;;) {
        MSG message{};
        if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) break;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        const auto timer = preview.SceneFrameTimer();
        const auto ready = MsgWaitForMultipleObjectsEx(timer ? 1 : 0, timer ? &timer : nullptr, INFINITE,
                                                       QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (ready == WAIT_FAILED) {
            failed = true;
            break;
        }
        if (timer && ready == WAIT_OBJECT_0) preview.AdvanceScene();
    }
    if (foregroundHook) {
        UnhookWinEvent(foregroundHook);
    }
    if (locationHook) UnhookWinEvent(locationHook);
    refreshTarget = nullptr;
    if (IsWindow(window)) DestroyWindow(window);
    DestroyWindow(tray);
    CloseHandle(singleInstance);
    return failed ? 1 : 0;
}
