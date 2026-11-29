#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace dockadia {

struct PixelRect { int x, y, width, height; };
enum class SpriteSampling { Linear, Area, Nearest };

bool LoadSpritePng(unsigned id, unsigned width, unsigned height, std::span<std::uint32_t> pixels);

// Scene creation is serialized by the controller. The last scene releases the art.
template<class Art, class Loader>
std::shared_ptr<const Art> LoadSharedSpriteArt(Loader load) {
    static std::weak_ptr<const Art> cached;
    if (auto art = cached.lock()) return art;
    auto art = std::make_shared<Art>();
    if (!load(*art)) return {};
    cached = art;
    return art;
}

std::vector<std::byte> EncodeSpritePng(unsigned width, unsigned height, std::span<std::uint32_t> straightBgra);
inline std::uint32_t InterpolatePixel(std::uint32_t a, std::uint32_t b, unsigned weight) {
    constexpr auto mask = 0x00ff00ffu;
    const auto channels = [weight](std::uint32_t left, std::uint32_t right) {
        return ((((left & mask) * (256u - weight) + (right & mask) * weight) >> 8) & mask);
    };
    return channels(a, b) | (channels(a >> 8, b >> 8) << 8);
}

void BlendSprite(std::span<std::uint32_t> output, int width, int height,
                 std::span<const std::uint32_t> atlas, int stride, PixelRect sprite,
                 float x, float y, float drawWidth, float drawHeight, bool flip = false,
                 SpriteSampling sampling = SpriteSampling::Linear);

}
