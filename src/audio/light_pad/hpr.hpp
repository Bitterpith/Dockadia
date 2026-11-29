#pragma once

#include "dsp.hpp"
#include "light_pad_analysis.hpp"
#include <numeric>

namespace dockadia::audio {

// Native port of the original "always partitioned" CausalHPR. In particular,
// the temporal median uses the observed prefix, including even prefix counts.
class CausalHpr {
  public:
    static constexpr unsigned Bins = dsp::ShortSize / 2 + 1;
    using BinsArray = std::array<float, Bins>;
    std::array<float, 4> levels{};
    std::array<float, 4> positions{.15f, .32f, .58f, .87f};

    void Push(const BinsArray &power) {
        BinsArray magnitude{}, transients{}, hp{}, nextLog{};
        float sum{};
        for (unsigned k = 0; k < Bins; ++k) {
            magnitude[k] = std::sqrt(power[k]);
            sum += power[k];
        }
        history_[cursor_] = magnitude;
        cursor_ = (cursor_ + 1) % history_.size();
        count_ = std::min(count_ + 1, unsigned(history_.size()));
        const float total = std::sqrt(sum), ref = std::max({total, reference_, dsp::Floor});
        float mass{}, frequency{};
        for (unsigned k = 0; k < Bins; ++k) {
            std::array<float, 17> scratch{};
            for (unsigned h = 0; h < count_; ++h)
                scratch[h] = history_[h][k];
            std::sort(scratch.begin(), scratch.begin() + count_);
            const float horizontal =
                count_ & 1u ? scratch[count_ / 2] : .5f * (scratch[count_ / 2 - 1] + scratch[count_ / 2]);
            for (int f = -8; f <= 8; ++f)
                scratch[unsigned(f + 8)] = magnitude[unsigned(std::clamp(int(k) + f, 0, int(Bins) - 1))];
            const float vertical = dsp::Median(scratch.data(), 17);
            const float h = horizontal * horizontal, v = vertical * vertical;
            hp[k] = power[k] * h / (h + 2.89f * v + 1e-20f);
            const float pp = power[k] * v / (v + 2.89f * h + 1e-20f);
            nextLog[k] = std::log1p(20 * magnitude[k] / ref);
            const float previous = std::max({log_[k ? k - 1 : k], log_[k], log_[std::min(k + 1, Bins - 1)]});
            const float novelty = std::max(0.f, nextLog[k] - previous - .04f);
            const float rise = std::max(0.f, magnitude[k] - previousMagnitude_[k]);
            transients[k] =
                pp * dsp::Clamp(2.2f * novelty) + .28f * power[k] * dsp::Clamp(rise / (magnitude[k] + 1e-12f));
            const float hz = float(k) * SampleRate / dsp::ShortSize;
            if (hz > 40 && hz < 1900) {
                mass += transients[k];
                frequency += transients[k] * std::log(hz);
            }
        }
        log_ = nextLog;
        previousMagnitude_ = magnitude;
        if (mass > .03f * sum && total > dsp::Floor)
            adaptive_ = dsp::Follow(adaptive_, std::clamp(2.f * std::exp(frequency / (mass + 1e-20f)), 350.f, 1600.f),
                                    4.f, 4.f);
        std::array<float, 4> energy{}, weightSum{}, center{};
        for (unsigned k = 0; k < Bins; ++k) {
            const float hz = float(k) * SampleRate / dsp::ShortSize;
            const float heavy = 1 / (1 + (hz / adaptive_) * (hz / adaptive_));
            const float bass = 1 / (1 + std::pow(hz / 220.f, 4.f));
            const std::array weights{transients[k] * heavy, hp[k] * bass, hp[k] * (1 - bass),
                                     transients[k] * (1 - heavy)};
            for (unsigned r = 0; r < 4; ++r) {
                energy[r] += weights[r];
                if (r != 1) {
                    weightSum[r] += weights[r];
                    center[r] += weights[r] * std::log2(std::max(hz, 30.f));
                }
            }
        }
        if (total < dsp::Floor) {
            quiet_ += float(dsp::Dt);
            if (quiet_ >= 1.2f)
                reference_ = 0;
        } else {
            reference_ = reference_ ? dsp::Follow(reference_, total, .48f, 2.7f) : total;
            quiet_ = 0;
        }
        constexpr std::array holdTime{.075f, .03f, .03f, .04f};
        constexpr std::array attack{.014f, .060f, .065f, .009f}, release{.115f, .240f, .220f, .065f};
        constexpr std::array anchors{.15f, .32f, .58f, .87f}, centers{180.f, 100.f, 700.f, 4000.f};
        for (unsigned r = 0; r < 4; ++r) {
            held_[r] = std::max(energy[r], held_[r] * std::exp(-float(dsp::Dt) / holdTime[r]));
            const float raw = std::sqrt(held_[r]);
            float relative = dsp::Clamp((raw / (total + 1e-12f) - .035f) / .18f);
            relative = relative * relative * (3 - 2 * relative);
            const float target = total < dsp::Floor ? 0 : raw / (raw + .32f * reference_ + 1e-12f) * relative;
            levels[r] = dsp::Follow(levels[r], target, attack[r], release[r]);
            const float shift = weightSum[r] > 1e-14f ? .018f * (center[r] / weightSum[r] - std::log2(centers[r])) : 0;
            positions[r] = dsp::Follow(positions[r], anchors[r] + std::clamp(shift, -.055f, .055f), .7f, .7f);
        }
    }

  private:
    std::array<BinsArray, 11> history_{};
    BinsArray log_{}, previousMagnitude_{};
    std::array<float, 4> held_{};
    unsigned cursor_{}, count_{};
    float adaptive_{550}, reference_{}, quiet_{};
};

// Preserve the web reference's 30 Hz HPR decisions, independently of render
// frame rate. Only the two retained roles produce events in the native splice.
class HprEventClock {
  public:
    template <class Sink> void Push(const CausalHpr &hpr, double now, Sink &&emit) {
        const auto index = steps_++;
        if (index != static_cast<std::uint64_t>((views_ * (1. / 30)) / dsp::Dt))
            return;
        ++views_;
        const double time = std::round(now * 1e4) / 1e4;
        const double step = lastTime_ < 0 ? 1. / 30 : std::min(.1, time - lastTime_);
        lastTime_ = time;
        for (unsigned r = 0; r < 2; ++r) {
            const unsigned original = r ? 3u : 1u;
            const float value = std::round(hpr.levels[original] * 1e4f) / 1e4f;
            const float position = std::round(hpr.positions[original] * 1e4f) / 1e4f;
            levels[r] = value;
            positions[r] = r ? std::clamp(.845f + .5f * (position - .87f), .82f, .87f) : .625f;
            const bool peak = previous_[r] >= before_[r] && previous_[r] > value;
            if (peak && previous_[r] - valley_[r] > .055f && previous_[r] > .10f && time - last_[r] > .14) {
                emit(PadEvent{0, time - step, now, dsp::Clamp(.25f + .8f * previous_[r]), positions[r],
                              r ? PadRole::Detail : PadRole::Body});
                last_[r] = time;
                valley_[r] = previous_[r];
            }
            valley_[r] = std::min(valley_[r], value);
            before_[r] = previous_[r];
            previous_[r] = value;
        }
    }
    std::array<float, 2> levels{}, positions{.625f, .845f};

  private:
    std::uint64_t steps_{}, views_{};
    double lastTime_{-1};
    std::array<float, 2> before_{}, previous_{}, valley_{};
    std::array<double, 2> last_{-100, -100};
};

} // namespace dockadia::audio
