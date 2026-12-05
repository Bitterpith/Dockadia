#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <ocidl.h>
#include <oleauto.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>
#include <xamlom.h>

#include "scene_surface.hpp"
#include "taskbar_windows.hpp"

#undef GetCurrentTime
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include "scene_visuals.hpp"
#include "taskbar_icons.hpp"
#include "tray_foreground.hpp"
#include <numbers>

#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <mutex>
#include <string_view>
#include <vector>

namespace {
namespace xaml = winrt::Windows::UI::Xaml;
using winrt::Windows::Foundation::IInspectable;
using xaml::Shapes::Rectangle;
using xaml::Media::Brush;
using xaml::Media::ImageBrush;

HINSTANCE module{};
constexpr UINT_PTR TrayTimer = 8092;
constexpr UINT TrayFrameMs = 33;
constexpr UINT TrayIdleMs = 400;
constexpr UINT_PTR IconWatchdog = 8091;

struct VisualElementStrings {
    const VisualElement& element;
    ~VisualElementStrings() {
        SysFreeString(element.Name);
        SysFreeString(element.Type);
        SysFreeString(element.SrcInfo.FileName);
        SysFreeString(element.SrcInfo.Hash);
    }
};

struct BackgroundShape {
    void Hide() {
        RestoreImage();
        if (!element) {
            return;
        }
        auto visual = hidden ? hidden : xaml::Hosting::ElementCompositionPreview::GetElementVisual(element);
        if (visual.IsVisible()) {
            // Hide the decorative visual without touching XAML layout or its theme bindings.
            visual.IsVisible(false);
            hidden = std::move(visual);
        }
    }

    void SetImage(const ImageBrush& brush) {
        Show();
        const auto rectangle = element.as<Rectangle>();
        const auto current = rectangle.Fill();
        if (current != brush) {
            if (!image || current != image) {
                originalFill = current;
            }
            rectangle.Fill(brush);
        }
        image = brush;
    }

    void Restore() {
        RestoreImage();
        Show();
    }

    void RestoreImage() {
        if (image) {
            const auto rectangle = element.as<Rectangle>();
            if (rectangle.Fill() == image) {
                rectangle.Fill(originalFill);
            }
            image = nullptr;
            originalFill = nullptr;
        }
    }

    void Show() {
        if (!hidden) {
            return;
        }
        hidden.IsVisible(true);
        hidden = nullptr;
    }

    InstanceHandle handle{};
    xaml::FrameworkElement element{nullptr};
    winrt::Windows::UI::Composition::Visual hidden{nullptr};
    ImageBrush image{nullptr};
    Brush originalFill{nullptr};
};

class BackgroundTarget : public std::enable_shared_from_this<BackgroundTarget> {
public:
    explicit BackgroundTarget(HWND taskbar) : taskbar_(taskbar) {}

    static std::shared_ptr<BackgroundTarget> FromWindow(HWND window) {
        if (GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId()) return {};
        wchar_t type[64]{};
        if (!GetClassNameW(window, type, ARRAYSIZE(type)) ||
            std::wstring_view(type) != dockadia::BackgroundWindow) return {};
        const auto pointer = reinterpret_cast<std::shared_ptr<BackgroundTarget>*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        return pointer ? *pointer : nullptr;
    }

    static std::shared_ptr<BackgroundTarget> ForTaskbar(HWND taskbar) {
        const auto window = static_cast<HWND>(GetPropW(taskbar, dockadia::BackgroundEndpoint));
        if (auto target = FromWindow(window)) return target;
        auto target = std::make_shared<BackgroundTarget>(taskbar);
        if (!target->CreateControlWindow(target)) return {};
        return target;
    }

    HWND Control() const { return control_; }

    void SetShape(InstanceHandle source, unsigned index, InstanceHandle handle, const xaml::FrameworkElement& element) {
        if (sourceHandle_ != source) {
            SurfaceLost();
            RestoreBackground();
            shapes_ = {};
            sourceHandle_ = source;
        }
        auto& shape = shapes_[index];
        if (shape.handle == handle) return;
        if (!index) SurfaceLost();
        shape.Restore();
        shape = {handle, element};
        nextMetrics_ = 0;
        if (!activeImage_) return;
        if (!index) shape.SetImage(activeImage_);
        else shape.Hide();
    }

    void Remove(InstanceHandle source, InstanceHandle handle) {
        if (source != sourceHandle_) return;
        if (source == handle) {
            DestroyWindow(control_);
            return;
        }
        for (auto& shape : shapes_) {
            if (shape.handle != handle) continue;
            if (&shape == &shapes_[0]) SurfaceLost();
            shape.Restore();
            shape = {};
            nextMetrics_ = 0;
        }
    }

private:
    static LRESULT CALLBACK WatchTaskbar(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                         UINT_PTR id, DWORD_PTR) noexcept {
        if (message == WM_NCDESTROY) {
            RemoveWindowSubclass(window, WatchTaskbar, id);
            PostMessageW(reinterpret_cast<HWND>(id), WM_CLOSE, 0, 0);
        }
        return DefSubclassProc(window, message, wparam, lparam);
    }

    bool CreateControlWindow(std::shared_ptr<BackgroundTarget>& target) {
        WNDCLASSW window{};
        window.hInstance = module;
        window.lpfnWndProc = WindowProc;
        window.lpszClassName = dockadia::BackgroundWindow;
        RegisterClassW(&window);
        const auto control = CreateWindowExW(0, window.lpszClassName, nullptr, 0, 0, 0, 0, 0,
                                             HWND_MESSAGE, nullptr, module, &target);
        if (!control) return false;
        if (SetPropW(taskbar_, dockadia::BackgroundEndpoint, control) &&
            SetWindowSubclass(taskbar_, WatchTaskbar, reinterpret_cast<UINT_PTR>(control), 0)) return true;
        DestroyWindow(control);
        return false;
    }

    const dockadia::TaskbarMetrics& Metrics(dockadia::TaskbarEdge edge) {
        const auto now = GetTickCount64();
        if (now >= nextMetrics_ || edge != metricsEdge_) {
            metricsEdge_ = edge;
            metrics_ = dockadia::ReadTaskbarMetrics(shapes_[0].element,edge);
            nextMetrics_ = now + 780;
        }
        return metrics_;
    }

    bool WatchOwner(HWND owner) {
        if (owner == owner_) {
            return owner != nullptr;
        }
        wchar_t name[64]{};
        DWORD process{};
        if (!GetClassNameW(owner, name, ARRAYSIZE(name)) || std::wstring_view(name) != dockadia::PreviewWindow ||
            !GetWindowThreadProcessId(owner, &process)) {
            return false;
        }
        winrt::handle lifetime{OpenProcess(SYNCHRONIZE, FALSE, process)};
        if (!lifetime) {
            return false;
        }
        HANDLE wait{};
        if (!RegisterWaitForSingleObject(&wait, lifetime.get(), OwnerExited, control_, INFINITE,
                                         WT_EXECUTEONLYONCE)) {
            return false;
        }
        StopWatchingOwner();
        wait_ = wait;
        owner_ = owner;
        ownerProcess_ = std::move(lifetime);
        return true;
    }

    void RestoreBackground() noexcept {
        KillTimer(control_, TrayTimer);
        trayInterval_ = 0;
        trayForeground_.Reset();
        ReleaseIcon();
        StopWatchingOwner();
        try { scene_.Clear(); } catch (...) {}
        activeImage_ = nullptr;
        activePixels_ = {};
        activeBitmap_ = nullptr;
        surface_.Reset();
        for (auto& shape : shapes_) {
            try { shape.Restore(); } catch (...) {}
        }
    }

    bool MountSurface(HWND owner, const COPYDATASTRUCT& packet) {
        if (!shapes_[0].element || packet.cbData != sizeof(dockadia::SceneSurfaceInfo)) return false;
        dockadia::SceneSurfaceInfo info{};
        std::memcpy(&info, packet.lpData, sizeof(info));
        if (owner == owner_ && surface_ && info.id <= surface_.Info().id) return info.id == surface_.Info().id;

        DWORD process{};
        dockadia::SceneSurface next;
        if (!GetWindowThreadProcessId(owner, &process) || !next.Open(process, info)) return false;
        xaml::Media::Imaging::WriteableBitmap bitmap(static_cast<int>(info.width), static_cast<int>(info.height));
        const auto buffer = bitmap.PixelBuffer();
        const auto byteCount = static_cast<std::size_t>(info.width) * info.height * sizeof(std::uint32_t);
        if (buffer.Capacity() < byteCount) return false;
        const std::span pixels{reinterpret_cast<std::byte*>(buffer.data()), byteCount};
        dockadia::SceneFrame frame{};
        if (!(next.Read(pixels, frame) & dockadia::SurfacePixels)) return false;
        bitmap.Invalidate();
        ImageBrush brush;
        brush.ImageSource(bitmap);
        brush.Stretch(xaml::Media::Stretch::Fill);
        const bool replaceScene = owner != owner_ || !surface_ || info.scene != surface_.Info().scene;
        if (!WatchOwner(owner)) return false;
        ReleaseIcon();
        if (replaceScene) scene_.Clear();
        shapes_[0].SetImage(brush);
        surface_ = std::move(next);
        activeBitmap_ = std::move(bitmap);
        activePixels_ = pixels;
        activeImage_ = std::move(brush);
        TrayPixelsChanged();
        HideBorders();
        return true;
    }

    void SetTrayInterval(UINT interval) {
        if (interval != trayInterval_ && SetTimer(control_, TrayTimer, interval, nullptr))
            trayInterval_ = interval;
    }

    void TrayPixelsChanged() {
        trayPixelsChanged_ = true;
        if (!trayForeground_.HighContrast()) {
            // Allow the last foreground transition to finish after the pixels settle.
            trayActiveUntil_ = GetTickCount64() + 750;
            SetTrayInterval(TrayFrameMs);
        } else {
            SetTrayInterval(TrayIdleMs);
        }
    }

    void HideBorders() {
        for (std::size_t slot = 1; slot < shapes_.size(); ++slot) shapes_[slot].Hide();
    }

    void SurfaceLost() {
        KillTimer(control_, TrayTimer);
        trayInterval_ = 0;
        trayForeground_.Reset();
        ReleaseIcon();
        scene_.Clear();
        if (surface_ && owner_)
            PostMessageW(owner_, dockadia::BackgroundSurfaceLost, static_cast<WPARAM>(surface_.Info().id), 0);
    }

    void Present(HWND owner, std::uint64_t id) {
        if (owner != owner_ || !surface_ || surface_.Info().id != id) return;
        dockadia::SceneFrame frame{};
        const auto dirty = surface_.Read(activePixels_, frame);
        if (dirty & dockadia::SurfacePixels) {
            activeBitmap_.Invalidate();
            TrayPixelsChanged();
        }
        if (dirty & dockadia::SurfaceSprites) {
            const auto result = scene_.Present(frame, surface_.Info().edge);
            if (result == dockadia::BackgroundReply::Applied) DrawIcon(frame.icon);
            if (result == dockadia::BackgroundReply::Detached) SurfaceLost();
        }
    }

    void StopWatchingOwner() {
        if (wait_) {
            UnregisterWaitEx(wait_, INVALID_HANDLE_VALUE);
            wait_ = nullptr;
        }
        ownerProcess_.close();
        owner_ = nullptr;
    }

    static void CALLBACK OwnerExited(void* control, BOOLEAN) noexcept {
        PostMessageW(static_cast<HWND>(control), dockadia::BackgroundOwnerExited, 0, 0);
    }

    bool PrepareIcon(LPARAM directionAndMouth) {
        if (icon_.image || !shapes_[0].element || !directionAndMouth ||
            directionAndMouth < -16384 || directionAndMouth > 16384) return false;
        icon_ = dockadia::FindTaskbarIcon(shapes_[0].element,
            std::abs(static_cast<float>(directionAndMouth)), directionAndMouth < 0 ? -1 : 1,
            lastIcon_.get(), surface_.Info().edge);
        if (!icon_.image) return false;
        iconDeadline_ = GetTickCount64() + 6500;
        if (!SetTimer(control_, IconWatchdog, 200, nullptr)) {
            ReleaseIcon();
            return false;
        }
        CaptureIcon(++iconSerial_, icon_.image);
        return true;
    }

    winrt::fire_and_forget CaptureIcon(unsigned serial, xaml::Controls::Image image) {
        const auto lifetime = shared_from_this();
        try {
            xaml::Media::Imaging::RenderTargetBitmap bitmap;
            co_await bitmap.RenderAsync(image, 64, 64);
            const auto pixels = co_await bitmap.GetPixelsAsync();
            const auto width = bitmap.PixelWidth(), height = bitmap.PixelHeight();
            if (serial != iconSerial_) co_return;
            if (width <= 0 || height <= 0 || pixels.Length() != static_cast<unsigned>(width * height * 4) ||
                !dockadia::StillTaskbarIcon(icon_, shapes_[0].element, surface_.Info().edge)) {
                ReleaseIcon();
                co_return;
            }
            const auto first = pixels.data(), end = first + pixels.Length();
            unsigned opaque = 0;
            for (auto alpha = first + 3; alpha < end; alpha += 4) opaque += *alpha >= 32;
            if (opaque < static_cast<unsigned>(width * height / 16)) {
                ReleaseIcon();
                co_return;
            }
            using namespace winrt::Windows::Graphics::Imaging;
            winrt::Windows::Storage::Streams::InMemoryRandomAccessStream stream;
            auto encoder = co_await BitmapEncoder::CreateAsync(BitmapEncoder::PngEncoderId(), stream);
            encoder.SetPixelData(BitmapPixelFormat::Bgra8, BitmapAlphaMode::Premultiplied,
                width, height, 96, 96, {first, end});
            co_await encoder.FlushAsync();
            if (serial != iconSerial_) co_return;
            stream.Seek(0);
            iconSurface_ = xaml::Media::LoadedImageSurface::StartLoadFromStream(stream);
            iconSurface_.LoadCompleted([weak = weak_from_this(), serial](auto&&, auto&& args) {
                if (const auto self = weak.lock(); self && serial == self->iconSerial_) {
                    self->iconReady_ = args.Status() == xaml::Media::LoadedImageSourceLoadStatus::Success;
                    if (!self->iconReady_) self->ReleaseIcon();
                }
            });
        } catch (...) {
            if (serial == iconSerial_) ReleaseIcon();
        }
    }

    dockadia::TaskbarIconState IconStatus() {
        if (icon_.image && (GetTickCount64() >= iconDeadline_ ||
            !dockadia::StillTaskbarIcon(icon_, shapes_[0].element, surface_.Info().edge))) ReleaseIcon();
        if (!icon_.image) return dockadia::TaskbarIconState::Unavailable;
        return iconReady_ ? dockadia::TaskbarIconState::Ready : dockadia::TaskbarIconState::Pending;
    }

    void DrawIcon(const dockadia::TaskbarIconCue& cue) {
        using dockadia::TaskbarIconPhase;
        if (cue.phase == TaskbarIconPhase::None || IconStatus() != dockadia::TaskbarIconState::Ready) return;
        if (!std::isfinite(cue.progress) || cue.progress < 0.f || cue.progress > 1.f ||
            !std::isfinite(cue.mouthX) || !std::isfinite(cue.mouthY)) {
            ReleaseIcon();
            return;
        }
        if (!iconVisual_) {
            iconVisual_ = xaml::Hosting::ElementCompositionPreview::GetElementVisual(icon_.image);
            iconOriginalOpacity_ = iconVisual_.Opacity();
            iconWrittenOpacity_ = iconOriginalOpacity_;
            if (iconOriginalOpacity_ < .05f) {
                ReleaseIcon();
                return;
            }
            lastIcon_ = winrt::make_weak(icon_.button);
        } else if (std::abs(iconVisual_.Opacity() - iconWrittenOpacity_) >= .002f) {
            ReleaseIcon();
            return;
        }
        const float t = cue.progress;
        iconWrittenOpacity_ = cue.phase == TaskbarIconPhase::Restore ? iconOriginalOpacity_ * t : 0.f;
        iconVisual_.Opacity(iconWrittenOpacity_);
        if (cue.phase == TaskbarIconPhase::Flight) {
            const float scale = 1.f - .94f * t;
            const float opacity = 1.f - std::clamp((t - .80f) / .20f, 0.f, 1.f);
            scene_.DrawTaskbarIcon(iconSurface_,
                std::lerp(icon_.x, cue.mouthX, t), std::lerp(icon_.y, cue.mouthY, t),
                icon_.width * scale, icon_.height * scale, t * std::numbers::pi_v<float> * 3.f, opacity);
        } else {
            scene_.DrawTaskbarIcon(nullptr, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f);
        }
    }

    void ReleaseIcon() noexcept {
        ++iconSerial_;
        KillTimer(control_, IconWatchdog);
        try {
            if (iconVisual_ && std::abs(iconVisual_.Opacity() - iconWrittenOpacity_) < .002f)
                iconVisual_.Opacity(iconOriginalOpacity_);
            scene_.ReleaseTaskbarIcon();
        } catch (...) {}
        icon_ = {};
        iconVisual_ = nullptr;
        iconSurface_ = nullptr;
        iconReady_ = false;
    }

    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept try {
        if (message == WM_NCCREATE) {
            const auto create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
            const auto target = static_cast<std::shared_ptr<BackgroundTarget>*>(create->lpCreateParams);
            auto lifetime = std::make_unique<std::shared_ptr<BackgroundTarget>>(*target);
            (*lifetime)->control_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(lifetime.release()));
        }
        const auto handle = reinterpret_cast<std::shared_ptr<BackgroundTarget>*>(
            GetWindowLongPtrW(window, GWLP_USERDATA));
        const auto self = handle ? *handle : nullptr;
        if (self) {
            const auto owner = reinterpret_cast<HWND>(wparam);
            if (message == dockadia::BackgroundRestore) {
                if (owner == self->owner_) self->RestoreBackground();
                return TRUE;
            }
            if (message == dockadia::BackgroundPresent) {
                self->Present(owner, static_cast<std::uint64_t>(lparam));
                return 0;
            }
            if (message == WM_COPYDATA) {
                const auto packet = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
                if (!packet || !packet->lpData) return FALSE;
                if (packet->dwData == dockadia::BackgroundSurfaceData) return self->MountSurface(owner, *packet);
                if (self->owner_ != owner || !self->activeImage_) return FALSE;
                if (packet->dwData == dockadia::SceneTextureData &&
                    packet->cbData >= sizeof(dockadia::SceneTextureHeader) &&
                    packet->cbData <= sizeof(dockadia::SceneTextureHeader) + dockadia::MaxTextureBytes) {
                    dockadia::SceneTextureHeader header{};
                    std::memcpy(&header, packet->lpData, sizeof(header));
                    return self->scene_.SetTexture(self->shapes_[0].element, owner, header,
                        static_cast<const BYTE*>(packet->lpData) + sizeof(header),
                        packet->cbData - static_cast<UINT>(sizeof(header)));
                }
                return FALSE;
            }
            if (message == dockadia::BackgroundClearScene && owner == self->owner_) {
                self->ReleaseIcon();
                self->scene_.Clear();
                return TRUE;
            }
            if (message == WM_TIMER && wparam == TrayTimer && self->surface_ && self->owner_) {
                const auto& info = self->surface_.Info();
                self->trayForeground_.Update(self->shapes_[0].element, self->activePixels_,
                    info.width, info.height, self->trayPixelsChanged_);
                self->trayPixelsChanged_ = false;
                if (self->trayForeground_.HighContrast() || GetTickCount64() >= self->trayActiveUntil_)
                    self->SetTrayInterval(TrayIdleMs);
                return 0;
            }
            if (message == WM_TIMER && wparam == IconWatchdog) {
                self->IconStatus();
                return 0;
            }
            if (owner == self->owner_ && self->activeImage_) {
                if (message == dockadia::BackgroundAppRange) {
                    const auto range = self->Metrics(self->surface_.Info().edge).apps;
                    return MAKELRESULT(std::lround(range.left), std::lround(range.right));
                }
                if (message == dockadia::BackgroundPrepareIcon) return self->PrepareIcon(lparam);
                if (message == dockadia::BackgroundIconStatus) return static_cast<LRESULT>(self->IconStatus());
                if (message == dockadia::BackgroundReleaseIcon) { self->ReleaseIcon(); return TRUE; }
            }
            if (message == dockadia::BackgroundControlLayout && IsWindow(owner) &&
                (!self->owner_ || self->owner_ == owner)) {
                if (lparam < 0 || lparam > static_cast<LPARAM>(dockadia::TaskbarEdge::Right)) return 0;
                const auto& metrics = self->Metrics(static_cast<dockadia::TaskbarEdge>(lparam));
                if (!metrics.ready) return 0;
                const auto& controls = metrics.controls;
                const auto word = [](float value) {
                    return static_cast<std::uint64_t>(std::clamp(std::lround(value), 0l, 65535l));
                };
                return static_cast<LRESULT>(word(controls.leadingEnd) | (word(controls.trayStart) << 16) |
                                            (word(controls.entranceStart) << 32) | dockadia::BackgroundControlsReady);
            }
            if (message == dockadia::BackgroundHasImage) {
                const auto& fill = self->shapes_[0];
                const bool attached = self->owner_ == owner && self->activeImage_ && fill.element &&
                                      fill.element.as<Rectangle>().Fill() == self->activeImage_;
                if (attached) self->HideBorders();
                return static_cast<LRESULT>(attached ? dockadia::BackgroundReply::Applied
                                                     : dockadia::BackgroundReply::Detached);
            }
            if (message == dockadia::BackgroundOwnerExited && self->ownerProcess_ &&
                WaitForSingleObject(self->ownerProcess_.get(), 0) == WAIT_OBJECT_0) {
                self->RestoreBackground();
                return 0;
            }
            if (message == WM_NCDESTROY) {
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                delete handle;
                if (GetPropW(self->taskbar_, dockadia::BackgroundEndpoint) == window) {
                    RemovePropW(self->taskbar_, dockadia::BackgroundEndpoint);
                    RemoveWindowSubclass(self->taskbar_, WatchTaskbar, reinterpret_cast<UINT_PTR>(window));
                }
                if (self->surface_ && self->owner_)
                    PostMessageW(self->owner_, dockadia::BackgroundSurfaceLost,
                                 static_cast<WPARAM>(self->surface_.Info().id), 0);
                self->RestoreBackground();
                self->control_ = nullptr;
            }
        }
        return DefWindowProcW(window, message, wparam, lparam);
    } catch (...) {
        return 0;
    }

    std::array<BackgroundShape, 3> shapes_; // fill, page-side stroke, screen-side stroke
    dockadia::TrayForeground trayForeground_;
    bool trayPixelsChanged_{};
    UINT trayInterval_{};
    ULONGLONG trayActiveUntil_{};
    dockadia::TaskbarMetrics metrics_;
    ULONGLONG nextMetrics_{};
    dockadia::TaskbarEdge metricsEdge_{};
    dockadia::SceneVisuals scene_;
    dockadia::TaskbarIcon icon_;
    winrt::weak_ref<xaml::FrameworkElement> lastIcon_;
    winrt::Windows::UI::Composition::Visual iconVisual_{nullptr};
    xaml::Media::LoadedImageSurface iconSurface_{nullptr};
    float iconOriginalOpacity_{}, iconWrittenOpacity_{};
    unsigned iconSerial_{};
    ULONGLONG iconDeadline_{};
    bool iconReady_{};
    dockadia::SceneSurface surface_;
    xaml::Media::Imaging::WriteableBitmap activeBitmap_{nullptr};
    std::span<std::byte> activePixels_;
    ImageBrush activeImage_{nullptr};
    InstanceHandle sourceHandle_{};
    HWND taskbar_{};
    HWND control_{};
    HWND owner_{};
    HANDLE wait_{};
    winrt::handle ownerProcess_;
};

// A diagnostics session can report multiple XAML islands. Only the HWND and
// handles cross threads. Each bridge and its visuals live on the island's UI thread.
struct BackgroundSite : winrt::implements<BackgroundSite, IObjectWithSite, IVisualTreeServiceCallback2, winrt::non_agile> {
    HRESULT STDMETHODCALLTYPE SetSite(IUnknown* site) noexcept override try {
        if (!site) {
            std::vector<Root> roots;
            {
                std::lock_guard guard(lock_);
                closed_ = true;
                roots.swap(roots_);
            }
            for (const auto& root : roots) {
                if (root.control) PostMessageW(root.control, WM_CLOSE, 0, 0);
            }
            return S_OK;
        }
        if (diagnostics_) return E_UNEXPECTED;
        winrt::com_ptr<IUnknown> object;
        object.copy_from(site);
        diagnostics_ = object.as<IXamlDiagnostics>();
        AddRef();
        if (!TrySubmitThreadpoolCallback(Subscribe, this, nullptr)) {
            const auto error = GetLastError();
            Release();
            return HRESULT_FROM_WIN32(error);
        }
        return S_OK;
    } catch (...) {
        return winrt::to_hresult();
    }

    HRESULT STDMETHODCALLTYPE GetSite(REFIID iid, void** result) noexcept override {
        return diagnostics_ ? static_cast<HRESULT>(diagnostics_.as(iid, result)) : E_FAIL;
    }

    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation, VisualElement element,
                                                  VisualMutationType mutation) noexcept override try {
        const VisualElementStrings strings{element};
        if (mutation == VisualMutationType::Remove) {
            Remove(element.Handle);
            return S_OK;
        }
        const std::wstring_view type{element.Type, SysStringLen(element.Type)};
        if (type == L"Windows.UI.Xaml.Hosting.DesktopWindowXamlSource") {
            std::lock_guard guard(lock_);
            if (!closed_ && std::ranges::find(roots_, element.Handle, &Root::source) == roots_.end())
                roots_.push_back({element.Handle, GetCurrentThreadId()});
            return S_OK;
        }
        const std::wstring_view name{element.Name, SysStringLen(element.Name)};
        const bool screenEdge = name == L"ScreenEdgeStroke";
        if (!screenEdge && (type != L"Windows.UI.Xaml.Shapes.Rectangle" ||
            (name != L"BackgroundFill" && name != L"BackgroundStroke"))) return S_OK;
        const auto shape = Inspect(element.Handle).try_as<xaml::FrameworkElement>();
        if (!shape || !HasAncestor(shape, screenEdge ? L"Taskbar.TaskbarFrame" : L"Taskbar.TaskbarBackground"))
            return S_OK;
        RegisterShape(shape, screenEdge ? 2u : (name == L"BackgroundFill" ? 0u : 1u), element.Handle);
        return S_OK;
    } catch (...) {
        return winrt::to_hresult();
    }

    HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override {
        return S_OK;
    }

private:
    struct Root {
        InstanceHandle source{};
        DWORD thread{};
        HWND control{};
        std::array<InstanceHandle, 3> shapes{};
    };

    static void CALLBACK Subscribe(PTP_CALLBACK_INSTANCE, void* context) noexcept {
        auto* self = static_cast<BackgroundSite*>(context);
        try {
            winrt::check_hresult(self->diagnostics_.as<IVisualTreeService>()->AdviseVisualTreeChange(self));
        } catch (...) {
            OutputDebugStringW(L"Dockadia: could not observe Explorer's XAML taskbar\n");
        }
        self->Release();
    }

    IInspectable Inspect(InstanceHandle handle) const {
        winrt::com_ptr<::IInspectable> object;
        winrt::check_hresult(diagnostics_->GetIInspectableFromHandle(handle, object.put()));
        return object.as<IInspectable>();
    }

    static bool HasAncestor(const xaml::FrameworkElement& element, std::wstring_view type) {
        for (auto parent = xaml::Media::VisualTreeHelper::GetParent(element); parent;
             parent = xaml::Media::VisualTreeHelper::GetParent(parent)) {
            if (std::wstring_view(winrt::get_class_name(parent)) == type) return true;
        }
        return false;
    }

    void RegisterShape(const xaml::FrameworkElement& element, unsigned slot, InstanceHandle handle) {
        const auto xamlRoot = element.XamlRoot();
        if (!xamlRoot) return;
        const DWORD thread = GetCurrentThreadId();
        std::vector<InstanceHandle> candidates;
        {
            std::lock_guard guard(lock_);
            if (closed_) return;
            for (const auto& root : roots_) {
                if (root.thread == thread) candidates.push_back(root.source);
            }
        }
        for (const auto source : candidates) {
            HWND island{};
            try {
                const auto object = Inspect(source).try_as<xaml::Hosting::DesktopWindowXamlSource>();
                if (!object) continue;
                const auto content = object.Content();
                if (!content || content.XamlRoot() != xamlRoot ||
                    FAILED(object.as<IDesktopWindowXamlSourceNative>()->get_WindowHandle(&island))) continue;
            } catch (const winrt::hresult_error&) {
                // Explorer can destroy an island between the source and shape notifications.
                continue;
            }
            const auto taskbar = GetAncestor(island, GA_ROOT);
            if (!dockadia::IsTaskbarWindow(taskbar) || GetWindowThreadProcessId(taskbar, nullptr) != thread) return;
            auto target = BackgroundTarget::ForTaskbar(taskbar);
            if (!target) return;
            {
                std::lock_guard guard(lock_);
                const auto root = std::ranges::find(roots_, source, &Root::source);
                if (root != roots_.end() && !closed_) {
                    root->control = target->Control();
                    root->shapes[slot] = handle;
                } else {
                    PostMessageW(target->Control(), WM_CLOSE, 0, 0);
                    return;
                }
            }
            target->SetShape(source, slot, handle, element);
            return;
        }
    }

    void Remove(InstanceHandle handle) {
        Root removed{};
        {
            std::lock_guard guard(lock_);
            const auto root = std::ranges::find_if(roots_, [&](const Root& item) {
                return item.source == handle || (item.control &&
                    std::ranges::find(item.shapes,handle) != item.shapes.end());
            });
            if (root == roots_.end()) return;
            removed = *root;
            if (root->source == handle) roots_.erase(root);
        }
        if (const auto target = BackgroundTarget::FromWindow(removed.control))
            target->Remove(removed.source, handle);
    }

    winrt::com_ptr<IXamlDiagnostics> diagnostics_;
    std::mutex lock_;
    std::vector<Root> roots_;
    bool closed_{};
};

struct Factory : winrt::implements<Factory, IClassFactory> {
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** result) noexcept override try {
        *result = nullptr;
        if (outer) {
            return CLASS_E_NOAGGREGATION;
        }
        return winrt::make_self<BackgroundSite>().as(iid, result);
    } catch (...) {
        return winrt::to_hresult();
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL) noexcept override { return S_OK; }
};
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) {
        module = instance;
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID id, REFIID iid, void** result) try {
    *result = nullptr;
    if (id != dockadia::BackgroundSiteId) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    return winrt::make_self<Factory>().as(iid, result);
} catch (...) {
    return winrt::to_hresult();
}

STDAPI DllCanUnloadNow() { return S_FALSE; }
