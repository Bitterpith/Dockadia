#pragma once
// Original Dockadia DSP promoted from the approved research implementation.
#include <cstdint>
#include <memory>
#include <span>
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numbers>
#include <vector>
namespace dockadia::audio {
inline constexpr unsigned SampleRate = 24000, HopSize = 256;
}
namespace dockadia::audio::dsp {
constexpr double Dt = double(HopSize) / SampleRate;
constexpr unsigned ShortSize = 1024, LongSize = 2048;
constexpr float Floor = 0.000025f, Epsilon = 1e-20f;
constexpr float Pi = std::numbers::pi_v<float>;
inline float Clamp(float value, float lo = 0.f, float hi = 1.f) {
    return std::clamp(value, lo, hi);
}
inline float Follow(float old, float target, float rise, float fall) {
    return old + (target - old) * static_cast<float>(1. - std::exp(-Dt / (target > old ? rise : fall)));
}
inline float Semitones(float to, float from) {
    return 12.f * std::log2(std::max(to, 1.f) / std::max(from, 1.f));
}
inline float Median(float *first, unsigned count) {
    std::nth_element(first, first + count / 2, first + count);
    return first[count / 2];
}

// Radix-two FFT of each real channel. Channel powers are averaged afterwards,
// so equal and opposite stereo remains present instead of cancelling.
class Spectrum {
  public:
    explicit Spectrum(unsigned n)
        : size_(n), window_(n), reverse_(n), roots_(n / 2), work_(n), power(n / 2 + 1),
          spectra{std::vector<std::complex<float>>(n / 2 + 1), std::vector<std::complex<float>>(n / 2 + 1)} {
        float energy = 0;
        for (unsigned i = 0; i < n; ++i) {
            window_[i] = .5f - .5f * std::cos(2.f * Pi * float(i) / float(n));
            energy += window_[i] * window_[i];
            if (i)
                reverse_[i] = (reverse_[i / 2] >> 1) | ((i & 1u) ? n / 2 : 0u);
        }
        for (unsigned i = 0; i < n / 2; ++i)
            roots_[i] = std::polar(1.f, -2.f * Pi * float(i) / float(n));
        scale_ = 1.f / (float(n) * energy);
    }
    void Compute(const std::array<std::array<float, 2>, LongSize> &ring, unsigned cursor) {
        std::fill(power.begin(), power.end(), 0.f);
        for (unsigned channel = 0; channel < 2; ++channel) {
            for (unsigned i = 0; i < size_; ++i) {
                const unsigned index = (cursor + LongSize - size_ + i) % LongSize;
                work_[reverse_[i]] = {ring[index][channel] * window_[i], 0.f};
            }
            for (unsigned length = 2; length <= size_; length *= 2) {
                for (unsigned base = 0; base < size_; base += length)
                    for (unsigned j = 0; j < length / 2; ++j) {
                        const auto even = work_[base + j];
                        const auto odd = work_[base + j + length / 2] * roots_[j * size_ / length];
                        work_[base + j] = even + odd;
                        work_[base + j + length / 2] = even - odd;
                    }
            }
            std::copy_n(work_.begin(), size_ / 2 + 1, spectra[channel].begin());
            for (unsigned k = 1; k < size_ / 2; ++k)
                power[k] += std::norm(work_[k]) * scale_;
        }
        for (unsigned k = 1; k < size_ / 2; ++k)
            if (float(k) * SampleRate / float(size_) < 26.f)
                power[k] = 0;
    }

  private:
    unsigned size_;
    float scale_{};
    std::vector<float> window_;
    std::vector<unsigned> reverse_;
    std::vector<std::complex<float>> roots_, work_;

  public:
    std::vector<float> power;
    std::array<std::vector<std::complex<float>>, 2> spectra;
};

} // namespace dockadia::audio::dsp
