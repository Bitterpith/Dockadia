#pragma once

#include "action_types.hpp"
#include "light_pad_analysis.hpp"

namespace dockadia::audio {

class HeavyActionPolicy {
  public:
    void Advance() { level_ *= std::exp(-float(dsp::Dt) / .16f); }

    std::optional<PadEvent> Select(const detector::Candidate &event) {
        const auto &parts = event.profile.parts;
        if (parts[0] < std::max(parts[1], parts[2]))
            return {};
        const float shift =
            std::clamp(.025f * std::log2(std::max(40.f, event.profile.centerHz) / 180.f), -.065f, .065f);
        position_ += .18f * (.15f + shift - position_);
        level_ = std::max(level_, event.strength);
        return PadEvent{0, event.availableAt, event.availableAt, event.strength, Position(), PadRole::Action};
    }

    float Level() const { return level_; }
    float Position() const { return std::clamp(.25f + .5f * (position_ - .15f), .21f, .29f); }

  private:
    float level_{}, position_{.15f};
};

} // namespace dockadia::audio
