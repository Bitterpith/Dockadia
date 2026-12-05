#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "background.hpp"

#include <xamlom.h>
#include <appmodel.h>
#include <winrt/Windows.Storage.h>

#include <array>
#include <filesystem>
#include <fstream>

#include <atomic>
#include <cstddef>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace dockadia {
namespace {

struct Endpoint {
    decltype(&InitializeXamlDiagnosticsEx) initialize;
    DWORD explorer;
    const wchar_t* path;
    const wchar_t* name;
};

bool SendBackground(HWND bridge, UINT message, WPARAM owner, LPARAM argument, UINT timeout = 150) {
    DWORD_PTR result{};
    return bridge && SendMessageTimeoutW(bridge, message, owner, argument,
                                         SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, timeout, &result) && result;
}

BackgroundReply RequestBackground(HWND bridge, UINT message, HWND owner, LPARAM argument, UINT timeout) {
    DWORD_PTR result{};
    if (bridge && SendMessageTimeoutW(bridge, message, reinterpret_cast<WPARAM>(owner), argument,
                                      SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, timeout, &result)) {
        return static_cast<BackgroundReply>(result);
    }
    // A busy Explorer can miss our deadline while still owning the same visuals.
    return IsWindow(bridge) ? BackgroundReply::Skipped : BackgroundReply::Detached;
}

DWORD WINAPI Connect(void* data) {
    const auto& endpoint = *static_cast<Endpoint*>(data);
    return static_cast<DWORD>(endpoint.initialize(endpoint.name, endpoint.explorer, nullptr,
                                                   endpoint.path, BackgroundSiteId, nullptr));
}

std::wstring ComponentPath() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length == path.size()) return {};
    path.resize(length);
    path.replace(path.find_last_of(L'\\') + 1, std::wstring::npos, BackgroundModule);
    return path;
}

bool SameComponent(const std::filesystem::path& original, const std::filesystem::path& cached) {
    std::ifstream source(original, std::ios::binary), copy(cached, std::ios::binary);
    if (!source || !copy) return false;

    std::array<char, 16384> a, b;
    do {
        source.read(a.data(), a.size());
        copy.read(b.data(), b.size());
        if (source.bad() || copy.bad() || source.gcount() != copy.gcount() ||
            std::memcmp(a.data(), b.data(), static_cast<std::size_t>(source.gcount())) != 0) return false;
    } while (!source.eof() && !copy.eof());
    return source.eof() && copy.eof();
}

std::wstring LoadableComponentPath() {
    const auto original = ComponentPath();
    if (original.empty()) return {};

    UINT32 length{};
    const LONG status = GetCurrentPackageFullName(&length, nullptr);
    if (status == APPMODEL_ERROR_NO_PACKAGE) return original;
    if (status != ERROR_INSUFFICIENT_BUFFER) return {};
    std::wstring package(length, L'\0');
    if (GetCurrentPackageFullName(&length, package.data()) != ERROR_SUCCESS) return {};
    package.resize(length - 1);

    // Explorer loads the packaged component from a version-specific application cache.
    const auto cache = winrt::Windows::Storage::ApplicationData::Current().LocalCacheFolder().Path();
    const auto directory = std::filesystem::path(cache.c_str()) / L"Taskbar" / package;
    std::filesystem::create_directories(directory);
    const auto target = directory / BackgroundModule;
    if (SameComponent(original, target)) return target.wstring();

    // Publish a complete copy even if a previous launch was interrupted.
    GUID id{};
    if (FAILED(CoCreateGuid(&id))) return {};
    wchar_t uniqueName[40]{};
    if (!StringFromGUID2(id, uniqueName, 40)) return {};
    const auto temp = directory / uniqueName;
    if (!CopyFileW(original.c_str(), temp.c_str(), TRUE)) return {};
    if (!MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(temp.c_str());
        if (!SameComponent(original, target)) return {};
    }
    return target.wstring();
}

bool AttachToExplorer(DWORD explorer) {
    const auto path = LoadableComponentPath();
    if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    const HMODULE xaml = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!xaml) return false;
    bool initialized = false;
    {
        decltype(&InitializeXamlDiagnosticsEx) initialize{};
        const auto address = GetProcAddress(xaml, "InitializeXamlDiagnosticsEx");
        static_assert(sizeof address == sizeof initialize);
        std::memcpy(&initialize, &address, sizeof initialize);
        if (initialize) {
            // Each XAML island has a numbered diagnostics endpoint. Use a fresh thread per attempt.
            for (int index = 1; index <= 16; ++index) {
                wchar_t name[40]{};
                swprintf_s(name, L"VisualDiagConnection%d", index);
                Endpoint endpoint{initialize, explorer, path.c_str(), name};
                const HANDLE thread = CreateThread(nullptr, 0, Connect, &endpoint, 0, nullptr);
                if (!thread) {
                    break;
                }
                WaitForSingleObject(thread, INFINITE);
                DWORD status = static_cast<DWORD>(E_FAIL);
                GetExitCodeThread(thread, &status);
                CloseHandle(thread);
                if (SUCCEEDED(static_cast<HRESULT>(status))) {
                    initialized = true;
                    break;
                }
            }
        }
    }
    FreeLibrary(xaml);
    return initialized;
}

enum class AttachStatus { Initializing, WaitingForBridge, Failed };
struct AttachAttempt {
    DWORD explorer{};
    ULONGLONG nextRetry{};
    std::atomic<AttachStatus> status{AttachStatus::Initializing};
};

void CALLBACK Attach(PTP_CALLBACK_INSTANCE, void* context) noexcept {
    const std::unique_ptr<std::shared_ptr<AttachAttempt>> work(static_cast<std::shared_ptr<AttachAttempt>*>(context));
    bool initialized = false;
    try {
        initialized = AttachToExplorer((*work)->explorer);
    } catch (...) {
    }
    if (!initialized) OutputDebugStringW(L"Dockadia: could not connect to the taskbar XAML diagnostics endpoint\n");
    (*work)->status.store(initialized ? AttachStatus::WaitingForBridge : AttachStatus::Failed);
}

void EnsureAttached(DWORD explorer) {
    // A diagnostics subscription observes all taskbar XAML roots in this Explorer process.
    static std::shared_ptr<AttachAttempt> attempt;
    const auto now = GetTickCount64();
    if (attempt && attempt->explorer == explorer &&
        (attempt->status.load() != AttachStatus::Failed || now < attempt->nextRetry)) return;

    attempt = std::make_shared<AttachAttempt>();
    attempt->explorer = explorer;
    attempt->nextRetry = now + 10'000;
    for (HWND bridge{}; (bridge = FindWindowExW(HWND_MESSAGE, bridge, BackgroundWindow, nullptr));) {
        DWORD process{};
        if (GetWindowThreadProcessId(bridge, &process) && process == explorer) {
            attempt->status = AttachStatus::WaitingForBridge;
            return;
        }
    }
    auto work = std::make_unique<std::shared_ptr<AttachAttempt>>(attempt);
    if (TrySubmitThreadpoolCallback(Attach, work.get(), nullptr)) work.release();
    else attempt->status = AttachStatus::Failed;
}

std::uint64_t nextSurfaceId{};
}

bool TaskbarComponentMissing() {
    const auto path = ComponentPath();
    if (path.empty()) return false;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

bool TaskbarBackground::Connect(HWND taskbar, HWND owner, TaskbarEdge edge) {
    // Explorer keeps a diagnostics session alive after Dockadia exits. If it is
    // already serving the previous protocol, it can still present ordinary sprites.
    auto endpoint = static_cast<HWND>(GetPropW(taskbar, BackgroundEndpoint));
    const bool needsCurrentComponent = !endpoint;
    bool legacy = false;
    if (!endpoint) endpoint = static_cast<HWND>(GetPropW(taskbar, PreviousEdgeEndpoint));
    if (!endpoint && edge == TaskbarEdge::Bottom) {
        endpoint = static_cast<HWND>(GetPropW(taskbar, HorizontalBackgroundEndpoint));
        if (!endpoint) {
            endpoint = static_cast<HWND>(GetPropW(taskbar, PreviousBackgroundEndpoint));
            legacy = endpoint != nullptr;
        }
    }
    if (taskbar_ != taskbar || endpoint != bridge_) {
        if (bridge_ && IsWindow(bridge_)) Restore(owner);
        else ForgetSurface();
        taskbar_ = taskbar;
        bridge_ = nullptr;
        DWORD explorer{}, process{};
        GetWindowThreadProcessId(taskbar, &explorer);
        if (endpoint && GetWindowThreadProcessId(endpoint, &process) && process == explorer) {
            bridge_ = endpoint;
            legacyBridge_ = legacy;
        }
    } else if (bridge_ && !IsWindow(bridge_)) {
        ForgetSurface();
        bridge_ = nullptr;
    }
    if (!bridge_ || needsCurrentComponent) {
        DWORD explorer{};
        if (GetWindowThreadProcessId(taskbar, &explorer)) EnsureAttached(explorer);
    }
    return bridge_ != nullptr;
}

bool TaskbarBackground::HasSize(int width, int height, TaskbarEdge edge) const {
    return surface_ && surface_.Info().edge == edge && surface_.Info().width == static_cast<unsigned>(width) &&
        surface_.Info().height == static_cast<unsigned>(height);
}

BackgroundReply TaskbarBackground::ImageStatus(HWND owner) const {
    if (!surface_) return BackgroundReply::Detached;
    return RequestBackground(bridge_, BackgroundHasImage, owner, 0, 16);
}

bool TaskbarBackground::Mount(HWND owner, std::uint32_t scene, int width, int height, TaskbarEdge edge,
                              std::span<const std::uint32_t> pixels) {
    if (!bridge_ || !SceneSurface::ValidSize(width, height) ||
        pixels.size() != static_cast<std::size_t>(width) * height) {
        return false;
    }
    SceneSurfaceInfo info{++nextSurfaceId, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                          scene, edge};
    SceneSurface next;
    if (!next.Create(GetCurrentProcessId(), info, legacyBridge_) || !next.Write(pixels)) return false;
    COPYDATASTRUCT data{BackgroundSurfaceData, sizeof(info), &info};
    if (!SendBackground(bridge_, WM_COPYDATA, reinterpret_cast<WPARAM>(owner), reinterpret_cast<LPARAM>(&data))) {
        return false;
    }
    surface_ = std::move(next);
    owner_ = owner;
    return true;
}

bool TaskbarBackground::Present(std::span<const std::uint32_t> pixels, const SceneFrame* sprites) {
    return surface_ && surface_.Write(pixels, sprites) && surface_.Notify(bridge_, owner_);
}

void TaskbarBackground::ForgetSurface() {
    ReleaseIcon();
    surface_.Reset();
    owner_ = nullptr;
}

void TaskbarBackground::Restore(HWND owner) {
    if (bridge_ && !SendBackground(bridge_, BackgroundRestore, reinterpret_cast<WPARAM>(owner), 0))
        PostMessageW(bridge_, BackgroundRestore, reinterpret_cast<WPARAM>(owner), 0);
    ForgetSurface();
}

bool TaskbarBackground::SetTexture(HWND owner, unsigned index, const SceneAsset& asset,
                                   std::span<const std::byte> png) {
    if (!surface_ || png.empty() || png.size() > MaxTextureBytes) return false;
    SceneTextureHeader header{index, asset.width, asset.height, asset.pixelated ? 1u : 0u,
                              asset.bytes.empty() ? asset.resource : 0u};
    if (header.resource) {
        COPYDATASTRUCT lookup{SceneTextureData, sizeof(header), &header};
        if (SendBackground(bridge_, WM_COPYDATA, reinterpret_cast<WPARAM>(owner), reinterpret_cast<LPARAM>(&lookup), 30))
            return true;
    }
    std::vector<std::byte> packet(sizeof(SceneTextureHeader) + png.size());
    std::memcpy(packet.data(), &header, sizeof(header));
    std::memcpy(packet.data() + sizeof(header), png.data(), png.size());
    COPYDATASTRUCT data{SceneTextureData, static_cast<DWORD>(packet.size()), packet.data()};
    return SendBackground(bridge_, WM_COPYDATA, reinterpret_cast<WPARAM>(owner), reinterpret_cast<LPARAM>(&data));
}

bool TaskbarBackground::ClearScene(HWND owner) const {
    return SendBackground(bridge_, BackgroundClearScene, reinterpret_cast<WPARAM>(owner), 0);
}

TaskbarAppRange TaskbarBackground::AppRange() {
    DWORD_PTR value{};
    if (surface_ && bridge_ && owner_ &&
        SendMessageTimeoutW(bridge_, BackgroundAppRange, reinterpret_cast<WPARAM>(owner_), 0,
                            SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 20, &value)) {
        return {static_cast<float>(LOWORD(value)), static_cast<float>(HIWORD(value))};
    }
    return {};
}

std::optional<TaskbarControlLayout> TaskbarBackground::ControlLayout(HWND owner, const SceneLayout& layout) {
    DWORD_PTR reply{};
    TaskbarControlLayout controls{};
    if (!bridge_ || !SendMessageTimeoutW(bridge_, BackgroundControlLayout, reinterpret_cast<WPARAM>(owner), static_cast<LPARAM>(layout.edge),
                                        SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 20, &reply)) return std::nullopt;
    const auto packed = static_cast<std::uint64_t>(reply);
    if (!(packed & BackgroundControlsReady)) return std::nullopt;
    controls = {static_cast<float>(packed & 0xffff), static_cast<float>((packed >> 16) & 0xffff),
                static_cast<float>((packed >> 32) & 0xffff)};
    if (!controls.trayStart) {
        const auto tray = FindWindowExW(taskbar_, nullptr, L"TrayNotifyWnd", nullptr);
        RECT taskbar{}, region{};
        if (tray && IsWindowVisible(tray) && GetWindowRect(taskbar_, &taskbar) && GetWindowRect(tray, &region) && layout.pixelHeight > 0) {
            taskbar = ToSceneRect(taskbar,layout.edge);
            region = ToSceneRect(region,layout.edge);
            if (region.left <= taskbar.left || region.left >= taskbar.right) return controls;
            controls.trayStart = std::round(static_cast<float>(region.left - taskbar.left) * SceneHeight /
                                           layout.pixelHeight);
        }
    }
    return controls;
}

bool TaskbarBackground::PrepareIcon(float mouthX, int direction) {
    if (!surface_ || !owner_ || mouthX < 1.f || mouthX > 16384.f || (direction != -1 && direction != 1)) return false;
    iconPending_ = SendBackground(bridge_, BackgroundPrepareIcon, reinterpret_cast<WPARAM>(owner_),
                                  static_cast<LPARAM>(std::lround(mouthX)) * direction, 25);
    return iconPending_;
}

TaskbarIconState TaskbarBackground::IconState() const {
    if (!iconPending_ || !bridge_ || !owner_) return TaskbarIconState::Unavailable;
    DWORD_PTR value{};
    if (SendMessageTimeoutW(bridge_, BackgroundIconStatus, reinterpret_cast<WPARAM>(owner_), 0,
                            SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 12, &value) &&
        value <= static_cast<unsigned>(TaskbarIconState::Ready)) return static_cast<TaskbarIconState>(value);
    return TaskbarIconState::Unavailable;
}

void TaskbarBackground::ReleaseIcon() {
    if (!iconPending_) return;
    if (bridge_ && owner_) PostMessageW(bridge_, BackgroundReleaseIcon, reinterpret_cast<WPARAM>(owner_), 0);
    iconPending_ = false;
}

}
