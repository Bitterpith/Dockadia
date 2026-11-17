#pragma once

#include <cstdint>
#include <span>
#include <vector>

enum class GlassStyle { Frosted, Liquid };

class GlassMaterial {
public:
    bool Update(std::span<const std::uint32_t> sample, int width, int height, bool light, GlassStyle style);
    void Paint(std::span<std::uint32_t> output, int width, int height, bool light);
    void Reset();

private:
    void PaintFrosted(std::span<std::uint32_t> output, int width, int height, bool light);
    void PaintLiquid(std::span<std::uint32_t> output, int width, int height, bool light);
    void PrepareLiquidGeometry(int width, int height);

    struct LiquidColumn {
        int left, right, weight;
        float topHighlight, bottomHighlight, leftHighlight, rightHighlight;
    };

    struct LiquidRow {
        int upper, lower, weight, edgeShade;
        float topGlint, bottomGlint;
    };

    std::vector<std::uint32_t> backdrop_;
    std::vector<std::uint32_t> lastSample_;
    std::vector<std::uint32_t> scratch_;
    std::vector<std::uint32_t> blurred_;
    std::vector<LiquidColumn> liquidColumns_;
    std::vector<LiquidRow> liquidRows_;
    std::vector<std::uint32_t> scanlines_;
    int liquidSourceWidth_ = 0;
    int liquidSourceHeight_ = 0;
    int width_ = 0;
    int height_ = 0;
    bool light_ = false;
    GlassStyle style_ = GlassStyle::Frosted;
};
