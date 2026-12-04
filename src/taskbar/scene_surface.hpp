#pragma once

#include "background_protocol.hpp"

#include <cstddef>
#include <cstring>
#include <cwchar>
#include <new>
#include <span>
#include <utility>

namespace dockadia {

inline constexpr unsigned SurfacePixels = 1;
inline constexpr unsigned SurfaceSprites = 2;

// One slot holds the latest complete update for each part of the scene.
// Both processes only hold the interlocked gate while copying bytes.
class SceneSurface {
public:
    SceneSurface() = default;
    SceneSurface(const SceneSurface&) = delete;
    SceneSurface& operator=(const SceneSurface&) = delete;
    SceneSurface(SceneSurface&& other) noexcept { Swap(other); }
    SceneSurface& operator=(SceneSurface&& other) noexcept {
        if (this != &other) {
            Reset();
            Swap(other);
        }
        return *this;
    }
    ~SceneSurface() { Reset(); }

    static bool ValidSize(int width, int height) {
        return width > 0 && height > 0 && static_cast<unsigned>(std::max(width,height)) <= BackgroundMaxWidth &&
            static_cast<unsigned>(std::min(width,height)) <= BackgroundMaxHeight;
    }

    bool Create(DWORD process, const SceneSurfaceInfo& info, bool legacy = false) {
        if (state_ || !Valid(info)) return false;
        wchar_t name[80]{};
        Name(name, process, info.id, legacy);
        const auto bytes = Size(info, legacy);
        const auto mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
            static_cast<DWORD>(bytes), name);
        if (!mapping) return false;
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(mapping);
            return false;
        }
        if (!Map(mapping, info, legacy)) return false;
        ::new (state_) SharedFlags{};
        return true;
    }

    bool Open(DWORD process, const SceneSurfaceInfo& info) {
        if (state_ || !Valid(info)) return false;
        wchar_t name[80]{};
        Name(name, process, info.id, false);
        const auto mapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
        return mapping && Map(mapping, info, false);
    }

    explicit operator bool() const { return state_ != nullptr; }
    const SceneSurfaceInfo& Info() const { return info_; }

    bool Write(std::span<const std::uint32_t> pixels, const SceneFrame* sprites = nullptr) {
        if (!state_ || (!pixels.empty() && pixels.size_bytes() != PixelBytes(info_)) || !TryLock()) return false;
        if (!pixels.empty()) {
            std::memcpy(pixels_, pixels.data(), pixels.size_bytes());
            state_->dirty |= SurfacePixels;
        }
        if (sprites) {
            std::memcpy(frame_, sprites, sizeof(SceneFrame));
            state_->dirty |= SurfaceSprites;
        }
        Unlock();
        return true;
    }

    bool Notify(HWND bridge, HWND owner) {
        if (InterlockedExchange(&state_->queued, 1)) return true;
        if (PostMessageW(bridge, BackgroundPresent, reinterpret_cast<WPARAM>(owner),
                         static_cast<LPARAM>(info_.id))) return true;
        InterlockedExchange(&state_->queued, 0);
        return false;
    }

    unsigned Read(std::span<std::byte> pixels, SceneFrame& sprites) {
        // Clear the notification first. A producer already writing will post again when done.
        InterlockedExchange(&state_->queued, 0);
        if (!TryLock()) return 0;
        const auto dirty = std::exchange(state_->dirty, 0u);
        if ((dirty & SurfacePixels) && pixels.size() == PixelBytes(info_)) {
            std::memcpy(pixels.data(), pixels_, pixels.size());
        }
        if (dirty & SurfaceSprites) std::memcpy(&sprites, frame_, sizeof(SceneFrame));
        Unlock();
        return dirty;
    }

    void Reset() {
        if (state_) UnmapViewOfFile(std::exchange(state_, nullptr));
        if (mapping_) CloseHandle(std::exchange(mapping_, nullptr));
        frame_ = pixels_ = nullptr;
        info_ = {};
    }

private:
    struct SharedFlags {
        volatile LONG busy{}, queued{};
        unsigned dirty{};
    };
    // Keep the pixel offset used by v16, whose retired light commands followed the sprites.
    // Fresh mappings are zero-filled, so older extensions see those commands as inactive.
    struct SharedState {
        SharedFlags flags{};
        std::uint32_t alignmentPadding{};
        SceneFrame sprites{};
        std::byte reserved[580]{};
    };
    static_assert(sizeof(SharedFlags) == 12 && sizeof(SceneFrame) == 1564);
    static_assert(offsetof(SharedState, sprites) == 16 && sizeof(SharedState) == 2160);

    static bool Valid(const SceneSurfaceInfo& info) {
        return info.id && info.scene && info.width && info.height && info.edge <= TaskbarEdge::Right &&
            (Vertical(info.edge) ? info.height : info.width) <= BackgroundMaxWidth &&
            (Vertical(info.edge) ? info.width : info.height) <= BackgroundMaxHeight;
    }

    static std::size_t PixelBytes(const SceneSurfaceInfo& info) {
        return static_cast<std::size_t>(info.width) * info.height * sizeof(std::uint32_t);
    }

    static std::size_t Size(const SceneSurfaceInfo& info, bool legacy) {
        return PixelOffset(legacy) + PixelBytes(info);
    }

    static constexpr std::size_t PixelOffset(bool legacy) {
        return legacy ? sizeof(SharedFlags) + sizeof(SceneFrame) : sizeof(SharedState);
    }

    static void Name(wchar_t (&name)[80], DWORD process, std::uint64_t id, bool legacy) {
        swprintf_s(name, L"Local\\Dockadia.Scene.%u.%lu.%llu", legacy ? 15u : 16u, process,
                   static_cast<unsigned long long>(id));
    }

    bool Map(HANDLE mapping, const SceneSurfaceInfo& info, bool legacy) {
        state_ = static_cast<SharedFlags*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, Size(info, legacy)));
        if (!state_) {
            CloseHandle(mapping);
            return false;
        }
        frame_ = reinterpret_cast<std::byte*>(state_) + (legacy ? sizeof(SharedFlags) : offsetof(SharedState, sprites));
        pixels_ = reinterpret_cast<std::byte*>(state_) + PixelOffset(legacy);
        mapping_ = mapping;
        info_ = info;
        return true;
    }

    bool TryLock() { return InterlockedCompareExchange(&state_->busy, 1, 0) == 0; }
    void Unlock() { InterlockedExchange(&state_->busy, 0); }

    void Swap(SceneSurface& other) {
        std::swap(mapping_, other.mapping_);
        std::swap(state_, other.state_);
        std::swap(frame_, other.frame_);
        std::swap(pixels_, other.pixels_);
        std::swap(info_, other.info_);
    }

    HANDLE mapping_{};
    SharedFlags* state_{};
    std::byte* frame_{};
    std::byte* pixels_{};
    SceneSurfaceInfo info_{};
};

}
