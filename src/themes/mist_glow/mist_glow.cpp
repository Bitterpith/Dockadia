#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mist_glow.hpp"
#include "mist_waves.hpp"
#include "audio/playback/playback_audio.hpp"
#include "rendering/palette/page_palette.hpp"

namespace dockadia {
namespace {

class MistGlow final : public Scene {
public:
    bool Load() override { return true; }

    bool TracksTaskbarControls() const override { return true; }
    void SetPlaying(bool playing) override {
        if (!playing) sampler_.DiscardCandidate();
        audio_.SetListening(playing);
    }
    void SetLayout(const SceneLayout& layout) override {
        layout_ = layout;
        waves_.SetLayout(layout);
    }
    void Paint(std::span<std::uint32_t> pixels, const SceneLayout&) const override { waves_.Paint(pixels); }

    bool Advance(float dt, SceneFrame&) override {
        if (dt <= 0.f) return false;
        if (const auto colors = sampler_.Update(layout_)) waves_.SetPagePalette(*colors);
        const auto measured = audio_.Levels();
        envelope_.Advance(dt, RelativePlaybackLevel(measured.rms, measured.reference, .63f), measured.spectrum);
        waves_.Advance(dt, envelope_.Opening(), envelope_.Notes(), envelope_.Accents());
        return true;
    }

    unsigned FrameIntervalMs() const override {
        return waves_.IsChangingColor() ? 16u : envelope_.Opening() > .012f ? 25u : 50u;
    }

private:
    MistWaves waves_;
    PagePaletteSampler sampler_;
    PlaybackListener audio_;
    SceneLayout layout_{};
    mist_wave::AudioEnvelope envelope_;
};

}

std::unique_ptr<Scene> MakeMistGlow() {
    return std::make_unique<MistGlow>();
}

}

