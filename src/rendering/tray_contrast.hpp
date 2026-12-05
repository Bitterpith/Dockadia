#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace dockadia {

// Sample equal areas of the delivered BGRA bitmap, in screen orientation.
inline float TaskbarLuminance(std::span<const std::byte> pixels, unsigned width, unsigned height) {
    static const auto linear = [] {
        std::array<float, 256> values{};
        for (unsigned i = 0; i < values.size(); ++i) {
            const float s = i / 255.f;
            values[i] = s <= .04045f ? s / 12.92f : std::pow((s + .055f) / 1.055f, 2.4f);
        }
        return values;
    }();
    const unsigned cols = std::min(width, width >= height ? 128u : 12u);
    const unsigned rows = std::min(height, height >= width ? 128u : 12u);
    float sum{};
    for (unsigned row = 0; row < rows; ++row) {
        const unsigned y = (2 * row + 1) * height / (2 * rows);
        for (unsigned col = 0; col < cols; ++col) {
            const unsigned x = (2 * col + 1) * width / (2 * cols);
            const auto* p = pixels.data() + (static_cast<size_t>(y) * width + x) * 4;
            sum += .0722f * linear[std::to_integer<unsigned>(p[0])] +
                   .7152f * linear[std::to_integer<unsigned>(p[1])] +
                   .2126f * linear[std::to_integer<unsigned>(p[2])];
        }
    }
    return sum / (cols * rows);
}

struct TrayContrast {
    int gray{-1};
    float light{};
    float displayed{};
    bool darkInk{};
    void Update(float sample, float seconds) {
        const bool first = gray < 0;
        light = first ? sample : std::lerp(light, sample, -std::expm1(-seconds / .055f));
        // Keep a narrow dead band around equal black/white contrast.
        darkInk = light >= (first ? .179f : darkInk ? .165f : .195f);
        const float ink = darkInk ? std::clamp((light + .05f) / 7.f - .05f, 0.f, .025f)
                                  : std::clamp((light + .05f) * 7.f - .05f, .79f, 1.f);
        const float srgb = ink <= .0031308f ? 12.92f * ink : 1.055f * std::pow(ink, 1.f / 2.4f) - .055f;
        // Cross the low-contrast midpoint briefly, even if the background stops there.
        const float target = 255.f * srgb;
        displayed = first ? target : std::lerp(displayed, target, -std::expm1(-seconds / .095f));
        gray = static_cast<int>(std::lround(displayed));
    }
};
}
