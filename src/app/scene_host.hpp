#pragma once

#include "rendering/scene.hpp"
#include "taskbar/background.hpp"

#include <chrono>
#include <memory>
#include <optional>
#include <vector>

namespace dockadia {

class SceneHost {
public:
    void Select(std::unique_ptr<Scene> scene);
    explicit operator bool() const { return scene_ != nullptr; }
    unsigned FrameIntervalMs() const { return scene_->FrameIntervalMs(); }
    bool Refresh(TaskbarBackground& background, HWND owner, HWND taskbar, const SceneLayout& layout,
                 bool visible, bool playing, bool verify);
    bool Tick(TaskbarBackground& background);
    void ResetFrameClock() { lastTick_.reset(); }
    bool Interact() { return playing_ && scene_->Interact(); }
    bool SamplesDesktop() const { return scene_ && scene_->SamplesDesktop(); }
    bool IsApplied(const TaskbarBackground& background) const {
        return background.HasSurface(generation_) && texturesReady_;
    }

private:
    void SetPlaying(bool playing);
    void Pause(TaskbarBackground& background);
    std::span<const std::uint32_t> PaintPixels(bool required, bool motionBase);
    bool LoadTextures(TaskbarBackground& background, HWND owner);

    std::unique_ptr<Scene> scene_;
    std::uint32_t generation_{};
    ULONGLONG nextControls_{}, nextCheck_{};
    SceneLayout layout_{};
    std::vector<std::uint32_t> pixels_;
    SceneFrame lastFrame_{};
    std::optional<std::chrono::steady_clock::time_point> lastTick_;
    bool pixelsDirty_{true}, texturesReady_{}, playing_{}, sentFrame_{};
};

}
