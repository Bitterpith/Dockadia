#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "beat_grid.hpp"
#include "beat_grid_art.hpp"
#include "beat_grid_motion.hpp"
#include "rendering/palette/page_palette.hpp"
#include "rendering/sprite_pixels.hpp"
#include "audio/playback/playback_audio.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <random>
#include <vector>

namespace dockadia {
namespace {

using namespace beat_grid;

constexpr float PitchDip = 20.5f;

struct IdleStar {
    int cell;
    float age, peak, rise, fade;
};

struct PadGlow {
    std::uint32_t color{};
    unsigned opacity{};
    bool operator==(const PadGlow&) const = default;
};

class BeatGrid final : public Scene {
public:
    bool Load() override { return true; }

    void SetPlaying(bool playing) override { audio_.SetListening(playing); }

    void SetLayout(const SceneLayout& layout) override {
        if (layout.pixelWidth <= 0 || layout.pixelHeight <= 0) return;
        const bool schemeChanged = layout.light != layout_.light;
        layout_ = layout;
        if (!width_) {
            paletteTarget_ = NeutralTaskbarPalette(layout.light);
            std::seed_seq seed{static_cast<unsigned>(GetTickCount64()), static_cast<unsigned>(layout.screenX),
                               static_cast<unsigned>(layout.screenY), static_cast<unsigned>(layout.pixelWidth)};
            random_.seed(seed);
        } else if (schemeChanged && !sampled_) {
            RetargetPalette(NeutralTaskbarPalette(layout.light));
        }
        const float scale = static_cast<float>(std::max(96u, layout.dpi)) / 96.f;
        const int shortSide = std::min(layout.pixelWidth, layout.pixelHeight);
        const int margin = std::min(shortSide / 8, static_cast<int>(std::lround(2.5f * scale)));
        const int availableWidth = layout.pixelWidth - 2 * margin;
        const int availableHeight = layout.pixelHeight - 2 * margin;
        const int rows = std::max(1, static_cast<int>(std::lround(availableHeight / (PitchDip * scale))));
        const int pitch = std::max(1, std::min(availableHeight / rows, availableWidth));
        if (layout.pixelWidth == width_ && layout.pixelHeight == height_ && rows == rows_ && pitch == pitch_) return;

        width_ = layout.pixelWidth;
        height_ = layout.pixelHeight;
        rows_ = rows;
        pitch_ = pitch;
        columns_ = availableWidth / pitch_;
        const int remainingX = width_ - columns_ * pitch_;
        const int remainingY = height_ - rows_ * pitch_;
        left_ = remainingX / 2;
        top_ = remainingY / 2;
        halfX_ = (remainingX & 1) * .5f;
        halfY_ = (remainingY & 1) * .5f;
        BuildPadMask();
        paints_.assign(columns_, {});
        paleColumns_.resize(columns_);
        paletteFrom_.resize(columns_);
        gap_.resize(width_);
        join_.resize(width_);
        paletteTime_ = PageColorTransitionSeconds;
        RebuildPalette();
        ResetMotion();
        base_.resize(static_cast<std::size_t>(width_) * height_);
        PaintBase(base_);
        pixels_ = base_;
    }

    void Paint(std::span<std::uint32_t> pixels, const SceneLayout&) const override {
        std::copy(pixels_.begin(), pixels_.end(), pixels.begin());
    }

    bool Advance(float dt, SceneFrame&) override {
        if (!columns_ || dt <= 0.f) return false;
        const bool recolored = AdvancePalette(dt);
        if (recolored) {
            PaintBase(base_);
            pixels_ = base_;
        }
        const auto now = GetTickCount64();
        AdvanceAudio(dt, now);
        return RenderLights(recolored);
    }

    unsigned FrameIntervalMs() const override {
        if (paletteTime_ < PageColorTransitionSeconds) return 20;
        return audioActive_ ? 20u : activeLights_ ? 24u : 69u;
    }

private:
    struct PadPixel { std::uint16_t coverage{}, interior{}, glow{}; };
    struct ColumnPaint {
        ColumnPalette colors;
        MaterialColors material;
        std::uint32_t padFace{}, padRim{};
        GlowColors emission;
        unsigned ambientRegion{};
        float ambientBlend{};
    };

    void PaintBase(std::span<std::uint32_t> pixels) const {
        for (int y = 0; y < (height_ + 1) / 2; ++y) {
            auto* row = pixels.data() + static_cast<std::size_t>(y) * width_;
            if (y < top_) {
                const auto weight = Weight(Ease((y + .5f) / top_));
                for (int x = 0; x < width_; ++x) row[x] = InterpolatePixel(join_[x], gap_[x], weight);
            } else {
                std::copy(gap_.begin(), gap_.end(), row);
                const auto* mask = padMask_.data() + ((y - top_) % pitch_) * pitch_;
                for (int column = 0; column < columns_; ++column) {
                    const auto& paint = paints_[column];
                    const bool shadeLip = paint.padRim != paint.padFace;
                    const int x0 = left_ + column * pitch_;
                    for (int x = 0; x < pitch_; ++x) {
                        const auto& pad = mask[x];
                        if (!pad.coverage) continue;
                        const auto color = shadeLip && pad.interior < 256 ?
                            InterpolatePixel(paint.padRim, paint.padFace, pad.interior) : paint.padFace;
                        row[x0 + x] = pad.coverage < 256 ? InterpolatePixel(row[x0 + x], color, pad.coverage) : color;
                    }
                }
            }
            const int opposite = height_ - 1 - y;
            if (opposite != y)
                std::copy_n(row, width_, pixels.data() + static_cast<std::size_t>(opposite) * width_);
        }
    }

    float CenterX(int column) const { return left_ + halfX_ + (column + .5f) * pitch_; }

    void ResetMotion() {
        stars_.clear();
        const auto count = static_cast<std::size_t>(columns_) * rows_;
        stars_.reserve(std::max(std::size_t{1}, (count + 5) / 10));
        idleLevels_.assign(count, 0.f);
        glows_.assign(count, {});
        const auto& geometry = motion_.Configure(columns_);
        std::array<float, PadGeometry::RoleOrder.size()> centers{};
        for (std::size_t slot = 0; slot < centers.size(); ++slot) {
            const auto [first, last] = geometry.Bounds(static_cast<unsigned>(PadGeometry::RoleOrder[slot]));
            centers[slot] = .5f * (first + last);
        }
        for (int column = 0; column < columns_; ++column) {
            auto& paint = paints_[column];
            const unsigned first = column < centers[1] ? 0 : 1;
            paint.ambientRegion = first;
            paint.ambientBlend = Ease((column - centers[first]) / std::max(1.f, centers[first + 1] - centers[first]));
        }
        opening_ = ambient_ = 0.f;
        ambientLevels_ = {};
        lastSound_ = nextIdle_ = 0;
        audioActive_ = activeLights_ = false;
    }

    void BuildPadMask() {
        padMask_.resize(static_cast<std::size_t>(pitch_) * pitch_);
        const float lip = std::max(1.1f, .082f * pitch_);
        for (int y = 0; y < pitch_; ++y) {
            const float v = (y + .5f - halfY_) / pitch_ - .5f;
            for (int x = 0; x < pitch_; ++x) {
                const float u = (x + .5f - halfX_) / pitch_ - .5f;
                const float edge = PadDistance(u, v) * pitch_;
                const float coverage = std::clamp(.5f - edge, 0.f, 1.f);
                const float falloff = 1.f - .22f * Ease(2.7f * (u*u + v*v));
                const float interior = Ease(-edge / lip);
                padMask_[y * pitch_ + x] = {static_cast<std::uint16_t>(Weight(.5f - edge)),
                    static_cast<std::uint16_t>(Weight(interior)),
                    static_cast<std::uint16_t>(Weight(coverage * falloff))};
            }
        }
    }

    bool RebuildPalette() {
        bool changed{};
        const float time = paletteTime_ / PageColorTransitionSeconds;
        for (int column = 0; column < columns_; ++column) {
            const float position = CenterX(column) / width_;
            const ColumnPalette target{TaskbarSurfaceAt(paletteTarget_, position)};
            const auto colors = time >= 1.f ? target :
                MixPalette(paletteFrom_[column], target, PageColorBlend(time, PageColorDelay(position)));
            const auto material = MakeMaterial(colors);
            auto& paint = paints_[column];
            changed |= paint.material != material;
            paint.colors = colors;
            paint.material = material;
            constexpr unsigned backgroundShare = 41; // About 16% of the local taskbar colour.
            paint.padFace = InterpolatePixel(material.face, material.gap, backgroundShare);
            paint.padRim = InterpolatePixel(material.rim, material.gap, backgroundShare);
            paint.emission = MakeGlowColors(colors, paint.padFace);
            paleColumns_[column] = Ease((colors.surface.l - .60f) / .20f);
        }
        if (changed) {
            for (int x = 0; x < width_; ++x) {
                const float column = std::clamp((x + .5f - CenterX(0)) / pitch_, 0.f, columns_ - 1.f);
                const auto left = static_cast<int>(column);
                const auto& a = paints_[left].material;
                const auto& b = paints_[std::min(left + 1, columns_ - 1)].material;
                const auto fraction = Weight(column - left);
                gap_[x] = InterpolatePixel(a.gap, b.gap, fraction);
                join_[x] = InterpolatePixel(a.join, b.join, fraction);
            }
        }
        return changed;
    }

    void RetargetPalette(const PageColors& target) {
        if (target == paletteTarget_) return;
        for (int column = 0; column < columns_; ++column) paletteFrom_[column] = paints_[column].colors;
        paletteTarget_ = target;
        paletteTime_ = 0.f;
    }

    bool AdvancePalette(float dt) {
        if (const auto page = sampler_.Update(layout_)) {
            sampled_ = true;
            RetargetPalette(*page);
        }
        if (paletteTime_ >= PageColorTransitionSeconds) return false;
        paletteTime_ = std::min(PageColorTransitionSeconds, paletteTime_ + dt);
        return RebuildPalette();
    }

    unsigned Random(unsigned count) { return static_cast<unsigned>(random_()) % count; }

    void LightIdleStar(const IdleStar& star) {
        const float intensity = star.peak * (1.f - opening_) * Ease(star.age / star.rise) *
            (1.f - Ease((star.age - star.rise) / star.fade));
        idleLevels_[star.cell] = intensity;
    }

    static PadGlow LocalGlow(const GlowColors& colors, float level, float core, float wave) {
        if (level <= 0.f) return {};
        const auto opacity = Weight(1.f - std::exp(-2.2f * level));
        if (!opacity) return {};
        auto body = colors.body;
        if (wave > 0.f && level > core && body != colors.ripple)
            body = InterpolatePixel(body, colors.ripple, Weight(wave / (level - core)));
        return {InterpolatePixel(body, colors.core, Weight(core / level)), opacity};
    }

    static PadGlow WithAmbient(PadGlow glow, std::uint32_t color, unsigned opacity) {
        // Composite the local light over the wash in one paint pass.
        const auto weight = (opacity * (256u - glow.opacity) + 128u) >> 8;
        if (!weight) return glow;
        if (!glow.opacity) return {color, weight};
        const unsigned combined = glow.opacity + weight;
        const unsigned foreground = (256u * glow.opacity + combined / 2) / combined;
        return {InterpolatePixel(color, glow.color, foreground), combined};
    }

    void PaintGlow(int cell, PadGlow glow) {
        const int x0 = left_ + cell % columns_ * pitch_, y0 = top_ + cell / columns_ * pitch_;
        for (int y = 0; y < pitch_; ++y) {
            const auto offset = static_cast<std::size_t>(y0 + y) * width_ + x0;
            auto* output = pixels_.data() + offset;
            const auto* base = base_.data() + offset;
            if (!glow.opacity) {
                std::copy_n(base, pitch_, output);
                continue;
            }
            const auto* mask = padMask_.data() + y * pitch_;
            for (int x = 0; x < pitch_; ++x) {
                const auto weight = (glow.opacity * mask[x].glow + 128u) >> 8;
                output[x] = weight ? InterpolatePixel(base[x], glow.color, weight) : base[x];
            }
        }
    }

    bool RenderLights(bool refreshedBase) {
        std::fill(idleLevels_.begin(), idleLevels_.end(), 0.f);
        for (const auto& star : stars_) LightIdleStar(star);

        bool changed = refreshedBase;
        activeLights_ = !stars_.empty();
        const int pairHeight = std::min(2, rows_);
        const int pairStart = (rows_ - pairHeight) / 2;
        constexpr float washGain = 1.35f;
        const float wash = ambient_ * washGain;
        const auto& field = motion_.Field();
        constexpr auto bodyRole = static_cast<unsigned>(audio::PadRole::Body);
        for (int column = 0; column < columns_; ++column) {
            const auto& light = field[column];
            const float level = std::accumulate(light.levels.begin(), light.levels.end(), 0.f);
            const float core = std::accumulate(light.core.begin(), light.core.end(), 0.f);
            const float wave = std::accumulate(light.wave.begin(), light.wave.end(), 0.f);
            const auto& paint = paints_[column];
            const auto& colors = paint.emission;
            const unsigned region = paint.ambientRegion;
            const float local = std::lerp(ambientLevels_[region], ambientLevels_[region + 1], paint.ambientBlend);
            const float pale = Ease((paint.colors.surface.l - .60f) / .20f);
            const float regionWash = std::lerp(.45f + .24f * local, .16f + .78f * local, pale);
            const auto washOpacity = Weight(wash * (regionWash + .17f * light.diffuse));
            const auto washColor = InterpolatePixel(colors.wash, colors.body, Weight(.84f * light.diffuse * washGain));
            const auto background = WithAmbient({}, washColor, washOpacity);
            const auto playing = WithAmbient(LocalGlow(colors, level, core, wave), washColor, washOpacity);
            for (int row = 0; row < rows_; ++row) {
                const int cell = row * columns_ + column;
                const bool paired = row >= pairStart && row < pairStart + pairHeight;
                auto glow = paired ? playing : background;
                if (const float idle = idleLevels_[cell]; idle > 0.f) {
                    const float combined = paired ? level + std::max(0.f, idle - light.levels[bodyRole]) : idle;
                    glow = WithAmbient(LocalGlow(colors, combined, paired ? core : 0.f, paired ? wave : 0.f), washColor, washOpacity);
                }
                activeLights_ |= glow.opacity != 0;
                if (glow == glows_[cell] && !(refreshedBase && glow.opacity)) continue;
                glows_[cell] = glow;
                PaintGlow(cell, glow);
                changed = true;
            }
        }
        return changed;
    }

    void Idle(std::uint64_t now) {
        if (!nextIdle_) nextIdle_ = now + 740 + Random(490);
        if (now < nextIdle_) return;
        const int cells = static_cast<int>(idleLevels_.size());
        const auto target = static_cast<std::size_t>(std::max(1, (cells + 5) / 10));
        const auto interval = static_cast<unsigned>(std::max<std::size_t>(1, 1750 / target));
        nextIdle_ = std::max(nextIdle_, now - std::min<std::uint64_t>(now, 120));
        while (now >= nextIdle_ && stars_.size() < target) {
            int cell = static_cast<int>(Random(cells));
            while (std::any_of(stars_.begin(), stars_.end(), [cell](const IdleStar& star) { return star.cell == cell; }))
                cell = (cell + 1) % cells;
            const float brightness = .16f + .12f * Random(15) / 14.f;
            stars_.push_back({cell, 0.f, brightness, 970.f + Random(570), 1550.f + Random(960)});
            nextIdle_ += 1 + interval / 2 + Random(interval);
        }
        if (stars_.size() == target) nextIdle_ = now;
    }

    void AdvanceAudio(float dt, std::uint64_t now) {
        const auto sample = audio_.LightPadLevels();
        const double time = sample.generation ? sample.time + std::min(.18, double(now - sample.sampledAtMs) / 1000.) : motion_.Time() + dt;
        motion_.Advance(sample, time, dt, paleColumns_);
        const float target = sample.rms > .000025f ? 1.f : 0.f;
        opening_ += (target - opening_) * (1.f - std::exp(-dt / (target > opening_ ? .08f : .35f)));
        // The overall level leaves a colour floor between beats. Each region
        // swells with its own sustained sound, at a slower pace than the pulses.
        const float ambientTarget = target * std::lerp(.80f, 1.f, sample.rms / (sample.rms + .045f));
        ambient_ += (ambientTarget - ambient_) * (1.f - std::exp(-dt / (ambientTarget > ambient_ ? .31f : .39f)));
        const float rise = 1.f - std::exp(-dt / .24f), fall = 1.f - std::exp(-dt / .48f);
        for (std::size_t slot = 0; slot < ambientLevels_.size(); ++slot) {
            const auto role = static_cast<unsigned>(PadGeometry::RoleOrder[slot]);
            const float level = target * std::clamp(sample.levels[role], 0.f, 1.f);
            auto& current = ambientLevels_[slot];
            current += (level - current) * (level > current ? rise : fall);
        }
        for (auto& star : stars_) star.age += 1000.f * dt;
        std::erase_if(stars_, [](const IdleStar& star) { return star.age >= star.rise + star.fade; });
        if (target > 0) lastSound_ = now;
        const bool playing = lastSound_ && now - lastSound_ < 460;
        if (audioActive_ && !playing) nextIdle_ = now + 950 + Random(710);
        audioActive_ = playing;
        if (!playing) Idle(now);
    }

    PlaybackListener audio_{PlaybackListener::Analysis::LightPad};
    PagePaletteSampler sampler_;
    SceneLayout layout_{};
    PageColors paletteTarget_{};
    float paletteTime_{PageColorTransitionSeconds};
    std::vector<PadPixel> padMask_;
    std::vector<ColumnPaint> paints_;
    std::vector<float> paleColumns_;
    std::vector<ColumnPalette> paletteFrom_;
    std::vector<std::uint32_t> gap_, join_, base_, pixels_;
    PadMotion motion_;
    float opening_{}, ambient_{};
    decltype(audio::LightPadFrame::levels) ambientLevels_{};
    std::vector<IdleStar> stars_;
    std::vector<float> idleLevels_;
    std::vector<PadGlow> glows_;
    std::minstd_rand random_;
    std::uint64_t lastSound_{}, nextIdle_{};
    float halfX_{}, halfY_{};
    int width_{}, height_{}, pitch_{}, left_{}, top_{}, rows_{}, columns_{};
    bool sampled_{}, audioActive_{}, activeLights_{};
};

}

std::unique_ptr<Scene> MakeBeatGrid() {
    return std::make_unique<BeatGrid>();
}

}

