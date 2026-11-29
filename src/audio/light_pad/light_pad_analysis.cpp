#include "light_pad_analysis.hpp"
#include "action_detection.hpp"
#include "action_policy.hpp"
#include "hpr.hpp"
#include "resampler.hpp"

#include <atomic>

namespace dockadia::audio {

struct LightPadAnalysis::Impl {
    explicit Impl(unsigned rate) {
        static std::atomic<std::uint64_t> generation{};
        frame.generation = ++generation;
        resampler.Configure(rate);
    }

    void Append(PadEvent event) {
        event.id = ++serial;
        if (frame.count == frame.events.size()) {
            std::move(frame.events.begin() + 1, frame.events.end(), frame.events.begin());
            --frame.count;
        }
        frame.events[frame.count++] = event;
    }

    void Accept(float left, float right) {
        if (!std::isfinite(left))
            left = 0;
        if (!std::isfinite(right))
            right = 0;
        ring[cursor] = {left, right};
        hop[hopCursor * 2] = left;
        hop[hopCursor * 2 + 1] = right;
        hopEnergy += left * left + right * right;
        cursor = (cursor + 1) % dsp::LongSize;
        ++samples;
        if (++hopCursor != HopSize)
            return;
        hopCursor = 0;
        spectrum.Compute(ring, cursor);
        detector::ComplexFrame complex;
        detector::Magnitudes power;
        for (unsigned k = 0; k < detector::Bins; ++k) {
            power[k] = spectrum.power[k];
            for (unsigned c = 0; c < 2; ++c)
                complex[c][k] = spectrum.spectra[c][k];
        }
        frame.time = double(samples) / SampleRate;
        frame.rms = std::sqrt(hopEnergy / (HopSize * 2));
        hopEnergy = 0;
        const detector::SignalFrame input{hop, complex, power, samples, frame.rms};
        const auto profile = evidence.Observe(power);
        policy.Advance();
        const auto confirm = [&](const std::optional<detector::Candidate> &candidate) {
            if (!candidate)
                return;
            const auto event = resolver.Accept(*candidate, actionSerial + 1);
            if (!event)
                return;
            ++actionSerial;
            if (const auto selected = policy.Select(*event))
                Append(*selected);
        };
        // Both independent onset paths see the same unmodified short frame.
        const auto magnitude = flux.Observe(input, profile);
        const auto prediction = predicted.Observe(input, profile);
        confirm(magnitude);
        confirm(prediction);
        frame.levels[0] = policy.Level();
        frame.positions[0] = policy.Position();
        hpr.Push(power);
        clock.Push(hpr, frame.time, [&](PadEvent event) { Append(event); });
        for (unsigned r = 0; r < 2; ++r) {
            frame.levels[r + 1] = clock.levels[r];
            frame.positions[r + 1] = clock.positions[r];
        }
        unsigned expired{};
        while (expired < frame.count && frame.time - frame.events[expired].availableAt > 1.6)
            ++expired;
        if (expired) {
            std::move(frame.events.begin() + expired, frame.events.begin() + frame.count, frame.events.begin());
            frame.count -= expired;
        }
    }

    StereoResampler resampler;
    dsp::Spectrum spectrum{dsp::ShortSize};
    detector::RawEvidence evidence;
    detector::OnsetDetector flux{detector::ChangeMethod::Magnitude}, predicted{detector::ChangeMethod::Prediction};
    detector::ActionResolver resolver;
    HeavyActionPolicy policy;
    CausalHpr hpr;
    HprEventClock clock;
    LightPadFrame frame;
    std::array<std::array<float, 2>, dsp::LongSize> ring{};
    std::array<float, HopSize * 2> hop{};
    std::uint64_t samples{}, serial{};
    unsigned cursor{}, hopCursor{}, actionSerial{};
    float hopEnergy{};
};

LightPadAnalysis::LightPadAnalysis() = default;
LightPadAnalysis::~LightPadAnalysis() = default;
void LightPadAnalysis::Configure(unsigned sampleRate) {
    impl_ = std::make_unique<Impl>(sampleRate);
}
void LightPadAnalysis::Push(float left, float right) {
    if (!std::isfinite(left))
        left = 0;
    if (!std::isfinite(right))
        right = 0;
    if (impl_)
        impl_->resampler.Push(left, right, [&](float l, float r) { impl_->Accept(l, r); });
}
const LightPadFrame &LightPadAnalysis::Frame() const {
    static const LightPadFrame empty;
    return impl_ ? impl_->frame : empty;
}

} // namespace dockadia::audio
