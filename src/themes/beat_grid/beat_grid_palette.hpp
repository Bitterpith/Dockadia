#pragma once

#include "rendering/palette/page_palette.hpp"

namespace dockadia::beat_grid {

inline float Ease(float value) { return PageEase(value); }

struct ColumnPalette {
    Oklab surface{}, accent{};
};

inline PageColors DefaultPalette(bool darkText) {
    PageColors page;
    page.background.fill(ToOklab(darkText ? 0xffd9dfe5u : 0xff222b35u));
    return page;
}

inline ColumnPalette ColorsAt(const PageColors& page, float position) {
    if (!page.seam) return {PageSurfaceAt(page, position), PageAccentAt(page, position)};

    const auto& seam = *page.seam;
    const float index = std::clamp(position * seam.size() - .5f, 0.f, static_cast<float>(seam.size() - 1));
    const auto left = std::min(static_cast<std::size_t>(index), seam.size() - 2);
    const float t = index - left;
    const float edge = Ease((ColorDistanceSquared(seam[left], seam[left + 1]) - .010f) / .050f);
    const float blend = std::lerp(t, Ease((t - .20f) / .60f), edge);
    return {MixOklab(seam[left], seam[left + 1], blend), PageAccentAt(page, position)};
}

inline ColumnPalette MixPalette(const ColumnPalette& from, const ColumnPalette& to, float fraction) {
    return {MixOklab(from.surface, to.surface, fraction), MixOklab(from.accent, to.accent, fraction)};
}

inline Oklab EmissionTint(ColumnPalette colors) {
    // Pastel colours are already useful context. Reserve silver-blue for
    // nearly neutral areas without a stable page accent.
    const Oklab silver{colors.surface.l, -.006f, -.014f};
    const float accent = Ease((Chroma(colors.accent) - .023f) / .034f);
    const float local = Ease((Chroma(colors.surface) - .004f) / .022f);
    return MixOklab(MixOklab(silver, colors.accent, accent), colors.surface, local);
}

struct MaterialColors {
    std::uint32_t join{}, gap{}, rim{}, face{};
    bool operator==(const MaterialColors&) const = default;
};

inline MaterialColors MakeMaterial(ColumnPalette colors) {
    const auto seam = colors.surface;
    const float lowLight = 1.f - Ease(seam.l / .34f);
    const float pale = Ease((seam.l - .52f) / .30f);
    const float lifted = .5f * (seam.l + .214f + std::hypot(seam.l - .214f, .061f));
    const float l = lifted - .021f * pale;
    const auto hue = MixOklab(seam, {seam.l, -.004f, -.011f}, lowLight * (1.f - Ease(Chroma(seam) / .022f)));
    const auto color = [&](float lightness, float saturation) {
        return ToPixel({lightness, saturation * hue.a, saturation * hue.b});
    };
    const float relief = std::lerp(.052f, -.089f, pale);
    // Shade just the lip of the rounded face through the crossover of light
    // and dark relief, where the face and seam would otherwise merge.
    const float lip = .032f * (1.f - Ease(std::abs(relief) / .053f));
    const float face = l + relief;
    const float saturation = std::lerp(.98f, .88f, pale);
    return {ToPixel(seam), color(l, 1.f), color(face - lip, saturation), color(face, saturation)};
}

}
