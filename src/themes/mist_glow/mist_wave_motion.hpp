#pragma once

#include "audio/playback/playback_spectrum.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace dockadia::mist_wave {

inline constexpr float Tau = 2.f * std::numbers::pi_v<float>;

struct Strand {
    float cycles, angle, drift, amplitude, intensity, pitch;
    std::uint32_t tint;
};
inline constexpr Strand Strands[]{
    {2.70f, .28f, .42f, 17.7f, .77f, .08f, 0xff9be5f4},
    {3.15f, 3.21f, -.44f, 12.3f, .32f, .30f, 0xff85b9fa},
    {3.65f, 1.29f, .51f, 17.4f, .72f, .49f, 0xffd4a8fc},
    {3.32f, 4.67f, -.43f, 14.4f, .59f, .66f, 0xffffb4cf},
    {4.55f, .92f, .62f, 10.4f, .34f, .82f, 0xffffd2a4},
    {4.15f, 3.65f, -.57f, 15.2f, .52f, .94f, 0xffa9d7ff},
};
inline constexpr std::size_t StrandCount = std::size(Strands);

inline float Smooth(float value) {
    const float t = std::clamp(value, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

inline float Gaussian(float distance) { return std::exp(-.5f * distance * distance); }

struct MotionEnvelope {
    float value{}, velocity{};

    void Follow(float target, float dt, float response) {
        const float error = value - target;
        const float slope = velocity + response * error;
        const float decay = std::exp(-dt * response);
        value = target + (error + slope * dt) * decay;
        velocity = (velocity - response * slope * dt) * decay;
        if (target == 0.f && std::abs(value) < .001f && std::abs(velocity) < .009f)
            value = velocity = 0.f;
    }
};

class AudioEnvelope {
public:
    void Advance(float dt, float volume, const SpectrumLevels& spectrum) {
        const float activity = Smooth((volume - .025f) / .45f);
        opening_.Follow(activity, dt, activity > opening_.value ? 14.f : 7.f);
        for (unsigned i = 0; i < notes_.size(); ++i) {
            const float pitch = static_cast<float>(i) / (notes_.size() - 1);
            const float tone = RelativePlaybackLevel(spectrum.rms[i], spectrum.reference, .48f);
            const float hit = spectrum.onset[i] * std::min(1.f, 1.67f * tone);
            const float response = std::lerp(14.f, 21.f, pitch);
            tones_[i].Follow(tone, dt, tone > tones_[i].value ? response : response * .70f);
            attacks_[i].Follow(hit, dt, hit > attacks_[i].value ? 34.f : 15.f);
            notes_[i] = std::max(0.f, tones_[i].value);
            accents_[i] = std::max(0.f, attacks_[i].value);
        }
    }

    float Opening() const { return opening_.value; }
    const PlaybackBands& Notes() const { return notes_; }
    const PlaybackBands& Accents() const { return accents_; }

private:
    std::array<MotionEnvelope, PlaybackBandCenters.size()> tones_{}, attacks_{};
    MotionEnvelope opening_;
    PlaybackBands notes_{}, accents_{};
};

struct Column {
    PlaybackBands notes{}, peaks{};
    std::array<float, StrandCount> sine{}, cosine{};
};

inline Column MakeColumn(float u, float start, float end) {
    Column column;
    for (unsigned i = 0; i < column.notes.size(); ++i) {
        const float pitch = static_cast<float>(i) / (column.notes.size() - 1);
        const float center = std::lerp(start, end, pitch);
        const float length = std::lerp(.065f, .037f, pitch);
        column.notes[i] = Gaussian((u - center) / length);
        column.peaks[i] = Gaussian((u - center) / (length * .68f));
    }
    for (unsigned i = 0; i < StrandCount; ++i) {
        const float theta = Tau * Strands[i].cycles * u + Strands[i].angle;
        column.sine[i] = std::sin(theta);
        column.cosine[i] = std::cos(theta);
    }
    return column;
}

struct Sample {
    float strike{};
    std::array<float, StrandCount> offsets{};
};

class Field {
public:
    void Advance(float dt, float opening, const PlaybackBands& tones, const PlaybackBands& attacks) {
        opening_ = Smooth(opening);
        tones_ = tones;
        attacks_ = attacks;
        for (unsigned s = 0; s < StrandCount; ++s) {
            const auto& strand = Strands[s];
            float sum{}, total{};
            for (unsigned band = 0; band < tones.size(); ++band) {
                const float pitch = static_cast<float>(band) / (tones.size() - 1);
                const float weight = Gaussian((pitch - strand.pitch) / .19f);
                sum += weight * (tones[band] + .28f * attacks[band]);
                total += weight;
            }
            energy_[s] = sum / total;
            phase_[s] = std::remainder(phase_[s] + strand.drift * dt * opening_ * (.85f + energy_[s]), Tau);
            sine_[s] = std::sin(phase_[s]);
            cosine_[s] = std::cos(phase_[s]);
        }
    }

    Sample At(const Column& column) const {
        if (opening_ == 0.f) return {};
        float energy{}, accents{};
        for (unsigned band = 0; band < tones_.size(); ++band) {
            energy += tones_[band] * column.notes[band];
            accents += attacks_[band] * column.peaks[band];
        }
        const float swell = energy / (.72f + energy);
        Sample sample;
        sample.strike = accents / (.56f + accents);
        for (unsigned s = 0; s < StrandCount; ++s) {
            const auto& strand = Strands[s];
            const float wave = column.sine[s] * cosine_[s] + column.cosine[s] * sine_[s];
            const float turn = column.cosine[s] * cosine_[s] - column.sine[s] * sine_[s];
            const float emphasis = .52f + .49f * swell + .53f * sample.strike + .19f * energy_[s];
            const float reach = std::min(20.f, strand.amplitude * emphasis) * opening_;
            sample.offsets[s] = reach * (wave + .13f * sample.strike * turn * strand.drift);
        }
        return sample;
    }

    float Opening() const { return opening_; }
    float Energy(unsigned strand) const { return energy_[strand]; }

private:
    float opening_{};
    PlaybackBands tones_{}, attacks_{};
    std::array<float, StrandCount> phase_{}, energy_{}, sine_{}, cosine_{};
};

}
