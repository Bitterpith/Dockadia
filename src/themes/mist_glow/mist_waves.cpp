#include "mist_waves.hpp"
#include "rendering/sprite_pixels.hpp"

#include <cmath>

namespace dockadia {
namespace {

using namespace mist_wave;
constexpr int Subpixels = 16;
constexpr float Baseline = .52f;

struct TintStop { float position; std::uint32_t color; };
constexpr TintStop Colors[]{
    {0.f, 0xff78afd9}, {.39f, 0xff92e0f3}, {.50f, 0xffaabdff}, {.60f, 0xffd3a6f7},
    {.72f, 0xfff5b6c6}, {.79f, 0xffeccaa7}, {.88f, 0xff9cc6f0}, {1.f, 0xff93b8e6},
};
constexpr TintStop LightColors[]{
    {0.f,0xffa7cddd}, {.36f,0xffb2cddd}, {.53f,0xffbbb5da},
    {.70f,0xffeac9bf}, {.85f,0xffd4e3e7}, {1.f,0xffcfdae8},
};
constexpr std::uint32_t LightStrandTints[]{
    0xff82afc5, 0xffa0b8dc, 0xffa59bc9, 0xffd6a9bc, 0xffdbb59b, 0xff9fb9d2,
};

unsigned Weight(float value) {
    return static_cast<unsigned>(256.f*std::clamp(value,0.f,1.f)+.5f);
}

std::uint32_t ColorAt(float position, std::span<const TintStop> colors) {
    unsigned i{};
    while (i+2 < colors.size() && position > colors[i+1].position) ++i;
    const auto& lower = colors[i];
    const auto& upper = colors[i+1];
    return InterpolatePixel(lower.color, upper.color, Weight((position-lower.position)/(upper.position-lower.position)));
}


std::uint32_t Mix(std::uint32_t a, std::uint32_t b, float amount) {
    return InterpolatePixel(a, b, Weight(amount));
}

std::uint32_t PageLine(Oklab surface, Oklab accent, float lightness) {
    auto tint = PageLightTint(surface, accent);
    const auto intensity = Chroma(tint);
    const float scale = intensity > .01f ? std::min(.155f,intensity+.082f*Smooth((intensity-.01f)/.034f))/intensity : 1.f;
    tint.l = lightness;
    tint.a *= scale;
    tint.b *= scale;
    return ToPixel(tint);
}

float WrappedDistance(float position, float center) {
    return std::remainder(position-center, 1.f);
}

}

void MistWaves::SetPagePalette(PageColors colors) {
    if (page_ == colors) return;
    BeginColorTransition();
    page_ = colors;
    BuildColors();
    BuildGlow();
}

void MistWaves::BeginColorTransition() {
    if (previous_.base.empty()) {
        previous_ = std::move(colors_);
    } else {
        const auto width = columns_.size();
        for (std::size_t row = 0; row < previous_.base.size(); row += width) {
            for (std::size_t x = 0; x < width; ++x) {
                const auto index = row+x;
                previous_.base[index] = InterpolatePixel(previous_.base[index],colors_.base[index],colorBlend_[x]);
            }
        }
        for (std::size_t x = 0; x < width; ++x) previous_.lines[x] = MixLines(x);
        if (!mixedGlow_.empty()) previous_.glow = mixedGlow_;
        previous_.pageMix = std::lerp(previous_.pageMix, colors_.pageMix, styleBlend_);
        previous_.lightMix = std::lerp(previous_.lightMix, colors_.lightMix, styleBlend_);
    }
    mixedGlow_.clear();
    colorTime_ = -1.f;
    styleBlend_ = 0.f;
    std::fill(colorBlend_.begin(),colorBlend_.end(),0u);
}

void MistWaves::SetLayout(const SceneLayout& layout) {
    static_assert(std::size(Strands) == StrandCount);
    static_assert(std::size(LightStrandTints) == StrandCount);
    if (layout_ == layout || layout.pixelWidth <= 0 || layout.pixelHeight <= 0) return;
    if (layout_.pixelWidth != layout.pixelWidth || layout_.pixelHeight != layout.pixelHeight) {
        previous_ = {};
        mixedGlow_.clear();
    }
    layout_ = layout;
    const auto width = static_cast<std::size_t>(layout.pixelWidth);
    const float sceneWidth = layout.Width();
    const auto nativeTray = layout.controls.trayStart;
    const float defaultTray = layout.secondary ? sceneWidth + SceneHeight :
        std::max(sceneWidth*.68f,sceneWidth-5.8f*SceneHeight);
    const float tray = nativeTray > 0.f && nativeTray < sceneWidth ? nativeTray : defaultTray;
    trayStart_ = tray/sceneWidth*static_cast<float>(width);

    // Keep the main wave crests between the app buttons and the tray.
    float start = layout.controls.leadingEnd > 0.f ? layout.controls.leadingEnd/sceneWidth : .44f;
    float end = layout.controls.trayStart > 0.f ? layout.controls.trayStart/sceneWidth :
        (layout.secondary ? .94f : .83f);
    if (end-start < .20f || start < .21f || end > .95f) {
        start = .43f;
        end = .83f;
    }
    const float waveCenter = std::clamp(.618f, start + .08f, end - .08f);
    const float halfWaveSpan = .5f * (end - start) + .015f;
    columns_.resize(width);
    colorBlend_.resize(width);
    tile_.resize(static_cast<std::size_t>(layout.pixelHeight) * TileWidth);
    for (std::size_t x = 0; x < width; ++x) {
        auto& column = columns_[x];
        const float u = (static_cast<float>(x)+.5f)/static_cast<float>(width);
        column.position = u;
        const float entry = Smooth((u-start+.14f)/.17f);
        column.space = entry * Smooth((end-u+.028f)/.075f);
        column.focus = .24f+.76f*column.space;
        column.openFocus = .24f+.76f*entry;
        column.warmGlint = Gaussian((u-.31f)/.038f);
        column.colorDelay = PageColorDelay(u);
        column.wave = MakeColumn(u, waveCenter - halfWaveSpan, waveCenter + halfWaveSpan);
    }
    BuildColors();
    BuildGlow();
}

void MistWaves::BuildColors() {
    if (columns_.empty()) return;
    if (page_) {
        BuildPageColors(*page_);
        BuildTrayExtension();
        return;
    }
    const auto width = columns_.size();
    const auto height = static_cast<std::size_t>(layout_.pixelHeight);
    const bool light = layout_.light;
    const auto top = light ? 0xfffcfbfau : 0xff121929u;
    const auto bottom = light ? 0xfff4f4f7u : 0xff090e18u;
    const auto stops = light ? std::span<const TintStop>(LightColors) : std::span<const TintStop>(Colors);

    colors_.lines.resize(width);
    colors_.base.resize(width*height);
    struct Row { std::uint32_t color; float fog, haze; };
    std::vector<Row> rows(height);
    for (std::size_t y = 0; y < height; ++y) {
        const float v = (static_cast<float>(y)+.5f)/static_cast<float>(height);
        const float distance = v-Baseline;
        rows[y] = {Mix(top,bottom,v), Gaussian((distance-.02f)/.31f),
            light ? .035f*Gaussian((distance+.05f)/.125f) : .018f*Gaussian((distance+.04f)/.078f)};
    }

    for (std::size_t x = 0; x < width; ++x) {
        const auto& column = columns_[x];
        auto& lines = colors_.lines[x];
        const auto tint = ColorAt(column.position,stops);
        lines.idle = light ? Mix(0xffabc6d5,0xffeac9b0,.62f*column.warmGlint) :
            Mix(0xff9bcbed,0xfff9eddd,.62f*column.warmGlint);
        for (unsigned i = 0; i < StrandCount; ++i)
            lines.strands[i] = Mix(tint,light ? LightStrandTints[i] : Strands[i].tint,.44f);
        const float fog = light ? .08f+.18f*column.space : .028f+.045f*column.space;
        for (std::size_t y = 0; y < height; ++y) {
            const auto& row = rows[y];
            const auto fogged = Mix(row.color,tint,fog*row.fog);
            colors_.base[y*width+x] = Mix(fogged,lines.idle,row.haze);
        }
    }
    BuildTrayExtension();
}

void MistWaves::BuildPageColors(const PageColors& page) {
    const auto width = columns_.size();
    const auto height = static_cast<std::size_t>(layout_.pixelHeight);
    colors_.lines.resize(width);
    colors_.base.resize(width*height);
    std::vector<unsigned> shade(height);
    for (std::size_t y = 0; y < height; ++y) {
        const float v = (static_cast<float>(y)+.5f)/static_cast<float>(height);
        shade[y] = Weight(Smooth((v-.54f)/.46f));
    }

    for (std::size_t x = 0; x < width; ++x) {
        const auto& column = columns_[x];
        const auto surface = page.seam ? SurfaceAt(*page.seam,column.position) :
            PageSurfaceAt(page,column.position);
        const auto top = ToPixel(surface);
        const auto bottom = ToPixel({std::max(0.f,surface.l-.015f),surface.a,surface.b});
        for (std::size_t y = 0; y < height; ++y)
            colors_.base[y*width+x] = InterpolatePixel(top,bottom,shade[y]);

        const auto bright = std::clamp(surface.l+.33f,.73f,.96f);
        const auto shaded = std::clamp(surface.l-.32f,.36f,.65f);
        const auto core = std::lerp(bright,shaded,Smooth((surface.l-.56f)/.22f));
        auto& lines = colors_.lines[x];
        const auto accent = PageAccentAt(page,column.position);
        lines.idle = PageLine(surface,accent,core);
        const auto primary = PageLine(surface,page.primary,core);
        const auto secondary = PageLine(surface,page.secondary,core);
        for (unsigned i = 0; i < StrandCount; ++i)
            lines.strands[i] = i < 3 ? primary : secondary;
    }
}

void MistWaves::BuildTrayExtension() {
    const auto width = columns_.size();
    const auto center = static_cast<std::size_t>(layout_.pixelHeight/2)*width;
    const auto contrastExtension = [&](std::size_t x) {
        const auto rgb = LinearSrgb(ToOklab(colors_.base[center+x]));
        const float luminance = .2126f*rgb[0] + .7152f*rgb[1] + .0722f*rgb[2];
        const float contrast = layout_.light ? (luminance+.05f)/.05f : 1.05f/(luminance+.05f);
        return Smooth((4.5f-contrast)/2.6f);
    };
    const auto first = std::min(width,static_cast<std::size_t>(trayStart_));
    const float entry = first < width ? contrastExtension(first) : 0.f;
    // Use the entrance contrast before the tray so the wave doesn't narrow and immediately reopen.
    for (std::size_t x = 0; x < first; ++x) colors_.lines[x].trayExtension = entry;
    const float blendWidth = .46f*static_cast<float>(layout_.pixelHeight);
    for (std::size_t x = first; x < width; ++x) {
        const float blend = Smooth((static_cast<float>(x)+.5f-trayStart_)/blendWidth);
        colors_.lines[x].trayExtension = std::lerp(entry,contrastExtension(x),blend);
    }
}

void MistWaves::BuildGlow() {
    if (columns_.empty()) return;
    const float step = SceneHeight/static_cast<float>(layout_.pixelHeight);
    radius_ = static_cast<int>(std::ceil(12.f/step));
    const auto cutoff = static_cast<unsigned>(std::ceil((page_ ? 10.f : 12.f)/step)) * Subpixels;
    const auto samples = static_cast<unsigned>(radius_*Subpixels)+1;
    colors_.pageMix = page_ ? 1.f : 0.f;
    colors_.lightMix = !page_ && layout_.light ? 1.f : 0.f;
    colors_.glow.resize(samples);
    trayHalo_.resize(samples);
    for (unsigned i = 0; i < samples; ++i) {
        const float d = static_cast<float>(i)*step/Subpixels;
        const float profile = page_ ? .70f*Gaussian(d/.54f) + .20f*Gaussian(d/1.42f) + .095f*Gaussian(d/3.6f) :
            layout_.light ? .26f*Gaussian(d/.90f) + .35f*Gaussian(d/2.7f) + .28f*Gaussian(d/5.0f) :
            .64f*Gaussian(d/.45f) + .22f*Gaussian(d/1.22f) + .095f*Gaussian(d/3.45f) + .042f*Gaussian(d/6.8f);
        colors_.glow[i] = i >= cutoff ? 0u : Weight(profile);
        trayHalo_[i] = Weight(Gaussian(d/4.5f)*Smooth((12.f-d)/3.f));
    }
}

void MistWaves::UpdateColorBlend(float dt) {
    if (!IsChangingColor()) return;
    colorTime_ = colorTime_ < 0.f ? 0.f : colorTime_ + dt/PageColorTransitionSeconds;
    if (colorTime_ >= 1.f) {
        previous_ = {};
        mixedGlow_.clear();
        return;
    }
    styleBlend_ = Smooth(colorTime_);
    if (previous_.pageMix != colors_.pageMix || previous_.lightMix != colors_.lightMix) {
        mixedGlow_.resize(colors_.glow.size());
        for (std::size_t i = 0; i < mixedGlow_.size(); ++i) {
            mixedGlow_[i] = static_cast<unsigned>(std::lerp(static_cast<float>(previous_.glow[i]),
                static_cast<float>(colors_.glow[i]), styleBlend_) + .5f);
        }
    }
    for (std::size_t x = 0; x < columns_.size(); ++x) {
        // The tint spreads from two parts of the bar with broad, softened edges.
        colorBlend_[x] = Weight(PageColorBlend(colorTime_, columns_[x].colorDelay));
    }
}

MistWaves::LineColors MistWaves::MixLines(std::size_t x) const {
    auto lines = colors_.lines[x];
    if (previous_.base.empty()) return lines;
    const auto& old = previous_.lines[x];
    const auto weight = colorBlend_[x];
    lines.idle = InterpolatePixel(old.idle,lines.idle,weight);
    lines.trayExtension = std::lerp(old.trayExtension,lines.trayExtension,static_cast<float>(weight)/256.f);
    for (unsigned i = 0; i < StrandCount; ++i)
        lines.strands[i] = InterpolatePixel(old.strands[i],lines.strands[i],weight);
    return lines;
}

void MistWaves::Advance(float dt, float opening, const PlaybackBands& tones, const PlaybackBands& attacks) {
    UpdateColorBlend(dt);
    glint_ = std::fmod(glint_ + .032f*dt, 1.f);
    wave_.Advance(dt, opening, tones, attacks);
}

void MistWaves::DrawLight(std::span<std::uint32_t> pixels, std::span<const unsigned> glow, int column, float y,
                         std::uint32_t color, float brightness, float halo) const {
    const auto power = Weight(brightness);
    if (!power) return;
    const auto haloPower = Weight(brightness*halo*.24f);
    const float pixelsPerDip = static_cast<float>(layout_.pixelHeight)/SceneHeight;
    const int center = static_cast<int>(std::lround((y*pixelsPerDip-.5f)*Subpixels));
    const int row = center/Subpixels;
    const int begin = std::max(0,row-radius_);
    const int end = std::min(layout_.pixelHeight-1,row+radius_+1);
    const int last = radius_*Subpixels;
    auto offset = static_cast<std::size_t>(begin)*TileWidth+column;
    for (int current = begin; current <= end; ++current, offset += TileWidth) {
        const int d = std::min(last,std::abs(current*Subpixels-center));
        const auto extra = haloPower ? trayHalo_[d]*haloPower : 0u;
        const auto weight = std::min(256u,(glow[d]*power+extra+128)>>8);
        pixels[offset] = InterpolatePixel(pixels[offset],color,weight);
    }
}

void MistWaves::Paint(std::span<std::uint32_t> pixels) const {
    if (pixels.size() != colors_.base.size() || columns_.empty()) return;
    const float opening = wave_.Opening();
    const bool changing = IsChangingColor();
    const float page = changing ? std::lerp(previous_.pageMix, colors_.pageMix, styleBlend_) : colors_.pageMix;
    const float light = changing ? std::lerp(previous_.lightMix, colors_.lightMix, styleBlend_) : colors_.lightMix;
    const auto& glow = !mixedGlow_.empty() ? mixedGlow_ : changing && styleBlend_ == 0.f ? previous_.glow : colors_.glow;
    const float firstGlint = std::lerp(.15f+glint_, .20f+.055f*std::sin(Tau*glint_), page);
    const float secondGlint = std::lerp(.73f+glint_, .65f+.080f*std::sin(Tau*glint_+1.7f), page);
    const float leftGleam = std::lerp(.29f,.43f,page);
    const float rightGleam = std::lerp(.34f,.59f,page);
    const float baseGleam = std::lerp(.18f,.32f,page);
    const float warmGleam = .11f * (1.f - page);
    const float reachScale = std::lerp(1.f,.8f,light);
    const float strandGain = std::lerp(1.f,1.12f,page);
    const float barHeight = static_cast<float>(layout_.pixelHeight);
    const auto paintColumn = [&](int x, int tileX) {
        const auto& column = columns_[x];
        const auto lines = MixLines(static_cast<std::size_t>(x));
        if (opening < 1.f) {
            const float u = column.position;
            const float left = WrappedDistance(u,firstGlint)/.043f;
            const float right = WrappedDistance(u,secondGlint)/.054f;
            const float gleam = baseGleam + leftGleam*Gaussian(left) + rightGleam*Gaussian(right) +
                warmGleam*column.warmGlint;
            DrawLight(tile_,glow,tileX,SceneHeight*Baseline,lines.idle,gleam*(1.f-opening));
        }
        if (opening == 0.f) return;

        const auto sample = wave_.At(column.wave);
        const float focus = std::lerp(column.focus,column.openFocus,lines.trayExtension);
        const float halo = lines.trayExtension*Smooth((static_cast<float>(x)+.5f-trayStart_+barHeight)/(1.5f*barHeight));
        for (unsigned s = 0; s < std::size(Strands); ++s) {
            const auto& strand = Strands[s];
            const float y = SceneHeight*Baseline+sample.offsets[s]*focus*reachScale;
            const float brightness = strand.intensity*opening*(.38f+.62f*focus)*
                (.82f+.18f*sample.strike+.15f*wave_.Energy(s))*strandGain;
            DrawLight(tile_,glow,tileX,y,lines.strands[s],brightness,halo);
        }
    };

    // Keep the glow's vertical writes in a small, fixed-stride buffer. A wide output
    // can otherwise map successive rows to the same processor cache sets.
    const int width = layout_.pixelWidth;
    for (int first = 0; first < width; first += TileWidth) {
        const int count = std::min(TileWidth, width - first);
        for (int y = 0; y < layout_.pixelHeight; ++y) {
            const auto offset = static_cast<std::size_t>(y) * width + first;
            const auto row = tile_.begin() + static_cast<std::size_t>(y) * TileWidth;
            if (previous_.base.empty()) {
                std::copy_n(colors_.base.begin() + offset, count, row);
            } else {
                for (int x = 0; x < count; ++x) {
                    const auto i = offset + x;
                    row[x] = InterpolatePixel(previous_.base[i], colors_.base[i], colorBlend_[first + x]);
                }
            }
        }
        for (int x = 0; x < count; ++x) paintColumn(first + x, x);
        for (int y = 0; y < layout_.pixelHeight; ++y) {
            const auto offset = static_cast<std::size_t>(y) * width + first;
            std::copy_n(tile_.begin() + static_cast<std::size_t>(y) * TileWidth, count, pixels.begin() + offset);
        }
    }
}

}
