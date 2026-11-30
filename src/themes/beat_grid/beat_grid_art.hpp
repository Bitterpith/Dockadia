#pragma once

#include "beat_grid_palette.hpp"
#include <cmath>

namespace dockadia::beat_grid {

inline constexpr float PadWidth = .925f;
inline constexpr float PadRadius = .158f;

inline unsigned Weight(float alpha) {
    return static_cast<unsigned>(std::lround(256.f * std::clamp(alpha, 0.f, 1.f)));
}

inline float PadDistance(float u, float v) {
    constexpr float inner = PadWidth * .5f - PadRadius;
    const float x = std::abs(u) - inner, y = std::abs(v) - inner;
    return std::hypot(std::max(0.f, x), std::max(0.f, y)) + std::min(0.f, std::max(x, y)) - PadRadius;
}

struct GlowColors {
    std::uint32_t wash{}, body{}, core{}, ripple{};
};

inline GlowColors MakeGlowColors(ColumnPalette local, std::uint32_t face) {
    const float base = ToOklab(face).l;
    const auto tint = EmissionTint(local);
    const float pale = Ease((base - .48f) / .28f);
    const float chroma = Chroma(tint);
    const float colour = Ease((chroma - .016f) / .022f);
    const auto shade = [&](float lightness, float scale, float limit) {
        const float gain = std::min(scale, limit / std::max(chroma, .001f));
        return ToPixel({lightness, tint.a * gain, tint.b * gain});
    };
    // The wash carries hue close to the surface's lightness. Ripples and
    // peaks have progressively more depth on light bars and lift on dark bars.
    const float wash = std::clamp(base + std::lerp(.16f, -.045f, pale), .39f, .94f);
    const float body = std::clamp(base + std::lerp(.29f, -.125f, pale), .48f, .78f);
    const float core = std::clamp(base + std::lerp(.40f, -.30f, pale), .56f, .83f);
    // The moving crest is translucent. Give it a distinct tint on light faces
    // before compositing, with a smooth transition through midtones.
    const float paleRipple = Ease((base - .60f) / .18f);
    const float ripple = std::lerp(body, base - .17f, paleRipple);
    const float bodyChroma = std::lerp(1.22f, 2.60f, colour);
    // Give sampled pastels a richer version of their own hue. Neutral
    // windows stay close to silver even when the light is intense.
    // Give the ambient wash more colour on pale pads at the existing opacity.
    const float washChroma = std::lerp(.90f, 1.90f, colour) +
        Ease((base - .60f) / .20f) * std::lerp(.65f, .35f, colour);
    return {shade(wash, washChroma, .115f),
            shade(body, bodyChroma, .153f),
            shade(core, std::lerp(1.50f, 2.75f, colour) * 2.49f + 3.f * pale * (1.f - colour), .225f),
            shade(ripple, bodyChroma + paleRipple * std::lerp(5.f, .6f, colour), .153f)};
}

}
