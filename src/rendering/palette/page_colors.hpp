#pragma once

#include "perceptual_color.hpp"

#include <optional>

namespace dockadia {

using SeamColors = std::array<Oklab, 12>;

struct PageColors {
    std::array<Oklab, 5> background{};
    Oklab primary{}, secondary{};
    std::optional<SeamColors> seam;
    bool operator==(const PageColors&) const = default;
};

inline constexpr float PageColorTransitionSeconds = 1.25f;

inline float PageEase(float value) {
    const float t = std::clamp(value, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

template <std::size_t Count>
inline Oklab SurfaceAt(const std::array<Oklab, Count>& colors, float position) {
    static_assert(Count >= 2);
    const float last = static_cast<float>(Count - 1);
    const float index = std::clamp(position * (last + 1.f) - .5f, 0.f, last);
    const auto lower = std::min(static_cast<std::size_t>(index), Count - 2);
    return MixOklab(colors[lower], colors[lower + 1], index - static_cast<float>(lower));
}

inline Oklab PageSurfaceAt(const PageColors& page, float position) {
    return SurfaceAt(page.background, position);
}

inline Oklab PageAccentAt(const PageColors& page, float position) {
    return MixOklab(page.primary, page.secondary, PageEase((position - .25f) / .5f));
}

inline Oklab PageLightTint(Oklab surface, Oklab accent) {
    const auto chroma = Chroma(surface);
    const float mix = Chroma(accent) >= .023f ? .12f + .66f * (1.f - PageEase((chroma - .013f) / .038f)) : 0.f;
    return MixOklab(surface, accent, mix);
}

inline float PageColorDelay(float position) {
    const float distance = std::min(std::abs(position - .27f), std::abs(position - .74f));
    return .14f * PageEase(distance / .27f);
}

inline float PageColorBlend(float progress, float delay) {
    const float t = std::clamp((progress - delay) / (1.f - delay), 0.f, 1.f);
    return t * t * t * (10.f + t * (6.f * t - 15.f));
}

}
