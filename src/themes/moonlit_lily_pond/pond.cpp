#include "pond.hpp"
#include "pond_art_data.hpp"
#include "resources.h"

namespace dockadia {
namespace {
constexpr auto& Broadleaf = pond_art::Parts[1];
}

struct PondArt::Art {
    std::vector<std::uint32_t> bed = std::vector<std::uint32_t>(pond_art::BedWidth * pond_art::BedHeight);
    std::vector<std::uint32_t> atlas = std::vector<std::uint32_t>(pond_art::AtlasWidth * pond_art::AtlasHeight);
};

CatLand PondArt::Land(float width) {
    using namespace pond_art;
    const float center = (width - Width) * .5f;
    const float room = width - center - (Shore - ShoreMargin) - LeftMargin;
    const float origin = center + std::clamp(room, 0.f, RightShift);
    const float limit = std::min(Shore - ShoreMargin, width - origin - LeftMargin);
    const float entry = std::min(limit, std::max(GrassStart + LeftMargin, LeftMargin - origin));
    return {origin, entry, limit, std::clamp(Sleep, entry, limit), Shore, Ground, FadeDistance, Broadleaf.center};
}

bool PondArt::Load() {
    using namespace pond_art;
    art_ = LoadSharedSpriteArt<Art>([](Art& art) {
        return LoadSpritePng(IDR_POND_BED, BedWidth, BedHeight, art.bed) &&
               LoadSpritePng(IDR_POND_PARTS, AtlasWidth, AtlasHeight, art.atlas);
    });
    return static_cast<bool>(art_);
}

void PondArt::Paint(std::span<std::uint32_t> pixels, const SceneLayout& layout) const {
    using namespace pond_art;
    const float scale = layout.pixelHeight / SceneHeight;
    const float unit = scale / PixelsPerDip;
    const float origin = Land(layout.Width()).origin * scale;
    std::fill(pixels.begin(), pixels.end(), 0xff33363cu);
    const auto bed = [&](PixelRect rect, float x, bool flip = false) {
        BlendSprite(pixels, layout.pixelWidth, layout.pixelHeight, art_->bed, BedWidth, rect,
                    x, 0, rect.width * unit, static_cast<float>(layout.pixelHeight), flip, SpriteSampling::Area);
    };
    constexpr int tile = static_cast<int>(SideTile * PixelsPerDip);
    const float step = tile * unit;
    bool mirror = true;
    for (float x = origin - step; x > -step; x -= step, mirror = !mirror)
        bed({0, 0, tile, BedHeight}, x, mirror);
    mirror = true;
    for (float x = origin + Width * scale; x < layout.pixelWidth; x += step, mirror = !mirror)
        bed({BedWidth - tile, 0, tile, BedHeight}, x, mirror);
    bed({0, 0, BedWidth, BedHeight}, origin);
    for (const auto& part : Parts) {
        if (&part == &Broadleaf) continue;
        const float width = part.rect.width * unit;
        const float height = part.rect.height * unit;
        BlendSprite(pixels, layout.pixelWidth, layout.pixelHeight, art_->atlas, AtlasWidth, part.rect,
                    origin + part.center * scale - width * .5f, part.bottom * scale - height,
                    width, height, false, SpriteSampling::Area);
    }
}

}
