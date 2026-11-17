#include "frost.hpp"

#include <algorithm>
#include <cmath>

namespace {
int Channel(std::uint32_t pixel, int shift) {
    return static_cast<int>((pixel >> shift) & 255);
}

std::uint32_t Pixel(int red, int green, int blue) {
    const auto byte = [](int value) { return static_cast<std::uint32_t>(std::clamp(value, 0, 255)); };
    return 0xff000000u | byte(red) << 16 | byte(green) << 8 | byte(blue);
}

std::uint32_t Interpolate(std::uint32_t a, std::uint32_t b, int weight) {
    // The weights sum to 256, so red and blue can share a multiply without carrying across channels.
    constexpr std::uint32_t redBlue = 0x00ff00ffu;
    constexpr std::uint32_t green = 0x0000ff00u;
    const auto wb = static_cast<std::uint32_t>(weight);
    const auto wa = 256u - wb;
    const auto rb = (((a & redBlue) * wa + (b & redBlue) * wb) >> 8) & redBlue;
    const auto g = (((a & green) * wa + (b & green) * wb) >> 8) & green;
    return 0xff000000u | rb | g;
}

int Luminance(std::uint32_t pixel) {
    return (54 * Channel(pixel, 16) + 183 * Channel(pixel, 8) + 19 * Channel(pixel, 0)) >> 8;
}

void Blur(std::span<const std::uint32_t> from, std::span<std::uint32_t> to, int width, int height,
          int radius, bool horizontal) {
    const int count = 2 * radius + 1;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            int red = 0;
            int green = 0;
            int blue = 0;
            for (int offset = -radius; offset <= radius; ++offset) {
                const int sx = std::clamp(x + (horizontal ? offset : 0), 0, width - 1);
                const int sy = std::clamp(y + (horizontal ? 0 : offset), 0, height - 1);
                const auto sample = from[sy * width + sx];
                red += Channel(sample, 16);
                green += Channel(sample, 8);
                blue += Channel(sample, 0);
            }
            to[y * width + x] = Pixel(red / count, green / count, blue / count);
        }
    }
}

int Grain(int x, int y) {
    auto hash = static_cast<std::uint32_t>(x) * 0x9E3779B9u ^ static_cast<std::uint32_t>(y) * 0x85EBCA6Bu;
    hash ^= hash >> 16;
    hash *= 0x7FEB352Du;
    return static_cast<int>((hash >> 28) & 3) - 1;
}

float EdgeFalloff(float distance, float bezel) {
    const float slope = std::clamp(1.0f - distance / bezel, 0.0f, 1.0f);
    return slope * slope;
}
}

bool GlassMaterial::Update(std::span<const std::uint32_t> sample, int width, int height, bool light,
                           GlassStyle style) {
    const bool resized = width_ != width || height_ != height;
    const bool appearanceChanged = resized || light != light_ || style != style_;
    if (!appearanceChanged && std::equal(sample.begin(), sample.end(), lastSample_.begin(),
                                         [](auto a, auto b) { return ((a ^ b) & 0x00ffffffu) == 0; })) {
        return false;
    }
    lastSample_.assign(sample.begin(), sample.end());
    const bool liquid = style == GlassStyle::Liquid;
    if (resized || style != style_) {
        width_ = width;
        height_ = height;
        const auto size = liquid ? sample.size() : static_cast<std::size_t>(width);
        scratch_.resize(size);
        blurred_.resize(size);
        backdrop_.resize(size);
    }

    if (liquid) {
        const int radius = std::max(1, height / 8);
        Blur(sample, blurred_, width, height, radius, true);
        Blur(blurred_, scratch_, width, height, radius, false);
    } else {
        // Condense the narrow strip into one line, favoring pixels nearest the taskbar.
        const int totalWeight = height * (height + 1) / 2;
        for (int x = 0; x < width; ++x) {
            int red = 0, green = 0, blue = 0;
            for (int y = 0; y < height; ++y) {
                const auto color = sample[y * width + x];
                red += Channel(color, 16) * (y + 1);
                green += Channel(color, 8) * (y + 1);
                blue += Channel(color, 0) * (y + 1);
            }
            scratch_[x] = Pixel(red / totalWeight, green / totalWeight, blue / totalWeight);
        }
        const int horizontalRadius = std::max(2, height + height / 2);
        Blur(scratch_, blurred_, width, 1, horizontalRadius, true);
        Blur(blurred_, scratch_, width, 1, horizontalRadius, true);
    }

    int totalDifference = 0;
    int largestDifference = 0;
    for (std::size_t i = 0; i < scratch_.size(); ++i) {
        const int difference = std::max({std::abs(Channel(scratch_[i], 16) - Channel(backdrop_[i], 16)),
                                         std::abs(Channel(scratch_[i], 8) - Channel(backdrop_[i], 8)),
                                         std::abs(Channel(scratch_[i], 0) - Channel(backdrop_[i], 0))});
        totalDifference += difference;
        largestDifference = std::max(largestDifference, difference);
    }
    if (!appearanceChanged && largestDifference < 14 && totalDifference < static_cast<int>(scratch_.size()) * 2) {
        return false;
    }
    light_ = light;
    style_ = style;
    backdrop_.swap(scratch_);
    return true;
}

void GlassMaterial::Paint(std::span<std::uint32_t> output, int width, int height, bool light) {
    if (style_ == GlassStyle::Liquid) {
        PaintLiquid(output, width, height, light);
    } else {
        PaintFrosted(output, width, height, light);
    }
}

void GlassMaterial::PaintFrosted(std::span<std::uint32_t> output, int width, int height, bool light) {
    const auto tint = light ? Pixel(251, 250, 246) : Pixel(31, 34, 39);
    if (scanlines_.size() < static_cast<std::size_t>(width)) {
        scanlines_.resize(width);
    }
    const int widthScale = std::max(1, width - 1);
    for (int x = 0; x < width; ++x) {
        const int sampleX = x * (width_ - 1) * 256 / widthScale;
        const int left = sampleX >> 8;
        const int right = std::min(left + 1, width_ - 1);
        const auto base = Interpolate(backdrop_[left], backdrop_[right], sampleX & 255);
        const int gray = Luminance(base);
        const auto muted = Interpolate(base, Pixel(gray, gray, gray), 53);
        const auto frosted = Interpolate(muted, tint, light ? 64 : 147);
        const int luma = Luminance(frosted);
        const int contrast = light ? std::max(0, 126 - luma) : std::min(0, 104 - luma);
        scanlines_[x] = Pixel(Channel(frosted, 16) + contrast, Channel(frosted, 8) + contrast,
                              Channel(frosted, 0) + contrast);
    }
    for (int y = 0; y < height; ++y) {
        const int topGlow = std::max(0, 18 - y * 150 / height);
        const int bottomShade = y * 6 / height;
        auto* destination = output.data() + y * width;
        for (int x = 0; x < width; ++x) {
            const auto color = scanlines_[x];
            const int finish = topGlow - bottomShade + Grain(x, y);
            destination[x] = Pixel(Channel(color, 16) + finish, Channel(color, 8) + finish,
                                   Channel(color, 0) + finish);
        }
    }
}

void GlassMaterial::PrepareLiquidGeometry(int width, int height) {
    if (liquidColumns_.size() == static_cast<std::size_t>(width) &&
        liquidRows_.size() == static_cast<std::size_t>(height) &&
        liquidSourceWidth_ == width_ && liquidSourceHeight_ == height_) {
        return;
    }
    liquidColumns_.resize(width);
    liquidRows_.resize(height);
    scanlines_.resize(static_cast<std::size_t>(width) * 2);
    liquidSourceWidth_ = width_;
    liquidSourceHeight_ = height_;

    const float inverseWidth = 1.0f / std::max(1, width - 1);
    const float inverseHeight = 1.0f / std::max(1, height - 1);
    // Size the lens profile from the bar height so its bevel scales on high-DPI displays.
    const float bezel = std::max(3.0f, height * 0.23f);
    const float glintWidth = std::max(1.5f, height * 0.032f);
    for (int x = 0; x < width; ++x) {
        const float nx = x * inverseWidth;
        const float leftBend = EdgeFalloff(static_cast<float>(x), bezel);
        const float rightBend = EdgeFalloff(static_cast<float>(width - 1 - x), bezel);
        const float sampleX = nx + (leftBend - rightBend) * bezel * 0.78f * inverseWidth;
        const int sx = static_cast<int>(std::clamp(sampleX, 0.0f, 1.0f) * (width_ - 1) * 256.0f);
        const int left = sx >> 8;
        liquidColumns_[x] = {left, std::min(left + 1, width_ - 1), sx & 255,
                             116.0f - 44.0f * nx, 24.0f + 28.0f * nx, leftBend * 36.0f, rightBend * 21.0f};
    }
    for (int y = 0; y < height; ++y) {
        const float fromTop = static_cast<float>(y);
        const float fromBottom = static_cast<float>(height - 1 - y);
        const float topBend = EdgeFalloff(fromTop, bezel);
        const float bottomBend = EdgeFalloff(fromBottom, bezel);
        // Bend the adjacent image strip inward at both edges. Most of the face stays flat.
        const float sampleY = 1.0f - fromTop * inverseHeight - 0.23f * topBend + 0.18f * bottomBend;
        const float topGlint = EdgeFalloff(std::abs(fromTop - glintWidth), glintWidth * 2.4f);
        const float bottomGlint = EdgeFalloff(std::abs(fromBottom - glintWidth), glintWidth * 2.4f);
        const float seam = EdgeFalloff(fromTop, glintWidth * 0.9f);
        const int sy = static_cast<int>(std::clamp(sampleY, 0.0f, 1.0f) * (height_ - 1) * 256.0f);
        const int upper = sy >> 8;
        liquidRows_[y] = {upper, std::min(upper + 1, height_ - 1), sy & 255,
                          static_cast<int>(22.0f * seam + 7.0f * bottomBend), topGlint, bottomGlint};
    }
}

void GlassMaterial::PaintLiquid(std::span<std::uint32_t> output, int width, int height, bool light) {
    PrepareLiquidGeometry(width, height);
    const auto tint = light ? Pixel(245, 248, 252) : Pixel(24, 29, 36);
    const auto highlight = light ? Pixel(255, 255, 255) : Pixel(212, 231, 251);
    int cachedRows[2] = {-1, -1};
    const auto horizontal = [&](int sourceRow) -> const std::uint32_t* {
        // Bilinear sampling uses adjacent source rows, which always occupy different slots.
        const int slot = sourceRow & 1;
        auto* line = scanlines_.data() + slot * width;
        if (cachedRows[slot] != sourceRow) {
            const auto* source = backdrop_.data() + sourceRow * width_;
            for (int x = 0; x < width; ++x) {
                const auto& column = liquidColumns_[x];
                line[x] = Interpolate(source[column.left], source[column.right], column.weight);
            }
            cachedRows[slot] = sourceRow;
        }
        return line;
    };
    for (int y = 0; y < height; ++y) {
        const auto& row = liquidRows_[y];
        const auto* upper = horizontal(row.upper);
        const auto* lower = horizontal(row.lower);
        auto* destination = output.data() + y * width;
        for (int x = 0; x < width; ++x) {
            const auto& column = liquidColumns_[x];
            const auto refracted = Interpolate(upper[x], lower[x], row.weight);
            const int gray = Luminance(refracted);
            const auto muted = Interpolate(refracted, Pixel(gray, gray, gray), 25);
            const auto glass = Interpolate(muted, tint, light ? 52 : 131);
            const int luma = Luminance(glass);
            const int contrast = light ? std::max(0, 131 - luma) : std::min(0, 101 - luma);
            const int rim = static_cast<int>(row.topGlint * column.topHighlight +
                                             row.bottomGlint * column.bottomHighlight +
                                             column.leftHighlight + column.rightHighlight);
            const int finish = contrast - row.edgeShade;
            const auto surface = Pixel(Channel(glass, 16) + finish, Channel(glass, 8) + finish,
                                       Channel(glass, 0) + finish);
            destination[x] = Interpolate(surface, highlight, rim);
        }
    }
}

void GlassMaterial::Reset() {
    width_ = 0;
    height_ = 0;
}
