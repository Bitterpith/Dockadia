#pragma once

#include <array>
#include <cstdint>
#include <memory>

namespace dockadia::audio {

// Three perceptual controls, not instrument stems. They are generated on the
// audio clock and shared by every display. Geometry and colour live elsewhere.
enum class PadRole : unsigned {
    Action,
    Body,
    Detail
};

struct PadEvent {
    std::uint64_t id{};
    double time{}, availableAt{};
    float strength{}, position{};
    PadRole role{};
};

struct LightPadFrame {
    std::uint64_t generation{}, sampledAtMs{};
    double time{};
    float rms{};
    std::array<float, 3> levels{};
    std::array<float, 3> positions{.25f, .625f, .845f};
    unsigned count{};
    std::array<PadEvent, 128> events{};
};

class LightPadAnalysis {
  public:
    LightPadAnalysis();
    ~LightPadAnalysis();
    void Configure(unsigned sampleRate);
    void Push(float left, float right);
    const LightPadFrame &Frame() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dockadia::audio
