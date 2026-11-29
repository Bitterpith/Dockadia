#pragma once
#include "dsp.hpp"
#include <optional>

namespace dockadia::audio::detector {
using namespace dsp;
constexpr unsigned Bins = ShortSize / 2 + 1;
using Magnitudes = std::array<float, Bins>;
using ComplexFrame = std::array<std::array<std::complex<float>, Bins>, 2>;

// No light positions, colours, held brightness or render clocks in this API.
struct Profile {
    std::array<float, 3> parts{};
    float centerHz = 200.f, growth{};
};
struct SignalFrame {
    const ComplexFrame &spectrum;
    std::uint64_t samples;
    float rms;
    double Time() const { return double(samples) / SampleRate; }
};
struct Candidate {
    double sourceTime{}, availableAt{};
    float strength{};
    Profile profile;
};
} // namespace dockadia::audio::detector
