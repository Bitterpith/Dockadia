#pragma once

#include <array>
#include <complex>
#include <vector>

namespace dockadia {

inline constexpr std::array PlaybackBandCenters{
    50.f, 80.f, 125.f, 200.f, 315.f, 500.f, 800.f, 1250.f, 2000.f, 3150.f, 5000.f, 8000.f, 12500.f,
};
using PlaybackBands = std::array<float, PlaybackBandCenters.size()>;

inline constexpr float PlaybackSignalFloor = .000025f;

inline float RelativePlaybackLevel(float rms, float reference, float knee) {
    if (rms < PlaybackSignalFloor || reference <= 0.f) return 0.f;
    return rms / (rms + knee * reference);
}

class PlaybackReference {
public:
    float Advance(float rms, float seconds);

private:
    float level_{}, quietSeconds_{};
};

struct SpectrumLevels {
    PlaybackBands rms{}, onset{};
    float reference{};
};

class PlaybackSpectrum {
public:
    void Configure(unsigned sampleRate);
    void Reset();
    void Push(float left, float right);
    const SpectrumLevels& Levels() const { return levels_; }

private:
    struct Bin {
        unsigned band{};
        float nextWeight{};
    };

    void Transform();

    std::vector<std::complex<float>> samples_, fft_, rotations_;
    std::vector<float> window_;
    std::vector<unsigned> reverse_;
    std::vector<Bin> bins_;
    unsigned cursor_{}, hop_{}, untilTransform_{}, nonzero_{};
    float powerScale_{}, onsetDecay_{}, hopSeconds_{};
    PlaybackReference reference_;
    PlaybackBands previous_{};
    SpectrumLevels levels_{};
};

}
