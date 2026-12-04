#pragma once

#include "audio/light_pad/light_pad_analysis.hpp"
#include "beat_grid_style.hpp"
#include "beat_grid_geometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include <span>

namespace dockadia::beat_grid {

struct PadLight {
    std::array<float, 3> levels{}, core{}, wave{};
    float diffuse{};
};

// Maps existing audio events and sustained sound to the pad layout.
class PadMotion {
public:
    const PadGeometry& Configure(int columns, int rows, BeatGridStyle style) {
        *this = {};
        geometry_ = PadGeometry::ForColumns(columns);
        rows_ = rows;
        style_ = style;
        field_.resize(columns * rows);
        strongestWave_.resize(field_.size());
        pulses_.reserve(128);
        lanes_[Detail].direction = -1;
        return geometry_;
    }

    void Advance(const audio::LightPadFrame& frame, double now, float dt, std::span<const float> paleColumns = {}) {
        if (field_.empty()) return;
        if (frame.generation && frame.generation != generation_) {
            Configure(geometry_.columns, rows_, style_);
            generation_ = frame.generation;
        }
        time_ = std::max(time_, now);
        for (unsigned role = 0; role < lanes_.size(); ++role) {
            auto& lane = lanes_[role];
            lane.level = frame.generation ? std::clamp(frame.levels[role], 0.f, 1.f) : lane.level * std::exp(-dt / .15f);
            if (!lane.hits) lane.from = static_cast<float>(lane.column = geometry_.Anchor(role, frame.positions[role]));
        }
        const float sustained = lanes_[Body].level;
        bodyReference_ += (sustained - bodyReference_) * (1.f - std::exp(-dt / .74f));
        for (unsigned i = 0; i < frame.count; ++i) {
            const auto& event = frame.events[i];
            if (event.id <= lastId_) continue;
            lastId_ = event.id;
            const auto role = static_cast<unsigned>(event.role);
            auto& lane = lanes_[role];
            if (!lane.hits) lane.from = static_cast<float>(lane.column = geometry_.Anchor(role, event.position));

            constexpr std::array moveEvery{5u, 3u, 4u};
            if (++lane.hits % moveEvery[role] == 0) {
                const auto [low, high] = geometry_.Bounds(role);
                lane.from = Position(lane, event.time);
                lane.movedAt = event.time;
                int next = lane.column + lane.direction;
                if (next < low || next > high) next = lane.column + (lane.direction = -lane.direction);
                lane.column = std::clamp(next, low, high);
            }
            const bool ripple = event.time >= lane.nextRipple;
            if (ripple) lane.nextRipple = event.time + RippleCooldown;
            const int row = rows_ == 2 ? static_cast<int>(lane.hits % 2) : rows_ / 2;
            pulses_.push_back({event.time, lane.column, row, role, std::clamp(event.strength, 0.f, 1.f), ripple});
        }
        std::erase_if(pulses_, [this](const Pulse& pulse) { return time_ - pulse.time > TailSeconds; });
        Sample(paleColumns);
    }

    const std::vector<PadLight>& Field() const { return field_; }
    double Time() const { return time_; }

private:
    static constexpr auto Body = static_cast<unsigned>(audio::PadRole::Body);
    static constexpr auto Detail = static_cast<unsigned>(audio::PadRole::Detail);
    static constexpr double TailSeconds = 1.6;
    static constexpr double RippleCooldown = .18;

    struct Lane {
        int column{}, direction{1};
        unsigned hits{};
        float level{}, from{};
        double movedAt{}, nextRipple{-RippleCooldown};
    };
    struct Pulse { double time; int column, row; unsigned role; float strength; bool ripple; };

    static float Position(const Lane& lane, double time) {
        const auto t = std::clamp(static_cast<float>((time - lane.movedAt) / .12), 0.f, 1.f);
        return std::lerp(lane.from, static_cast<float>(lane.column), t * t * (3.f - 2.f * t));
    }

    int CenterCell(int column) const { return (rows_ / 2) * geometry_.columns + column; }

    static float SmoothStep(float t) {
        t = std::clamp(t, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    void SpreadWave(const Pulse& pulse, float age, std::span<const float> paleColumns) {
        if (!pulse.ripple || age <= 0.f) return;
        constexpr std::array reachByRole{15.f, 11.f, 7.f};
        constexpr std::array travelByRole{.82f, .90f, .52f};
        const auto role = pulse.role;
        const float reach = reachByRole[role] * (.68f + .32f * pulse.strength);
        const float travel = travelByRole[role];
        const float scale = std::max(.5f, geometry_.scale);
        const int extent = static_cast<int>(std::ceil(reach * scale));
        for (int row = 0; row < rows_; ++row) {
            const float y = 1.9f * (row - pulse.row);
            for (int c = std::max(0, pulse.column - extent);
                 c <= std::min(geometry_.columns - 1, pulse.column + extent); ++c) {
                const float x = (c - pulse.column) / scale;
                const float distance = std::sqrt(x*x + y*y) / reach;
                if (distance >= 1.f) continue;

                // Travel starts quickly, then the outer embers drift to a stop.
                const float arrival = travel * distance * (.58f + .42f * distance);
                const float elapsed = age - arrival;
                const float rise = .095f + .055f * distance;
                const float pale = paleColumns.empty() ? 0.f : paleColumns[c];
                const float fall = (.26f + .17f * distance) * (1.f - .15f * pale);
                if (elapsed <= 0.f || elapsed >= rise + fall) continue;
                const float envelope = elapsed < rise ? SmoothStep(elapsed / rise) :
                    1.f - SmoothStep((elapsed - rise) / fall);
                const float rim = 1.f - SmoothStep((distance - .63f) / .37f);
                const float value = .65f * pulse.strength * envelope * rim / (1.f + distance);
                const int cell = row * geometry_.columns + c;
                field_[cell].wave[role] += value;
                strongestWave_[cell][role] = std::max(strongestWave_[cell][role], value);
            }
        }
    }

    void SpreadDiffuse(const Pulse& pulse, float age) {
        if (age >= .98f) return;
        const float rise = 1.f - std::exp(-age / .18f);
        const float remaining = std::min(1.f, (.98f - age) / .78f);
        const float peak = pulse.strength * rise * rise * remaining * remaining * (3.f - 2.f * remaining);
        const float reach = geometry_.columns * (.22f + .15f * rise);
        const int extent = static_cast<int>(reach);
        // A ripple also lifts the surrounding base slowly. Keep the strongest
        // lift so repeated hits do not pile up into a full-bar flash.
        for (int c = std::max(0, pulse.column - extent);
             c <= std::min(geometry_.columns - 1, pulse.column + extent); ++c) {
            const float distance = (c - pulse.column) / reach;
            const float shape = 1.f - distance * distance;
            for (int row = 0; row < rows_; ++row) {
                auto& diffuse = field_[row * geometry_.columns + c].diffuse;
                diffuse = std::max(diffuse, peak * shape * shape);
            }
        }
    }

    void BlendWaveTails() {
        for (std::size_t c = 0; c < field_.size(); ++c) {
            auto& light = field_[c];
            for (unsigned role = 0; role < light.wave.size(); ++role) {
                const float sum = light.wave[role];
                if (sum <= 0.f) continue;
                const float peak = strongestWave_[c][role];
                // One clear ripple per role. Overlap can enrich it by at most 20%.
                light.wave[role] = peak * (1.f + .20f * (sum - peak) / sum);
                light.levels[role] += light.wave[role];
            }
        }
    }

    void Sample(std::span<const float> paleColumns) {
        std::fill(field_.begin(), field_.end(), PadLight{});
        std::fill(strongestWave_.begin(), strongestWave_.end(), std::array<float, 3>{});
        const bool classicStrike = style_ == BeatGridStyle::ClassicFireworkPair;
        const float fireworkAccent = style_ == BeatGridStyle::FireworkPair ? .64f : .48f;
        const float centerAccent = classicStrike ? 2.5f : fireworkAccent;
        constexpr float softGlow = 1.85f;

        field_[CenterCell(lanes_[0].column)].levels[0] = .035f * lanes_[0].level * softGlow;
        field_[CenterCell(lanes_[Detail].column)].levels[Detail] = .025f * lanes_[Detail].level * softGlow;
        const auto& body = lanes_[Body];
        const float at = Position(body, time_);
        // Play the rise above the running level as a soft swell around the
        // existing anchor. A held note settles into a steady tint.
        const float width = 2.2f * std::max(.80f, geometry_.scale);
        const int extent = static_cast<int>(std::ceil(3.f * width));
        const float rise = std::clamp((body.level - bodyReference_) / .14f, 0.f, 1.f);
        const float swell = softGlow * (.22f * body.level / (.38f + body.level) + .22f * rise);
        for (int c = std::max(0, static_cast<int>(std::floor(at)) - extent);
             c <= std::min(geometry_.columns - 1, static_cast<int>(std::ceil(at)) + extent); ++c) {
            const float x = (c - at) / width;
            field_[CenterCell(c)].levels[Body] += swell * std::exp(-.5f * x * x);
        }

        for (const auto& pulse : pulses_) {
            const float age = static_cast<float>(time_ - pulse.time);
            if (age < 0.f) continue;
            const float attack = 1.f - std::exp(-age / (classicStrike ? .018f : .032f));
            const float decay = classicStrike ? (pulse.role == Body ? .32f : .24f) : (pulse.role == Body ? .18f : .15f);
            const float core = pulse.strength * attack * std::exp(-age / decay);
            auto& light = field_[pulse.row * geometry_.columns + pulse.column];
            const float visible = centerAccent * core;
            light.levels[pulse.role] += visible;
            light.core[pulse.role] += visible;
            SpreadWave(pulse, age, paleColumns);
            if (pulse.ripple) SpreadDiffuse(pulse, age);
        }
        BlendWaveTails();
    }

    BeatGridStyle style_{BeatGridStyle::FireworkTrio};
    int rows_{};
    PadGeometry geometry_;
    std::uint64_t generation_{}, lastId_{};
    double time_{};
    float bodyReference_{};
    std::array<Lane, 3> lanes_{};
    std::vector<Pulse> pulses_;
    std::vector<PadLight> field_;
    std::vector<std::array<float, 3>> strongestWave_;
};

}
