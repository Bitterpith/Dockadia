#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace dockadia {

inline constexpr float AquariumFloor = 44.3f;
inline constexpr float AquariumRibbonOffset = 40.f;
inline constexpr float AquariumHornwortPosition = .746f;
constexpr float AquariumShelterPosition(bool leftAligned) { return leftAligned ? .493f : .321f; }

struct AquariumStage {
    float left, width;
    constexpr float At(float fraction) const { return left + width * fraction; }
};

// Coordinates use the same 48-unit bar height as the animated sprites.
constexpr AquariumStage AquariumStageFor(float barWidth) {
    constexpr float maxWidth = 1920.f;
    const float width = std::min(barWidth, maxWidth);
    return {(barWidth - width) * .5f, width};
}

class WatercolorAquarium {
public:
    bool Load();
    void Paint(std::span<std::uint32_t> output, int width, int height, bool light, bool leftAligned) const;

private:
    static constexpr unsigned WaterWidth = 432;
    static constexpr unsigned WaterHeight = 112;
    static constexpr unsigned SpriteWidth = 256;
    static constexpr unsigned SpriteHeight = 160;

    struct Art {
        std::array<std::uint32_t, WaterWidth * WaterHeight> water;
        std::array<std::uint32_t, SpriteWidth * SpriteHeight> sprites;
    };
    std::shared_ptr<const Art> art_;
};

}
