#pragma once

#include <cstddef>
#include <span>

#include "scene_frame.hpp"
#include "../themes/beat_grid/beat_grid_style.hpp"
#include "taskbar_edge.hpp"

namespace dockadia {

// Earliest desktop capture after a tray menu closes. Used only on the UI thread.
inline std::uint64_t desktopSampleAfterMs{};

struct TaskbarControlLayout {
    float leadingEnd{}, trayStart{}, entranceStart{};
    bool operator==(const TaskbarControlLayout&) const = default;
};

struct SceneLayout {
    int pixelWidth{}, pixelHeight{};
    bool light{}, leftAligned{};
    TaskbarControlLayout controls{};
    int screenX{}, screenY{}, monitorTop{};
    std::uintptr_t taskbarWindow{};
    bool secondary{};
    unsigned dpi{96};
    TaskbarEdge edge{TaskbarEdge::Bottom};
    BeatGridStyle beatGridStyle{BeatGridStyle::ClassicFireworkPair};
    float Width() const { return static_cast<float>(pixelWidth) * SceneHeight / pixelHeight; }
    bool operator==(const SceneLayout&) const = default;
};

struct SceneAsset {
    unsigned resource, width, height;
    bool pixelated{};
    std::span<const std::byte> bytes{};
};

enum class TaskbarIconState { Unavailable, Pending, Ready };

struct TaskbarAppRange { float left{}, right{}; };

class TaskbarIconAccess {
public:
    virtual ~TaskbarIconAccess() = default;
    virtual TaskbarAppRange AppRange() = 0;
    virtual bool PrepareIcon(float mouthX, int direction) = 0;
    virtual TaskbarIconState IconState() const = 0;
    virtual void ReleaseIcon() = 0;
};

class Scene {
public:
    virtual ~Scene() = default;
    virtual bool Load() = 0;
    virtual void Paint(std::span<std::uint32_t> pixels, const SceneLayout& layout) const = 0;
    virtual bool PaintMotionBase(std::span<std::uint32_t>, const SceneLayout&) const { return false; }
    virtual std::span<const SceneAsset> Assets() const { return {}; }
    virtual bool TracksTaskbarControls() const { return false; }
    virtual bool RestoreStaticOnPause() const { return false; }
    virtual void SetPlaying(bool) {}
    virtual void SetLayout(const SceneLayout&) {}
    virtual void SetIconAccess(TaskbarIconAccess*) {}
    // Return true when the animation changed the pixels behind the taskbar controls.
    virtual bool Advance(float, SceneFrame&) { return false; }
    virtual bool NeedsFrame() const { return true; }
    virtual unsigned FrameIntervalMs() const { return 33; }
    virtual bool Interact() { return false; }
};

std::span<const std::byte> ResourceBytes(unsigned id);

}
