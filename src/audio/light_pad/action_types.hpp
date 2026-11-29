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
    std::span<const float, HopSize * 2> pcm;
    const ComplexFrame &spectrum;
    std::span<const float, Bins> power;
    std::uint64_t samples;
    float rms;
    double Time() const { return double(samples) / SampleRate; }
};
struct CurveObservation {
    float value{}, background{}, residual{};
};
struct Candidate {
    double sourceTime{}, availableAt{};
    float strength{}, confidence{};
    unsigned evidence{};
    Profile profile;
};
struct Event {
    std::uint32_t id{}, kind{}, evidence{}, relatedAction{}; // action, tone enter, tone change, release
    double sourceTime{}, availableAt{};
    float strength{}, confidence{}, hz{}, delta{};
    Profile profile;
};
} // namespace dockadia::audio::detector
