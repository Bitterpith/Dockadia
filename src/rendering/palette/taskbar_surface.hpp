#pragma once

#include "page_colors.hpp"

namespace dockadia {

inline PageColors NeutralTaskbarPalette(bool darkText) {
    PageColors palette;
    palette.background.fill(ToOklab(darkText ? 0xffd9dfe5u : 0xff222b35u));
    return palette;
}

inline Oklab TaskbarSurfaceAt(const PageColors& page, float position) {
    return page.seam ? SurfaceAt(*page.seam,position) : PageSurfaceAt(page,position);
}

inline Oklab TaskbarBaseTone(Oklab surface, float paleShade = .021f) {
    const float lowLight = 1.f - PageEase(surface.l / .34f);
    const float pale = PageEase((surface.l - .52f) / .30f);
    const float lifted = .5f * (surface.l + .214f + std::hypot(surface.l - .214f, .061f));
    auto tone = MixOklab(surface, {surface.l, -.004f, -.011f},
                        lowLight * (1.f - PageEase(Chroma(surface) / .022f)));
    tone.l = lifted - paleShade * pale;
    return tone;
}

}
