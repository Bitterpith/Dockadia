#pragma once

#include "rendering/palette/taskbar_surface.hpp"

namespace dockadia::beat_grid {

inline float Ease(float value) { return PageEase(value); }

struct ColumnPalette {
    Oklab surface{};
};

inline ColumnPalette MixPalette(const ColumnPalette& from, const ColumnPalette& to, float fraction) {
    return {MixOklab(from.surface, to.surface, fraction)};
}

inline Oklab EmissionTint(ColumnPalette colors) {
    const Oklab silver{colors.surface.l, -.006f, -.014f};
    const float local = Ease((Chroma(colors.surface) - .004f) / .022f);
    return MixOklab(silver, colors.surface, local);
}

struct MaterialColors {
    std::uint32_t join{}, gap{}, rim{}, face{};
    bool operator==(const MaterialColors&) const = default;
};

inline MaterialColors MakeMaterial(ColumnPalette colors) {
    const auto seam = colors.surface;
    const auto base = TaskbarBaseTone(seam);
    const float pale = Ease((seam.l - .52f) / .30f);
    const auto color = [&](float lightness, float saturation) {
        return ToPixel({lightness, saturation * base.a, saturation * base.b});
    };
    const float relief = std::lerp(.052f, -.040f, pale);
    // Shade just the lip of the rounded face through the crossover of light
    // and dark relief, where the face and seam would otherwise merge.
    const float lip = .032f * (1.f - Ease(std::abs(relief) / .053f));
    const float face = base.l + relief;
    const float saturation = std::lerp(.98f, .88f, pale);
    return {ToPixel(seam), ToPixel(base), color(face - lip, saturation), color(face, saturation)};
}

}
