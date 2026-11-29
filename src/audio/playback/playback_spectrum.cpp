#include "playback_spectrum.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace dockadia {
namespace {

constexpr float Tau = 2.f * std::numbers::pi_v<float>;

}

float PlaybackReference::Advance(float rms, float seconds) {
    if (rms < PlaybackSignalFloor) {
        quietSeconds_ = std::min(1.2f, quietSeconds_ + seconds);
        if (quietSeconds_ >= 1.2f) level_ = 0.f;
    } else {
        // Follow playback gain across phrases and keep the contrast within each beat.
        const float time = rms > level_ ? .48f : 2.7f;
        level_ = level_ > 0.f ? std::lerp(level_, rms, 1.f - std::exp(-seconds/time)) : rms;
        quietSeconds_ = 0.f;
    }
    return level_;
}

void PlaybackSpectrum::Configure(unsigned sampleRate) {
    const auto size = std::bit_ceil(std::clamp(sampleRate / 24, 512u, 8192u));
    samples_.resize(size);
    fft_.resize(size);
    rotations_.resize(size / 2);
    window_.resize(size);
    reverse_.resize(size);
    bins_.resize(size / 2);
    hop_ = size / 4;
    hopSeconds_ = static_cast<float>(hop_) / static_cast<float>(sampleRate);
    onsetDecay_ = std::exp(-hopSeconds_/.105f);

    float windowPower{};
    for (unsigned i = 0; i < size; ++i) {
        window_[i] = .5f - .5f*std::cos(Tau*static_cast<float>(i)/static_cast<float>(size));
        windowPower += window_[i]*window_[i];
        if (i) reverse_[i] = (reverse_[i / 2] >> 1) | ((i & 1u) ? size / 2 : 0u);
    }
    powerScale_ = .5f / (static_cast<float>(size)*windowPower);

    unsigned band{};
    for (unsigned k = 0; k < size / 2; ++k) {
        const float phase = -Tau*static_cast<float>(k)/static_cast<float>(size);
        rotations_[k] = {std::cos(phase), std::sin(phase)};
        const float frequency = static_cast<float>(k)*static_cast<float>(sampleRate)/static_cast<float>(size);
        while (band + 2 < PlaybackBandCenters.size() && frequency > PlaybackBandCenters[band + 1]) ++band;
        const auto low = PlaybackBandCenters[band];
        const auto high = PlaybackBandCenters[band + 1];
        const float blend = std::clamp(std::log(std::max(frequency,low)/low)/std::log(high/low), 0.f, 1.f);
        bins_[k] = {band, blend};
    }
    // A zero-weight sentinel excludes frequencies outside the useful musical range.
    for (unsigned k = 0; k < size / 2; ++k) {
        const float frequency = static_cast<float>(k)*static_cast<float>(sampleRate)/static_cast<float>(size);
        if (frequency < 26.f || frequency > 18000.f)
            bins_[k].band = static_cast<unsigned>(PlaybackBandCenters.size());
    }
    Reset();
}

void PlaybackSpectrum::Reset() {
    std::fill(samples_.begin(), samples_.end(), std::complex<float>{});
    cursor_ = nonzero_ = 0;
    untilTransform_ = hop_;
    reference_ = {};
    previous_ = {};
    levels_ = {};
}

void PlaybackSpectrum::Push(float left, float right) {
    const auto empty = std::complex<float>{};
    if (samples_[cursor_] != empty) --nonzero_;
    if (left != 0.f || right != 0.f) ++nonzero_;
    samples_[cursor_] = {left, right};
    cursor_ = (cursor_ + 1) & static_cast<unsigned>(samples_.size() - 1);
    if (--untilTransform_ != 0) return;
    untilTransform_ = hop_;
    if (nonzero_) Transform();
    else {
        reference_.Advance(0.f, hopSeconds_);
        previous_ = {};
        levels_ = {};
    }
}

void PlaybackSpectrum::Transform() {
    const auto size = static_cast<unsigned>(samples_.size());
    for (unsigned i = 0; i < size; ++i)
        fft_[reverse_[i]] = samples_[(cursor_ + i) & (size - 1)] * window_[i];
    for (unsigned step = 2; step <= size; step *= 2) {
        const auto half = step / 2;
        const auto stride = size / step;
        for (unsigned start = 0; start < size; start += step) {
            for (unsigned i = 0; i < half; ++i) {
                const auto even = fft_[start + i];
                const auto odd = fft_[start + half + i] * rotations_[i * stride];
                fft_[start + i] = even + odd;
                fft_[start + half + i] = even - odd;
            }
        }
    }

    PlaybackBands power{}, compressed{};
    for (unsigned k = 1; k < size / 2; ++k) {
        const auto [band, nextWeight] = bins_[k];
        if (band >= power.size()) continue;
        // In the packed stereo FFT, conjugate bins together retain both channels' power.
        const float energy = (std::norm(fft_[k]) + std::norm(fft_[size-k])) * powerScale_;
        power[band] += energy * (1.f-nextWeight);
        power[band + 1] += energy * nextWeight;
    }
    float totalPower{};
    for (const float bandPower : power) totalPower += bandPower;
    levels_.reference = reference_.Advance(std::sqrt(totalPower), hopSeconds_);
    const float gain = levels_.reference > 0.f ? 20.f/levels_.reference : 0.f;
    for (unsigned i = 0; i < power.size(); ++i) {
        levels_.rms[i] = std::sqrt(power[i]);
        compressed[i] = levels_.rms[i] > PlaybackSignalFloor ? std::log1p(gain*levels_.rms[i]) : 0.f;
        // Positive spectral flux marks attacks. Neighbours suppress vibrato crossing a bin boundary.
        const float neighbour = std::max(previous_[i ? i-1 : i],
                                         previous_[std::min<std::size_t>(i+1, power.size()-1)]);
        const float change = compressed[i] - std::max(previous_[i], .76f*neighbour);
        const float onset = std::clamp((change - .065f)*.77f, 0.f, 1.f);
        levels_.onset[i] = std::max(onset, levels_.onset[i]*onsetDecay_);
    }
    previous_ = compressed;
}

}
