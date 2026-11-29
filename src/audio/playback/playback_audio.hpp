#pragma once

#include "playback_spectrum.hpp"
#include "audio/light_pad/light_pad_analysis.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

namespace dockadia {

struct PlaybackLevels {
    float rms{};
    SpectrumLevels spectrum{};
    float reference{};
};

class PlaybackAudio {
public:
    void SetPlaying(bool playing);
    void SetSpectrumEnabled(bool enabled) { spectrumEnabled_.store(enabled, std::memory_order_relaxed); }
    void SetLightPadEnabled(bool enabled) { lightPadEnabled_.store(enabled, std::memory_order_relaxed); }
    PlaybackLevels Levels() const;
    audio::LightPadFrame LightPadLevels() const;

private:
    void Run(std::stop_token stop);

    std::atomic<PlaybackLevels> levels_{};
    std::atomic<std::uint64_t> sampledAt_{};
    std::atomic_bool spectrumEnabled_{}, lightPadEnabled_{};
    mutable std::mutex lightPadMutex_;
    audio::LightPadFrame lightPad_;
    std::jthread worker_;
};

// Visible audio-reactive scene instances share one capture and spectrum worker.
class PlaybackListener {
public:
    enum class Analysis { Spectrum, LightPad };
    explicit PlaybackListener(Analysis analysis = Analysis::Spectrum) : analysis_(analysis) {}
    PlaybackListener(const PlaybackListener&) = delete;
    PlaybackListener& operator=(const PlaybackListener&) = delete;
    ~PlaybackListener();

    void SetListening(bool listening);
    PlaybackLevels Levels() const;
    audio::LightPadFrame LightPadLevels() const;

private:
    Analysis analysis_;
    bool listening_{};
};

}
