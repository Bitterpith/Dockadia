#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace dockadia {

struct Oklab {
    float l{}, a{}, b{};
    bool operator==(const Oklab&) const = default;
};

inline Oklab MixOklab(Oklab from, Oklab to, float amount) {
    return {std::lerp(from.l,to.l,amount), std::lerp(from.a,to.a,amount), std::lerp(from.b,to.b,amount)};
}

inline float Chroma(Oklab color) {
    return std::sqrt(color.a*color.a + color.b*color.b);
}

inline float ColorDistanceSquared(Oklab a, Oklab b) {
    const Oklab d{a.l-b.l, a.a-b.a, a.b-b.b};
    return d.l*d.l + d.a*d.a + d.b*d.b;
}

// Oklab's sRGB matrices, https://bottosson.github.io/posts/oklab/.
inline Oklab ToOklab(std::uint32_t pixel) {
    static const auto linear = [] {
        std::array<float, 256> table{};
        for (unsigned i = 0; i < table.size(); ++i) {
            const float value = static_cast<float>(i)/255.f;
            table[i] = value <= .04045f ? value/12.92f : std::pow((value+.055f)/1.055f, 2.4f);
        }
        return table;
    }();
    const float r = linear[(pixel >> 16) & 255], g = linear[(pixel >> 8) & 255], b = linear[pixel & 255];
    const float l = std::cbrt(.4122214708f*r + .5363325363f*g + .0514459929f*b);
    const float m = std::cbrt(.2119034982f*r + .6806995451f*g + .1073969566f*b);
    const float s = std::cbrt(.0883024619f*r + .2817188376f*g + .6299787005f*b);
    return {.2104542553f*l + .7936177850f*m - .0040720468f*s,
           1.9779984951f*l - 2.4285922050f*m + .4505937099f*s,
            .0259040371f*l + .7827717662f*m - .8086757660f*s};
}

inline std::array<float, 3> LinearSrgb(Oklab color) {
    const float l = color.l + .3963377774f*color.a + .2158037573f*color.b;
    const float m = color.l - .1055613458f*color.a - .0638541728f*color.b;
    const float s = color.l - .0894841775f*color.a - 1.2914855480f*color.b;
    const float ll = l*l*l, mm = m*m*m, ss = s*s*s;
    return { 4.0767416621f*ll - 3.3077115913f*mm + .2309699292f*ss,
            -1.2684380046f*ll + 2.6097574011f*mm - .3413193965f*ss,
             -.0041960863f*ll - .7034186147f*mm + 1.7076147010f*ss};
}

inline std::array<float, 3> DisplayColor(Oklab color) {
    const auto inGamut = [](const auto& rgb) {
        return std::all_of(rgb.begin(),rgb.end(),[](float value) { return value >= -.00001f && value <= 1.00001f; });
    };
    auto rgb = LinearSrgb(color);
    if (inGamut(rgb)) return rgb;

    // Reduce chroma along the same hue to fit sRGB without clipping individual channels.
    float low = 0.f, high = 1.f;
    for (int i = 0; i < 8; ++i) {
        const float mid = (low+high)*.5f;
        if (inGamut(LinearSrgb({color.l, color.a*mid, color.b*mid}))) low = mid;
        else high = mid;
    }
    return LinearSrgb({color.l, color.a*low, color.b*low});
}

inline std::uint32_t ToPixel(Oklab color) {
    const auto rgb = DisplayColor(color);
    const auto channel = [](float value) {
        const float v = std::clamp(value,0.f,1.f);
        const float srgb = v <= .0031308f ? 12.92f*v : 1.055f*std::pow(v,1.f/2.4f)-.055f;
        return static_cast<unsigned>(srgb*255.f+.5f);
    };
    return 0xff000000u | (channel(rgb[0]) << 16) | (channel(rgb[1]) << 8) | channel(rgb[2]);
}

}
