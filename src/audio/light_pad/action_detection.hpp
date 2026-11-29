#pragma once
#include "action_types.hpp"
#include <numeric>

namespace dockadia::audio::detector {

// Shared *raw* frame evidence. Conditioning for onset must not change the
// power used by the HPR baseline or by source attribution.
class RawEvidence {
  public:
    Profile Observe(std::span<const float, Bins> power) {
        Profile out;
        float mass = 0, frequency = 0, total = 0;
        Magnitudes lobes{};
        for (unsigned k = 1; k + 1 < Bins; ++k)
            lobes[k] = power[k - 1] + power[k] + power[k + 1];
        for (unsigned k = 1; k + 1 < Bins; ++k) {
            const float old = std::max({previous_[k - 1], previous_[k], previous_[k + 1]});
            // Compare complete lobes, allowing a neighbouring-bin move. A
            // steady oscillation changing bin alignment is not new energy.
            const float fresh = std::max(0.f, lobes[k] - old);
            const float hz = float(k) * SampleRate / ShortSize;
            const float heavy = 1.f / (1.f + (hz / 700.f) * (hz / 700.f));
            const float fine = 1.f / (1.f + std::pow(2200.f / std::max(hz, 1.f), 3.f));
            out.parts[0] += fresh * heavy;
            out.parts[1] += fresh * std::max(0.f, 1.f - heavy - fine);
            out.parts[2] += fresh * fine;
            mass += fresh;
            frequency += fresh * std::log(std::max(hz, 30.f));
            total += power[k];
        }
        out.growth = mass / (3.f * total + Epsilon);
        if (mass > 0) {
            for (auto &p : out.parts)
                p /= mass;
            out.centerHz = std::exp(frequency / mass);
        }
        previous_ = lobes;
        return out;
    }

  private:
    Magnitudes previous_{};
};

class SpectrumConditioner {
  public:
    explicit SpectrumConditioner(float compression) : compression_(compression) {}
    Magnitudes Process(const Magnitudes &input, float rms) {
        Magnitudes out{};
        const float floor = std::max(.002f, 4.f * rms);
        const float decay = std::exp(-float(Dt) / 3.f);
        for (unsigned k = 1; k < Bins; ++k) {
            reference_[k] = std::max(input[k], reference_[k] * decay);
            out[k] = std::log1p(compression_ * input[k] / std::max(floor, reference_[k]));
        }
        return out;
    }

  private:
    float compression_;
    Magnitudes reference_{};
};

// A picker owns only its descriptor history. Its candidate refers to a past
// peak; it becomes available now. No estimated-time backdating of light hits.
class CurvePicker {
  public:
    explicit CurvePicker(float threshold) : threshold_(threshold) {}
    std::optional<Candidate> Push(float value, const Profile &profile, double now, unsigned evidence, bool audible) {
        const float smooth = .25f * olderRaw_ + .5f * previousRaw_ + .25f * value;
        olderRaw_ = previousRaw_;
        previousRaw_ = value;
        std::move(history_.begin() + 1, history_.end(), history_.begin());
        history_.back() = smooth;
        auto scratch = history_;
        const float median = Median(scratch.data(), unsigned(scratch.size()));
        const float mean = std::accumulate(history_.begin(), history_.end(), 0.f) / history_.size();
        const float background = median + threshold_ * mean;
        const float residual = smooth - background;
        const auto centeredProfile = lastInputProfile_;
        lastInputProfile_ = profile;
        debug_ = {value, background, residual};
        std::optional<Candidate> result;
        if (previousResidual_ > olderResidual_ && previousResidual_ >= residual && previousResidual_ > 1e-4f &&
            audible) {
            result = Candidate{
                std::max(0., now - 2 * Dt - double(ShortSize) / SampleRate / 2),
                now,
                Clamp(.38f + .25f * std::log1p(previousResidual_ / (previousBackground_ + .001f)), .35f, .95f),
                Clamp(previousResidual_ / (previousBackground_ + .001f)),
                evidence,
                previousProfile_};
        }
        olderResidual_ = previousResidual_;
        previousResidual_ = residual;
        previousBackground_ = background;
        previousProfile_ = centeredProfile;
        return result;
    }
    CurveObservation Debug() const { return debug_; }

  private:
    float threshold_, olderRaw_{}, previousRaw_{}, olderResidual_{}, previousResidual_{}, previousBackground_{};
    std::array<float, 11> history_{};
    Profile previousProfile_, lastInputProfile_;
    CurveObservation debug_;
};

enum class ChangeMethod {
    Magnitude,
    Prediction
};
class OnsetDetector {
  public:
    explicit OnsetDetector(ChangeMethod method)
        : method_(method), conditioner_(method == ChangeMethod::Magnitude ? 5.f : 2.f),
          other_(method == ChangeMethod::Magnitude ? 5.f : 2.f),
          picker_(method == ChangeMethod::Magnitude ? .24f : .20f) {}
    std::optional<Candidate> Observe(const SignalFrame &frame, const Profile &profile) {
        std::array<Magnitudes, 2> magnitude{};
        for (unsigned c = 0; c < 2; ++c)
            for (unsigned k = 1; k < Bins; ++k)
                magnitude[c][k] = std::abs(frame.spectrum[c][k]);
        std::array<float, 2> changes{};
        for (unsigned c = 0; c < 2; ++c) {
            const auto prepared = conditionerByChannel(c).Process(magnitude[c], frame.rms);
            for (unsigned k = 1; k + 1 < Bins; ++k) {
                if (method_ == ChangeMethod::Magnitude) {
                    const float neighbour = std::max(
                        {previousMagnitude_[c][k - 1], previousMagnitude_[c][k], previousMagnitude_[c][k + 1]});
                    changes[c] += std::max(0.f, prepared[k] - neighbour);
                } else {
                    const auto current = frame.spectrum[c][k];
                    const auto p = previousSpectrum_[c][k], q = olderSpectrum_[c][k];
                    const auto rotation = p * std::conj(q);
                    const float length = std::abs(rotation);
                    const auto direction = std::abs(p) > 1e-10f ? p / std::abs(p) : std::complex<float>{};
                    const auto predicted = length > 1e-10f ? direction * (rotation / length) * previousMagnitude_[c][k]
                                                           : std::complex<float>{};
                    const auto observed =
                        magnitude[c][k] > 1e-10f ? current / magnitude[c][k] * prepared[k] : std::complex<float>{};
                    changes[c] += std::abs(observed - predicted);
                    olderSpectrum_[c][k] = p;
                    previousSpectrum_[c][k] = current;
                }
            }
            previousMagnitude_[c] = prepared;
        }
        // Either stereo channel may carry an isolated attack. The descriptors
        // are combined only within this detector, not across detector types.
        const float value = std::max(changes[0], changes[1]) / float(Bins);
        return picker_.Push(value, profile, frame.Time(), method_ == ChangeMethod::Magnitude ? 1u : 2u,
                            frame.rms >= Floor);
    }
    CurveObservation Debug() const { return picker_.Debug(); }

  private:
    SpectrumConditioner &conditionerByChannel(unsigned c) { return c == 0 ? conditioner_ : other_; }
    ChangeMethod method_;
    SpectrumConditioner conditioner_, other_;
    CurvePicker picker_;
    std::array<Magnitudes, 2> previousMagnitude_{};
    ComplexFrame previousSpectrum_{}, olderSpectrum_{};
};

// Owns one identity/time policy for confirmed actions. A later corroborating
// candidate updates evidence but cannot produce a second public hit.
class ActionResolver {
  public:
    std::optional<Event> Accept(const Candidate &candidate, std::uint32_t nextId) {
        if (candidate.profile.growth < .018f)
            return {};
        for (unsigned i = 0; i < count_; ++i) {
            auto &old = recent_[i];
            if (std::abs(old.sourceTime - candidate.sourceTime) <= 2 * Dt &&
                candidate.availableAt - old.availableAt < .080) {
                old.evidence |= candidate.evidence;
                ++merged_;
                return {};
            }
        }
        Event out{nextId,
                  0,
                  candidate.evidence,
                  0,
                  candidate.sourceTime,
                  candidate.availableAt,
                  candidate.strength,
                  candidate.confidence,
                  0,
                  0,
                  candidate.profile};
        recent_[cursor_] = out;
        cursor_ = (cursor_ + 1) % recent_.size();
        count_ = std::min(unsigned(recent_.size()), count_ + 1);
        ++confirmed_;
        return out;
    }
    std::uint32_t Related(double sourceTime, float pitchHz) const {
        const Event *best = nullptr;
        for (unsigned i = 0; i < count_; ++i) {
            const auto &event = recent_[i];
            if (std::abs(event.sourceTime - sourceTime) > .080 || pitchHz <= 0)
                continue;
            const float harmonic = std::round(event.profile.centerHz / pitchHz);
            const bool compatible =
                harmonic >= 1 && harmonic <= 6 && std::abs(Semitones(event.profile.centerHz, harmonic * pitchHz)) < 3.f;
            if (compatible && (!best || event.availableAt > best->availableAt))
                best = &event;
        }
        return best ? best->id : 0;
    }
    unsigned Merged() const { return merged_; }
    unsigned Confirmed() const { return confirmed_; }

  private:
    unsigned cursor_{}, count_{}, merged_{}, confirmed_{};
    std::array<Event, 8> recent_{};
};
} // namespace dockadia::audio::detector
