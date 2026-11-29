#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "resources.h"
#include "watercolor.hpp"
#include "rendering/scene_frame.hpp"
#include "rendering/sprite_pixels.hpp"

#include <algorithm>
#include <cmath>

namespace dockadia {
namespace {

// Painted rectangles and anchors from production/sprites.json.
constexpr PixelRect Hornwort{26, 46, 63, 69};
constexpr PixelRect Ribbon{91, 46, 65, 51};
constexpr PixelRect Pebble{158, 46, 53, 20};
constexpr PixelRect ClayPot{158, 68, 84, 46};

std::uint32_t NightWater(std::uint32_t pixel) {
    return 0xff000000u | ((((pixel >> 16) & 255u) / 3u) << 16) |
           (((((pixel >> 8) & 255u) * 2u / 5u) + 7u) << 8) | (((pixel & 255u) * 2u / 5u) + 10u);
}

}

bool WatercolorAquarium::Load() {
    art_ = LoadSharedSpriteArt<Art>([](Art& art) {
        return LoadSpritePng(IDR_WATERCOLOR_WATER, WaterWidth, WaterHeight, art.water) &&
               LoadSpritePng(IDR_WATERCOLOR_SPRITES, SpriteWidth, SpriteHeight, art.sprites);
    });
    return static_cast<bool>(art_);
}
void WatercolorAquarium::Paint(std::span<std::uint32_t> output, int width, int height,
                             bool light, bool leftAligned) const {
    const int tileWidth = std::max(1, height * static_cast<int>(WaterWidth) / static_cast<int>(WaterHeight));
    for (int y = 0; y < height; ++y) {
        const auto sampleY = y * static_cast<int>((WaterHeight - 1) * 256) / std::max(1, height - 1);
        const auto* top = art_->water.data() + (sampleY >> 8) * WaterWidth;
        const auto* bottom = top + ((sampleY >> 8) < static_cast<int>(WaterHeight) - 1 ? WaterWidth : 0);
        auto* row = output.data() + y * width;
        for (int x = 0; x < width; ++x) {
            // Mirroring the tile keeps the waterline and sand continuous at each seam.
            const int progress = x % tileWidth;
            const int at = (x / tileWidth) & 1 ? tileWidth - 1 - progress : progress;
            const int sampleX = at * static_cast<int>((WaterWidth - 1) * 256) / std::max(1, tileWidth - 1);
            const int left = sampleX >> 8;
            const int right = std::min(left + 1, static_cast<int>(WaterWidth) - 1);
            const auto upper = InterpolatePixel(top[left], top[right], sampleX & 255);
            const auto lower = InterpolatePixel(bottom[left], bottom[right], sampleX & 255);
            const auto color = InterpolatePixel(upper, lower, sampleY & 255);
            row[x] = light ? color : NightWater(color);
        }
    }

    const float scale = static_cast<float>(height) / SceneHeight;
    const auto stage = AquariumStageFor(static_cast<float>(width) * SceneHeight / height);
    const auto paint = [&](PixelRect sprite, float x, float h, float anchorX = .5f,
                           float anchorY = .96f, bool flip = false) {
        const float w = h * sprite.width / sprite.height;
        BlendSprite(output, width, height, art_->sprites, SpriteWidth, sprite, (x - w * anchorX) * scale,
                    (AquariumFloor - h * anchorY) * scale, w * scale, h * scale, flip);
    };

    // The native icon row is in front. Keep the tallest motifs in the quieter parts of the bar.
    const float shelter = stage.At(AquariumShelterPosition(leftAligned));
    paint(Ribbon, stage.At(.181f), 16, .43f, .98f);
    paint(Hornwort, stage.At(.251f), 29, .35f, .98f);
    paint(Hornwort, stage.At(.296f), 30, .65f, .98f, true);
    paint(Ribbon, shelter - 39.f, 17, .43f, .98f);
    paint(Ribbon, stage.At(.787f), 16, .43f, .98f);
    paint(Hornwort, stage.At(.842f), 23, .65f, .98f, true);

    paint(Pebble, stage.At(.211f), 10);
    paint(Pebble, shelter - 33.f, 8, .5f, .96f, true);
    paint(ClayPot, shelter, 23, .5f, .95f);
    paint(Pebble, stage.At(.774f), 10);
    paint(Pebble, stage.At(.797f), 6, .5f, .96f, true);
}

}
