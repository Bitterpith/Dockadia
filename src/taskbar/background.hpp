#pragma once

#include <windows.h>

#include <cstdint>
#include <cstddef>
#include <optional>
#include <span>

#include "scene_surface.hpp"
#include "rendering/scene.hpp"

namespace dockadia {

bool TaskbarComponentMissing();

class TaskbarBackground : public TaskbarIconAccess {
public:
    bool Connect(HWND taskbar, HWND owner, TaskbarEdge edge);
    bool HasSurface(std::uint32_t scene) const { return surface_ && surface_.Info().scene == scene; }
    bool MatchesSurface(std::uint64_t id) const { return surface_ && surface_.Info().id == id; }
    bool HasSize(int width, int height, TaskbarEdge edge) const;
    BackgroundReply ImageStatus(HWND owner) const;
    bool Mount(HWND owner, std::uint32_t scene, int width, int height, TaskbarEdge edge, std::span<const std::uint32_t> pixels);
    bool Present(std::span<const std::uint32_t> pixels, const SceneFrame* sprites = nullptr);
    void ForgetSurface();
    bool SetTexture(HWND owner, unsigned index, const SceneAsset& asset, std::span<const std::byte> png);
    bool ClearScene(HWND owner) const;
    void Restore(HWND owner);
    std::optional<TaskbarControlLayout> ControlLayout(HWND owner, const SceneLayout& layout);
    TaskbarAppRange AppRange() override;
    bool PrepareIcon(float mouthX, int direction) override;
    TaskbarIconState IconState() const override;
    void ReleaseIcon() override;

private:
    HWND taskbar_{};
    HWND bridge_{};
    HWND owner_{};
    bool iconPending_{};
    bool legacyBridge_{};
    SceneSurface surface_;
};

}
