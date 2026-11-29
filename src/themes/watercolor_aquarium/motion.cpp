#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "motion.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace dockadia {
namespace {
constexpr float Pi = std::numbers::pi_v<float>;
constexpr float ChewTime = ClipInfo(AquariumClip::Feed).Duration();
constexpr float BubbleTime = ClipInfo(AquariumClip::BubbleRise).Duration();
constexpr float RippleTime = ClipInfo(AquariumClip::SurfaceRipple).Duration();
constexpr float FeedingSpeed = 58.f;
constexpr float FoodStart = 9.f;
constexpr std::array FishWidth{50.f, 34.f};

float LoopTime(AquariumClip clip, double seconds) {
    return static_cast<float>(std::fmod(seconds, ClipInfo(clip).Duration()));
}

void DrawAquariumClip(SceneFrame& frame, AquariumClip clip, float time, float x, float y,
                       float scale = 1.f, bool flip = false) {
    const auto& info = ClipInfo(clip);
    DrawClip(frame, {0, static_cast<unsigned>(info.y), static_cast<unsigned>(info.width),
        static_cast<unsigned>(info.height), static_cast<unsigned>(info.columns), static_cast<unsigned>(info.frames),
        static_cast<float>(info.fps), info.anchorX, info.anchorY, AquariumAtlasScale, info.loop},
        time, x, y, scale, flip);
}

}

void WatercolorMotion::Layout(float width, bool leftAligned) {
    const float oldWidth = width_;
    const bool alignmentChanged = leftAligned_ != leftAligned;
    const auto stage = AquariumStageFor(width);
    offset_ = stage.left;
    width_ = stage.width;
    leftAligned_ = leftAligned;
    left_ = std::min(width_ * .5f, std::max(30.f, width_ * (leftAligned ? .478f : .18f)));
    right_ = std::max(left_, std::min(width_ * .813f, width_ - 30.f));
    if (oldWidth == 0) {
        fish_[0] = {std::clamp(width_ * .639f, left_, right_), Lane(0), 0, 0, Pi, 0, left_, 0, false};
        fish_[1] = {std::clamp(width_ * .703f, left_, right_), Lane(1), 0, 0, Pi, .52f,
                    std::min(left_ + 20.f, right_), .42f, false};
    } else if (oldWidth != width_ || alignmentChanged) {
        const float ratio = width_ / oldWidth;
        for (auto& fish : fish_) {
            fish.x = std::clamp(fish.x * ratio, left_, right_);
            fish.target = std::clamp(fish.target * ratio, left_, right_);
        }
        feeding_.x = std::clamp(feeding_.x * ratio, left_, right_);
        for (auto& bubble : bubbles_) bubble.x *= ratio;
    }
}

bool WatercolorMotion::Feed() {
    if (width_ <= 0 || feeding_.fish >= 0) {
        return false;
    }
    const float margin = std::min(15.f, (right_ - left_) * .5f);
    const float start = std::clamp(width_ * .64f, left_ + margin, right_ - margin);
    const float end = std::clamp(width_ * .78f, left_ + margin, right_ - margin);
    static std::minstd_rand random{std::random_device{}()};
    const float x = std::uniform_real_distribution<float>{start, end}(random);
    const int index = std::abs(fish_[0].x - x) < std::abs(fish_[1].x - x) ? 0 : 1;
    auto& fish = fish_[static_cast<std::size_t>(index)];
    const float timeout = std::max(4.9f, std::abs(x - fish.x) / FeedingSpeed + 2.f);
    feeding_ = {index, x, FoodStart, 0, 0, timeout, x >= fish.x};
    fish.rest = 0;
    return true;
}

void WatercolorMotion::Advance(float seconds, SceneFrame& frame) {
    Update(seconds);
    DrawScenery(frame);
    for (std::size_t i = 0; i < bubbles_.size(); ++i) {
        const auto& bubble = bubbles_[i];
        if (bubble.active) DrawBubble(frame, bubble.age, bubble.x, bubble.y, i == 0 ? 1.f : .78f);
    }
    DrawFood(frame);
    DrawFish(frame, 1);
    DrawFish(frame, 0);
}

void WatercolorMotion::Update(float dt) {
    elapsed_ += dt;
    for (auto& bubble : bubbles_) {
        if (bubble.active) {
            bubble.age += dt;
            bubble.active = bubble.age < BubbleTime + RippleTime;
        }
    }
    if (feeding_.fish >= 0 && feeding_.chew <= 0) {
        feeding_.age += dt;
        constexpr float sink = ClipInfo(AquariumClip::FoodSink).Duration();
        feeding_.y = FoodStart + 16.f * std::min(feeding_.age / sink, 1.f);
        if (feeding_.age >= feeding_.timeout) {
            feeding_.fish = -1;
        }
    }

    const float damping = -std::expm1(-3.8f * dt);
    const float edge = std::min(26.f, width_ * .5f);
    for (std::size_t i = 0; i < fish_.size(); ++i) {
        auto& fish = fish_[i];
        const bool feeding = feeding_.fish == static_cast<int>(i);
        const float direction = feeding_.fromLeft ? 1.f : -1.f;
        const float mouth = FishWidth[i] * .42f;
        const float cruising = i == 0 ? 24.f : 19.f;
        const float goalX = feeding ? feeding_.x - direction * mouth : fish.target;
        const float goalY = feeding ? std::clamp(feeding_.y, 14.f, 35.f) : Lane(i);
        const float dx = goalX - fish.x;
        const float speed = feeding ? FeedingSpeed : cruising;
        if (feeding || std::abs(dx) > 3.f) {
            fish.right = feeding ? feeding_.fromLeft : dx > 0;
        }
        const float angle = (fish.right ? 0.f : Pi) - fish.yaw;
        const float turnRate = feeding ? 5.2f : 3.5f;
        fish.yaw += std::clamp(angle * 5.f, -turnRate, turnRate) * dt;
        const float facing = std::cos(fish.yaw);
        const float forward = std::max(0.f, fish.right ? facing : -facing);
        fish.rest = std::max(0.f, fish.rest - dt);
        const bool chewing = feeding && feeding_.chew > 0;
        const float vx = (fish.rest > 0 || chewing) ? 0.f : std::clamp(dx * 2.8f, -speed, speed) * forward;
        const float vy = std::clamp((goalY - fish.y) * 3.2f, -17.f, 17.f);
        fish.vx = std::lerp(fish.vx, vx, damping);
        fish.vy = std::lerp(fish.vy, vy, damping);
        fish.x = std::clamp(fish.x + fish.vx * dt, std::max(edge, left_ - mouth), std::min(width_ - edge, right_ + mouth));
        fish.y = std::clamp(fish.y + fish.vy * dt, 13.f, 35.f);
        if (chewing) {
            const float previous = ChewTime - feeding_.chew;
            feeding_.chew -= dt;
            if (previous < AquariumBubbleAt && ChewTime - feeding_.chew >= AquariumBubbleAt) {
                bubbles_[0] = {fish.x + direction * mouth, fish.y - 2.f, 0.f, true};
                bubbles_[1] = {fish.x + direction * (mouth + 5.f), fish.y, -.18f, true};
            }
            if (feeding_.chew <= 0) {
                feeding_.fish = -1;
                fish.rest = .72f;
                fish.target = fish.x < (left_ + right_) * .5f ? right_ : left_;
            }
        } else if (feeding && std::abs(dx) < 5.f && std::abs(fish.y - feeding_.y) < 5.f &&
                   forward > .995f) {
            feeding_.chew = ChewTime;
        } else if (!feeding && fish.rest == 0 && std::abs(dx) < 3.f && std::abs(fish.vx) < 8.f) {
            fish.target = fish.target > (left_ + right_) * .5f ? std::min(left_ + static_cast<float>(i) * 18.f, right_) :
                                                               std::max(right_ - static_cast<float>(i) * 24.f, left_);
            fish.rest = i == 0 ? 1.55f : 2.05f;
        }
    }
}

float WatercolorMotion::Lane(std::size_t index) { return index == 0 ? 21.f : 29.f; }

void WatercolorMotion::DrawFish(SceneFrame& frame, std::size_t index) const {
    const auto& fish = fish_[index];

    const bool feeding = feeding_.fish == static_cast<int>(index);
    const double seconds = elapsed_ + fish.phase;
    AquariumClip clip = AquariumClip::Cruise;
    float time{};
    bool flip = fish.yaw < Pi * .5f;
    if (feeding && feeding_.chew > 0) {
        clip = AquariumClip::Feed;
        time = ChewTime - feeding_.chew;
    } else if (fish.yaw > .065f && fish.yaw < Pi - .065f) {
        clip = AquariumClip::Turn;
        const float facing = 1.f - fish.yaw / Pi;
        // The authored turn uses smoothstep yaw. Invert it to sample the atlas at the current heading.
        const float progress = .5f - std::sin(std::asin(1.f - 2.f * facing) / 3.f);
        const auto& turn = ClipInfo(clip);
        time = progress * (turn.frames - 1) / turn.fps;
        flip = false;
    } else if (fish.rest > 0) {
        clip = AquariumClip::Hover;
        time = LoopTime(clip, seconds);
    } else if (!feeding && std::abs(fish.target - fish.x) < 22.f) {
        clip = AquariumClip::Glide;
        time = (1.f - std::abs(fish.target - fish.x) / 22.f) * ClipInfo(clip).Duration();
    } else {
        time = LoopTime(clip, seconds);
    }
    DrawAquariumClip(frame, clip, time, offset_ + fish.x, fish.y, FishWidth[index] / FishWidth[0], flip);
}

void WatercolorMotion::DrawFood(SceneFrame& frame) const {
    if (feeding_.fish >= 0 && (feeding_.chew <= 0 || ChewTime - feeding_.chew < AquariumBiteAt)) {
        DrawAquariumClip(frame, AquariumClip::FoodSink, feeding_.age, offset_ + feeding_.x, FoodStart);
    }
}

void WatercolorMotion::DrawBubble(SceneFrame& frame, float age, float x, float y, float size) const {
    if (age < 0) return;
    if (age < BubbleTime) {
        DrawAquariumClip(frame, AquariumClip::BubbleRise, age, offset_ + x, y, std::max(.35f, (y - 4.f) / 25.5f) * size);
    } else if (age < BubbleTime + RippleTime) {
        DrawAquariumClip(frame, AquariumClip::SurfaceRipple, age - BubbleTime, offset_ + x + 1.3f, 4.f, size);
    }
}

void WatercolorMotion::DrawScenery(SceneFrame& frame) const {
    const float ambient = static_cast<float>(std::fmod(elapsed_ + .30, 4.7));
    const float shelter = AquariumShelterPosition(leftAligned_) * width_;
    DrawAquariumClip(frame, AquariumClip::RibbonGrassSway, LoopTime(AquariumClip::RibbonGrassSway, elapsed_),
                     offset_ + shelter + AquariumRibbonOffset, AquariumFloor);
    DrawBubble(frame, ambient, shelter + 18.f, 31.f, 1.f);
    DrawBubble(frame, ambient - .47f, shelter + 20.f, 32.f, .77f);
    DrawAquariumClip(frame, AquariumClip::HornwortSway, LoopTime(AquariumClip::HornwortSway, elapsed_ + .71),
                     offset_ + AquariumHornwortPosition * width_, AquariumFloor);
}

}
