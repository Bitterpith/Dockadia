#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace dockadia {

inline constexpr float SceneHeight = 48.f;
inline constexpr unsigned MaxSceneTextures = 16;
inline constexpr unsigned MaxSceneSprites = 32;
inline constexpr unsigned MaxSceneLights = 24;

struct SceneSprite {
    std::uint32_t texture, sourceX, sourceY, sourceWidth, sourceHeight, flip;
    float x, y, width, height;
    float opacity{1.f};
    float angle{};
    bool operator==(const SceneSprite&) const = default;
};

enum class TaskbarIconPhase : std::uint32_t { None, Flight, Hidden, Restore };

struct TaskbarIconCue {
    TaskbarIconPhase phase{};
    float progress{}, mouthX{}, mouthY{};
    bool operator==(const TaskbarIconCue&) const = default;
};

enum class SceneLightKind : std::uint32_t { Beat, Idle };

inline constexpr unsigned SceneLightDurationMs(SceneLightKind kind) {
    return kind == SceneLightKind::Idle ? 1050u : 430u;
}

struct SceneLight {
    std::uint64_t started{};
    float x{}, y{};
    std::uint32_t color{};
    SceneLightKind kind{};
    bool operator==(const SceneLight&) const = default;
};

struct SceneFrame {
    float width{};
    std::uint32_t count{};
    std::array<SceneSprite, MaxSceneSprites> sprites{};
    TaskbarIconCue icon{};
    // The last foregroundCount sprites are composited above the taskbar controls.
    std::uint32_t foregroundCount{};
    // A sparse set of lights using the alpha mask in texture slot zero.
    float lightSize{};
    std::array<SceneLight, MaxSceneLights> lights{};
};

struct SpriteClip {
    unsigned texture, y, width, height, columns, frames;
    float fps, anchorX, anchorY, pixelsPerDip;
    bool loop;
};

inline void DrawClip(SceneFrame& frame, const SpriteClip& clip, float time, float x, float y,
                     float scale = 1.f, bool flip = false) {
    if (frame.count == frame.sprites.size()) return;
    const auto tick = static_cast<unsigned>(std::max(0.f, time) * clip.fps);
    const auto index = clip.loop ? tick % clip.frames : std::min(tick, clip.frames - 1);
    const float unit = scale / clip.pixelsPerDip;
    frame.sprites[frame.count++] = {clip.texture, index % clip.columns * clip.width,
        clip.y + index / clip.columns * clip.height, clip.width, clip.height, flip ? 1u : 0u,
        x - (flip ? clip.width - clip.anchorX : clip.anchorX) * unit,
        y - clip.anchorY * unit, clip.width * unit, clip.height * unit};
}

}
