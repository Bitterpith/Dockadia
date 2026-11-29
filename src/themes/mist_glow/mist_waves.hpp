#pragma once

#include "rendering/palette/page_colors.hpp"
#include "mist_wave_motion.hpp"
#include "rendering/scene.hpp"

namespace dockadia {

class MistWaves {
public:
    void SetPagePalette(PageColors colors);
    void SetLayout(const SceneLayout& layout);
    void Advance(float dt, float opening, const PlaybackBands& tones, const PlaybackBands& attacks);
    void Paint(std::span<std::uint32_t> pixels) const;
    bool IsChangingColor() const { return !previous_.base.empty(); }

private:
    static constexpr std::size_t StrandCount = mist_wave::StrandCount;
    static constexpr int TileWidth = 48;

    struct Column {
        float position{}, focus{}, openFocus{}, space{}, warmGlint{}, colorDelay{};
        mist_wave::Column wave;
    };

    struct LineColors {
        std::uint32_t idle{};
        std::array<std::uint32_t, StrandCount> strands{};
        float trayExtension{};
    };

    struct ColorLayer {
        std::vector<std::uint32_t> base;
        std::vector<LineColors> lines;
        std::vector<unsigned> glow;
        float pageMix{}, lightMix{};
    };

    void BeginColorTransition();
    void BuildColors();
    void BuildPageColors(const PageColors& page);
    void BuildTrayExtension();
    void BuildGlow();
    void UpdateColorBlend(float dt);
    LineColors MixLines(std::size_t x) const;
    void DrawLight(std::span<std::uint32_t> pixels, std::span<const unsigned> glow, int column, float y, std::uint32_t color,
                   float brightness, float halo = 0.f) const;

    SceneLayout layout_{};
    std::optional<PageColors> page_;
    ColorLayer colors_, previous_;
    std::vector<Column> columns_;
    std::vector<unsigned> mixedGlow_, colorBlend_, trayHalo_;
    mutable std::vector<std::uint32_t> tile_;
    int radius_{};
    float trayStart_{}, glint_{}, colorTime_{}, styleBlend_{};
    mist_wave::Field wave_;
};

}
