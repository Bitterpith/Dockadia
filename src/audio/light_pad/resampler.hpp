#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace dockadia::audio {

// Causal, phase-table windowed-sinc conversion. The filter delay is paid in
// real time; no look-ahead, discarded packets or channel summation is used.
class StereoResampler {
  public:
    void Configure(unsigned rate) {
        rate_ = rate;
        samples_ = 0;
        next_ = rate;
        cursor_ = 0;
        taps_ = std::max(128u, static_cast<unsigned>(std::ceil(128. * rate / 48000.)));
        taps_ += taps_ & 1u;
        history_.assign(taps_, {});
        coefficients_.resize(Phases * taps_);
        const double cutoff = .46 * std::min(24000u, rate) / rate;
        const double delay = (taps_ - 1) * .5;
        for (unsigned phase = 0; phase < Phases; ++phase) {
            double sum{};
            for (unsigned j = 0; j < taps_; ++j) {
                const double t = j - delay - double(phase) / Phases;
                const double x = 2 * std::numbers::pi * cutoff * t;
                const double sinc = std::abs(x) < 1e-12 ? 1. : std::sin(x) / x;
                const double z = 2. * j / (taps_ - 1);
                const double window =
                    .42 - .5 * std::cos(std::numbers::pi * z) + .08 * std::cos(2 * std::numbers::pi * z);
                const auto value = static_cast<float>(2 * cutoff * sinc * window);
                coefficients_[phase * taps_ + j] = value;
                sum += value;
            }
            for (unsigned j = 0; j < taps_; ++j)
                coefficients_[phase * taps_ + j] /= static_cast<float>(sum);
        }
    }

    template <class Sink> void Push(float left, float right, Sink &&sink) {
        if (rate_ == 24000) {
            sink(left, right);
            return;
        }
        history_[cursor_] = {left, right};
        ++samples_;
        while (samples_ * 24000 >= next_) {
            const auto phase = static_cast<unsigned>((samples_ * 24000 - next_) * Phases / 24000);
            // For input rates below 24 kHz several outputs can share a sample.
            const unsigned whole = phase / Phases;
            const auto *filter = coefficients_.data() + (phase % Phases) * taps_;
            std::array<float, 2> output{};
            unsigned index = (cursor_ + taps_ - whole % taps_) % taps_;
            for (unsigned j = 0; j < taps_; ++j) {
                output[0] += filter[j] * history_[index][0];
                output[1] += filter[j] * history_[index][1];
                index = index ? index - 1 : taps_ - 1;
            }
            sink(output[0], output[1]);
            next_ += rate_;
        }
        cursor_ = (cursor_ + 1) % taps_;
    }

  private:
    static constexpr unsigned Phases = 512;
    unsigned rate_{24000}, taps_{}, cursor_{};
    std::uint64_t samples_{}, next_{};
    std::vector<std::array<float, 2>> history_;
    std::vector<float> coefficients_;
};

} // namespace dockadia::audio
