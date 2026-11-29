#include "stray_cat.hpp"
#include "cat_atlas.hpp"

#include <cmath>

namespace dockadia {
namespace {
using namespace cat_art;

constexpr auto Forever = std::numeric_limits<double>::infinity();
constexpr double VisitSeconds = 300, AwaySeconds = 60;
constexpr double RainSeconds = 30, RainPause = .6;
constexpr float Ground = 46.f, Offscreen = 80.f;
constexpr Clip ShelterRunUp{RunLoop.first, ShelterRunFrame + 1, RunLoop.fps,
    ShelterRunFrame / RunLoop.fps, Cels[RunLoop.first + ShelterRunFrame].root};

float ShelterStaging(CatLand land) {
    return std::min(land.limit, land.shelter + ShelterEntryRoot + RunStart.travel + ShelterRunUp.travel);
}

double Smooth(double time) {
    const auto u = std::clamp(time, 0., 1.);
    return u * u * (3 - 2 * u);
}

unsigned Index(const Clip& clip, double clock) {
    return std::min(static_cast<unsigned>(std::max(0., clock) * clip.fps + 1e-7), clip.count - 1);
}

void DrawCel(SceneFrame& frame, unsigned index, float x, float y, int facing = 1, float scale = 1.f) {
    if (frame.count >= frame.sprites.size()) return;
    const auto& cel = Cels[index];
    const bool flip = facing < 0;
    const float unit = scale / PixelsPerDip;
    frame.sprites[frame.count++] = {cel.page, cel.x, cel.y, cel.width, cel.height,
        flip ? 1u : 0u, x - (flip ? cel.width - cel.anchorX : cel.anchorX) * unit,
        y - cel.anchorY * unit, cel.width * unit, cel.height * unit};
}

unsigned AlphaLevel(double alpha) {
    return static_cast<unsigned>(std::lround(std::clamp(alpha, 0., 1.) * AlphaSteps));
}

double EarAge(double asleepFor) {
    if (asleepFor < 5) return Forever;
    const double phase = std::fmod(asleepFor, 21.);
    return phase >= 13 ? phase - 13 : phase >= 5 ? phase - 5 : phase;
}

double SleepClock(double time, std::span<const Key> keys) {
    for (std::size_t i = 1; i < keys.size(); ++i) {
        const auto [start, from] = keys[i - 1];
        const auto [end, to] = keys[i];
        if (time <= end) return std::lerp(static_cast<double>(from), static_cast<double>(to),
            std::clamp((time - start) / (end - start), 0., 1.)) / SitSleep.fps;
    }
    return keys.back().frame / static_cast<double>(SitSleep.fps);
}

}

void StrayCat::Reset() {
    clock_ = entered_ = stateEnd_ = 0;
    departAt_ = Forever;
    rainAt_ = Forever;
    state_ = State::Away;
    route_ = Route::Arrival;
    lastEntrance_ = -1;
    clip_ = nullptr;
}

double StrayCat::Between(double low, double high) {
    return std::uniform_real_distribution<double>(low, high)(random_);
}

unsigned StrayCat::FrameIntervalMs() const {
    switch (state_) {
    case State::Away:
    case State::Seated:
    case State::Looking: return 83;
    case State::Landing:
    case State::Starting:
    case State::Stride:
    case State::Braking:
    case State::ShelterWalkStart:
    case State::ShelterWalk:
    case State::ShelterWalkStop:
    case State::ShelterRunStart:
    case State::ShelterRun:
    case State::ShelterJump:
    case State::ShelterPeek:
    case State::ShelterLeave: return 20;
    default: return 33;
    }
}

void StrayCat::Hold(State state, double seconds) {
    state_ = state;
    entered_ = clock_;
    stateEnd_ = clock_ + seconds;
    clip_ = nullptr;
    travelScale_ = 1.f;
}

void StrayCat::Move(State state, const Clip& clip, double from, double to, float travelScale) {
    Hold(state, clip.duration / ((from + to) * .5));
    clip_ = &clip;
    rateFrom_ = from;
    rateTo_ = to;
    travelScale_ = travelScale;
}

void StrayCat::Advance(float seconds, SceneFrame& frame) {
    if (frame.width <= 0) return;
    if (!land_.fade && width_ > 0 && frame.width != width_) {
        const float ratio = frame.width / width_;
        x_ *= ratio;
        destination_ *= ratio;
    }
    width_ = frame.width;
    const double target = clock_ + std::max(0.f, seconds);
    for (;;) {
        const double rain = RainEventTime();
        const double next = std::min({stateEnd_, departAt_, rain});
        if (next > target) break;
        clock_ = next;
        if (departAt_ == next) Depart();
        else if (rain == next) BeginRain();
        else Finish();
    }
    clock_ = target;
    if (route_ == Route::Shelter) RenderRain(frame);
    const unsigned first = frame.count;
    if (land_.shelter) RenderShelter(frame);
    else Render(frame);
    if (land_.fade) {
        for (auto i = first; i < frame.count; ++i) {
            frame.sprites[i].x += land_.origin;
            frame.sprites[i].y += land_.ground - Ground;
        }
    }
}

void StrayCat::Enter() {
    const int types = land_.fade ? 3 : 5;
    const int choices = lastEntrance_ < 0 ? types : types - 1;
    int entry = std::uniform_int_distribution<int>(0, choices - 1)(random_);
    if (lastEntrance_ >= 0 && entry >= lastEntrance_) ++entry;
    lastEntrance_ = entry;
    route_ = Route::Arrival;
    rainAt_ = Forever;
    walksSinceSleep_ = 0;
    hadEncounter_ = false;
    useVariation_ = true;
    pace_ = Between(.98, 1.04);
    seekingBed_ = false;
    if (entry == types - 1) {
        facing_ = -1;
        running_ = false;
        x_ = (land_.fade ? static_cast<float>(Between(std::lerp(land_.entry, land_.limit, .53f),
                std::lerp(land_.entry, land_.limit, .68f))) : width_ * static_cast<float>(Between(.657, .744))) + Drop.travel;
        Move(State::Landing, Drop);
        return;
    }
    facing_ = land_.fade || entry % 2 == 0 ? 1 : -1;
    x_ = land_.fade ? land_.entry : facing_ > 0 ? -Offscreen : width_ + Offscreen;
    running_ = land_.fade ? entry == 1 && land_.limit - x_ >= RunLoop.travel + RunStop.travel : entry >= 2;
    destination_ = land_.fade ? std::min(land_.limit, land_.sleep + static_cast<float>(Between(-85, -10)))
                              : width_ * static_cast<float>(Between(.55, .667));
    Stride();
}

void StrayCat::Depart() {
    departAt_ = Forever;
    rainAt_ = Forever;
    route_ = Route::Exit;
    turnTo_ = land_.fade || x_ < width_ * .5f ? -1 : 1;
    useVariation_ = true;
    if (state_ == State::Seated) Move(State::Rising, Rise);
    if (state_ == State::Sleeping) Wake();
    if (state_ == State::Looking) StandThenGo();
}

void StrayCat::StandThenGo() {
    if (route_ == Route::Shelter) {
        if (turnTo_ != facing_) Move(State::Turning, Turn);
        else if (shelterWalking_) Move(State::ShelterWalkStart, WalkStart, 1, 1, shelterTravelScale_);
        else Move(State::ShelterRunStart, RunStart, 1, 1, shelterTravelScale_);
        return;
    }
    if (route_ == Route::Exit) {
        running_ = true;
        pace_ = 1.;
    }
    if (turnTo_ != facing_) Move(State::Turning, Turn);
    else Start();
}

void StrayCat::Start() {
    Move(State::Starting, running_ ? RunStart : WalkStart, 1, pace_);
}

void StrayCat::Stride() {
    const auto& normal = running_ ? RunLoop : WalkLoop;
    const auto& variation = running_ ? RunPlay : WalkLook;
    const auto& stop = running_ ? RunStop : WalkStop;
    const float remaining = (destination_ - x_) * facing_;
    const bool room = route_ == Route::Exit || remaining >= variation.travel + stop.travel;
    if (useVariation_ && room && Between(0, 1) < .2) {
        useVariation_ = false;
        Move(State::Stride, variation, pace_, pace_);
    } else Move(State::Stride, normal, pace_, pace_);
}

void StrayCat::Brake() {
    Move(State::Braking, running_ ? RunStop : WalkStop, pace_, 1);
}

void StrayCat::Sit() { Move(State::Sitting, cat_art::Sit); }

void StrayCat::Sleep() { Hold(State::Lying, 96 / static_cast<double>(SitSleep.fps)); }

void StrayCat::Wake() {
    const double age = clock_ - asleepAt_;
    const double ready = age + std::max(0., Ear.duration - EarAge(age));
    const double aligned = std::ceil(ready / Breath.duration - 1e-8) * Breath.duration;
    Hold(State::WakeWait, std::max(0., aligned - age));
}

bool StrayCat::Disturb() {
    return route_ != Route::Shelter && state_ == State::Sleeping && Encounter(true);
}

double StrayCat::RainEventTime() const {
    if (!std::isfinite(rainAt_) || route_ != Route::Garden ||
        (state_ != State::Seated && state_ != State::Sleeping && state_ != State::Looking)) return Forever;
    const double when = std::max(clock_, rainAt_);
    if (departAt_ - when < 38 || land_.shelter + land_.origin < 65 ||
        ShelterStaging(land_) + land_.origin + 30 > width_ ||
        ShelterStaging(land_) - land_.shelter - ShelterEntryRoot < 80 ||
        x_ < land_.shelter + 20 || x_ > land_.limit) return Forever;
    return when;
}

void StrayCat::BeginRain() {
    rainAt_ = Forever;
    rainStarted_ = clock_;
    route_ = Route::Shelter;
    const float staging = ShelterStaging(land_);
    shelterWalking_ = staging - x_ > 6;
    if (shelterWalking_) {
        const float distance = staging - x_;
        const float ends = WalkStart.travel + WalkStop.travel;
        shelterSteps_ = std::max(0, static_cast<int>(std::lround((distance - ends) / WalkLoop.travel)));
        shelterTravelScale_ = distance / (ends + shelterSteps_ * WalkLoop.travel);
        turnTo_ = 1;
    } else PrepareShelterRun();

    if (state_ == State::Sleeping) Wake();
    else if (state_ == State::Seated) Move(State::Rising, Rise);
    else StandThenGo();
}

void StrayCat::PrepareShelterRun() {
    shelterWalking_ = false;
    shelterTravelScale_ = (x_ - land_.shelter - ShelterEntryRoot) / (RunStart.travel + ShelterRunUp.travel);
    turnTo_ = -1;
}

bool StrayCat::Encounter(bool requested) {
    const double ear = EarAge(clock_ - asleepAt_);
    noticeAt_ = std::max(.6, Ear.duration - ear);
    wakeAt_ = noticeAt_ + .63;
    swatAt_ = wakeAt_ + NoticingSleep[std::size(NoticingSleep) - 1].time;
    fadeAt_ = swatAt_ + Swipes[std::size(Swipes) - 1].time + .27;
    flyEnd_ = fadeAt_ + .58;
    lieAt_ = std::max(swatAt_ + Swat.duration, flyEnd_ + .12);
    const double duration = lieAt_ + ReturningToSleep[std::size(ReturningToSleep) - 1].time;
    if (!requested && clock_ + duration > departAt_) return false;

    flyRoute_[0] = {0, 31, 25};
    flyRoute_[1] = {.65, 27, 23};
    flyRoute_[2] = {wakeAt_, 29, 24};
    flyRoute_[3] = {swatAt_, 32, 21};
    flyCount_ = 4;
    static_assert(5 + std::size(Dodges) <= std::tuple_size_v<decltype(flyRoute_)>);
    for (std::size_t i = 0; i < std::size(Swipes); ++i) {
        const auto& paw = Swipes[i];
        for (unsigned j = DodgeOffsets[i]; j < DodgeOffsets[i + 1]; ++j) {
            const auto& dodge = Dodges[j];
            flyRoute_[flyCount_++] = {swatAt_ + paw.time + dodge.time,
                paw.x + dodge.x, std::clamp(paw.y + dodge.y, 6.f, 34.f)};
        }
    }
    const auto last = flyRoute_[flyCount_ - 1];
    flyRoute_[flyCount_++] = {flyEnd_, last.x + 23, std::max(6.f, last.y - 8)};
    hadEncounter_ = true;
    Hold(State::Shooing, duration);
    return true;
}

void StrayCat::Finish() {
    if (clip_) x_ += facing_ * clip_->travel * travelScale_;
    switch (state_) {
    case State::Away:
        Enter();
        break;
    case State::Landing:
        destination_ = x_ - WalkStart.travel - WalkLoop.travel - WalkStop.travel;
        Start();
        break;
    case State::Seated: {
        const bool shouldSleep = walksSinceSleep_ >= 2 || Between(0, 1) < (walksSinceSleep_ ? .65 : .2);
        const float minimum = land_.fade ? std::min(land_.entry + land_.fade, land_.sleep) : width_ * .476f;
        const float maximum = land_.fade ? land_.limit : width_ * .768f;
        const float strideRoom = WalkStart.travel + WalkLoop.travel + WalkStop.travel;
        seekingBed_ = shouldSleep && land_.fade && std::abs(x_ - land_.sleep) >= strideRoom;
        if ((shouldSleep && !seekingBed_) || std::max(x_ - minimum, maximum - x_) < strideRoom) {
            Sleep();
            break;
        }
        ++walksSinceSleep_;
        legs_ = Between(0, 1) < .35 ? 2 : 1;
        strides_ = std::uniform_int_distribution<int>(2, 4)(random_);
        turnTo_ = facing_;
        if ((facing_ > 0 ? maximum - x_ : x_ - minimum) < strideRoom) turnTo_ *= -1;
        destination_ = turnTo_ > 0 ? maximum : minimum;
        if (seekingBed_) {
            turnTo_ = land_.sleep > x_ ? 1 : -1;
            destination_ = land_.sleep;
        }
        route_ = Route::Garden;
        running_ = false;
        useVariation_ = true;
        pace_ = Between(.96, 1.06);
        Move(State::Rising, Rise);
        break;
    }
    case State::Rising:
        StandThenGo();
        break;
    case State::Turning:
        facing_ *= -1;
        StandThenGo();
        break;
    case State::Starting:
        if (route_ == Route::Exit && (!running_ || facing_ != turnTo_)) Brake();
        else Stride();
        break;
    case State::Stride: {
        const auto& stop = running_ ? RunStop : WalkStop;
        const auto& stride = running_ ? RunLoop : WalkLoop;
        const float remaining = (destination_ - x_) * facing_;
        if (route_ == Route::Exit) {
            if (land_.fade ? x_ <= land_.entry : x_ <= -Offscreen || x_ >= width_ + Offscreen)
                Hold(State::Away, AwaySeconds);
            else if (running_ && facing_ == turnTo_) Stride();
            else Brake();
        } else if (route_ == Route::Arrival) {
            const float room = land_.fade ? land_.limit - x_ : std::numeric_limits<float>::infinity();
            if (remaining > stop.travel + stride.travel * .5f && (facing_ < 0 || room >= stride.travel + stop.travel)) Stride();
            else Brake();
        } else {
            if ((seekingBed_ || --strides_ > 0) && remaining >= stop.travel + stride.travel) Stride();
            else Brake();
        }
        break;
    }
    case State::Braking:
        if (route_ == Route::Exit) StandThenGo();
        else Hold(State::Looking, route_ == Route::Garden ? Between(1.1, 2.5) : .5);
        break;
    case State::Looking:
        if (route_ == Route::Garden && !seekingBed_ && --legs_ > 0) {
            strides_ = std::uniform_int_distribution<int>(2, 4)(random_);
            turnTo_ = -facing_;
            destination_ = land_.fade ? (turnTo_ > 0 ? land_.limit : std::min(land_.entry + land_.fade, land_.sleep))
                                      : width_ * (turnTo_ > 0 ? .768f : .476f);
            useVariation_ = true;
            StandThenGo();
        } else Sit();
        break;
    case State::Sitting:
        if (route_ == Route::Exit) Move(State::Rising, Rise);
        else {
            if (route_ == Route::Arrival) {
                departAt_ = clock_ + VisitSeconds;
                route_ = Route::Garden;
                if (land_.shelter && Between(0, 1) < .45) rainAt_ = clock_ + Between(35, 210);
            }
            if (seekingBed_) { seekingBed_ = false; Sleep(); }
            else Hold(State::Seated, Between(2, 6));
        }
        break;
    case State::Lying:
    case State::Shooing:
        asleepAt_ = clock_;
        walksSinceSleep_ = 0;
        if (route_ == Route::Exit) Wake();
        else Hold(State::Sleeping, Between(45, 90));
        break;
    case State::Sleeping:
        if (hadEncounter_ || Between(0, 1) >= .4 || !Encounter()) Wake();
        break;
    case State::WakeWait:
        Hold(State::Waking, 95 / static_cast<double>(SitSleep.fps));
        break;
    case State::Waking:
        if (route_ == Route::Exit || route_ == Route::Shelter) Move(State::Rising, Rise);
        else Hold(State::Seated, Between(2, 6));
        break;
    case State::ShelterWalkStart:
    case State::ShelterWalk:
        if (shelterSteps_ > 0) {
            --shelterSteps_;
            Move(State::ShelterWalk, WalkLoop, 1, 1, shelterTravelScale_);
        } else Move(State::ShelterWalkStop, WalkStop, 1, 1, shelterTravelScale_);
        break;
    case State::ShelterWalkStop:
        PrepareShelterRun();
        StandThenGo();
        break;
    case State::ShelterRunStart:
        Move(State::ShelterRun, ShelterRunUp, 1, 1, shelterTravelScale_);
        break;
    case State::ShelterRun:
        Hold(State::ShelterJump, RainJump.duration);
        break;
    case State::ShelterJump:
        Hold(State::ShelterHidden, .23);
        break;
    case State::ShelterHidden:
        Hold(State::ShelterPeek, RainPeek.duration);
        break;
    case State::ShelterPeek:
        Hold(State::ShelterWait, std::max(0., rainStarted_ + RainSeconds + RainPause - clock_));
        break;
    case State::ShelterWait:
        Hold(State::ShelterLeave, RainLeave.duration);
        break;
    case State::ShelterLeave:
        x_ = land_.shelter + ShelterStandRoot;
        facing_ = -1;
        route_ = Route::Garden;
        seekingBed_ = false;
        legs_ = 0;
        Hold(State::Looking, .8);
        break;
    }
}

void StrayCat::RenderSleep(SceneFrame& frame, double clock, double ear, double age, float zOpacity) const {
    const bool earMoving = ear >= 0 && ear < Ear.duration;
    const auto& base = earMoving ? BreathNoEar : Breath;
    DrawCel(frame, base.first + Index(base, std::fmod(std::max(0., clock), Breath.duration)), x_, Ground, facing_);
    if (earMoving) DrawCel(frame, Ear.first + Index(Ear, ear), x_, Ground, facing_);

    const double zClock = std::fmod(age, 6.);
    for (int i = 0; i < 3; ++i) {
        const double letter = zClock - i * .6;
        if (letter <= 0 || letter >= 2.3) continue;
        const auto level = AlphaLevel(zOpacity * .85 * std::min(letter / .2, 1.) * std::min((2.3 - letter) / .6, 1.));
        if (!level) continue;
        const float progress = static_cast<float>(letter / 2.3);
        const float drift = 18 * progress + .5f * std::sin(progress * 6.2831853f);
        const float scale = (5.2f + 2.3f * progress) * (i == 2 ? .108f : .1f);
        DrawCel(frame, ZOffset + level - 1, x_ + facing_ * 28 + drift, Ground - (16 + 18 * progress), 1, scale);
    }
}

void StrayCat::RenderEncounter(SceneFrame& frame, double age) const {
    if (age < wakeAt_) {
        const double startingBreath = std::fmod(entered_ - asleepAt_, Breath.duration);
        const double sleepAge = clock_ - asleepAt_;
        double ear = EarAge(entered_ - asleepAt_) + age;
        if (ear >= Ear.duration && age >= noticeAt_) ear = (age - noticeAt_) / .63 * Ear.duration;
        RenderSleep(frame, std::lerp(startingBreath, static_cast<double>(Breath.duration), age / wakeAt_),
            ear, sleepAge, static_cast<float>(1 - Smooth((age - .47) / .19)));
    } else {
        const auto& clip = age >= swatAt_ && age < swatAt_ + Swat.duration ? Swat : SitSleep;
        double time = 0;
        if (age < swatAt_) time = SleepClock(age - wakeAt_, NoticingSleep);
        else if (&clip == &Swat) time = age - swatAt_;
        else if (age >= lieAt_) time = SleepClock(age - lieAt_, ReturningToSleep);
        DrawCel(frame, clip.first + Index(clip, time), x_, Ground, facing_);
    }
    const auto level = AlphaLevel(Smooth(age / .55) * (1 - Smooth((age - fadeAt_) / (flyEnd_ - fadeAt_))));
    if (!level) return;
    const auto next = std::find_if(flyRoute_.begin() + 1, flyRoute_.begin() + flyCount_,
        [age](const FlyPoint& p) { return p.time >= age; });
    if (next == flyRoute_.begin() + flyCount_) return;
    const auto& previous = *(next - 1);
    const float u = static_cast<float>(Smooth((age - previous.time) / (next->time - previous.time)));
    const float x = std::lerp(previous.x, next->x, u) + .75f * std::sin(static_cast<float>(age * 9));
    const float y = std::lerp(previous.y, next->y, u) + .8f * std::sin(static_cast<float>(age * 13));
    const auto wing = static_cast<unsigned>(clock_ * FlyFps) % FlyFrames;
    const float flyX = x_ + facing_ * x;
    DrawCel(frame, FlyOffset + wing * AlphaSteps + level - 1,
        land_.fade ? std::min(land_.shore - 5, flyX) : flyX, y, 1, .48f);
}

void StrayCat::RenderRain(SceneFrame& frame) const {
    const double age = clock_ - rainStarted_;
    if (age >= RainSeconds) return;
    const float opacity = static_cast<float>(Smooth(age / .8) * (1 - Smooth((age - RainSeconds + .7) / .7)));
    if (!opacity) return;

    const auto& strip = Cels[RainStrip];
    const unsigned rows = strip.height / 2;
    const unsigned shift = static_cast<unsigned>(std::fmod(age * 76 * PixelsPerDip, static_cast<double>(rows)));
    // Reserve room for two leaf layers and the waking cat's sleep sprites.
    constexpr unsigned tiles = 9;
    const float span = std::max(strip.width / PixelsPerDip, frame.width / tiles);
    for (unsigned i = 0; i < tiles && i * span < frame.width && frame.count < tiles; ++i) {
        frame.sprites[frame.count++] = {strip.page, strip.x, strip.y + rows - shift, strip.width, rows, 0,
            i * span, 0, span, SceneHeight, opacity};
    }
}

void StrayCat::RenderShelter(SceneFrame& frame) const {
    const float bush = land_.shelter;
    const float bottom = Ground + ShelterBottom - land_.ground;
    const auto front = [&](double angle) {
        const auto bend = std::clamp(std::lround(angle), static_cast<long>(FirstShelterBend), 6L);
        DrawCel(frame, ShelterFront + static_cast<unsigned>(bend - FirstShelterBend), bush, bottom);
    };
    DrawCel(frame, ShelterBack, bush, bottom);
    if (route_ != Route::Shelter) {
        front(0);
        Render(frame);
        return;
    }

    const double age = clock_ - entered_;
    double bend = 0;
    switch (state_) {
    case State::ShelterJump: {
        const unsigned index = Index(RainJump, age);
        if (index == 0) DrawCel(frame, RunLoop.first + ShelterRunFrame, bush + ShelterEntryRoot, Ground, -1);
        else DrawCel(frame, RainJump.first + index, bush, Ground);
        bend = 6 * Smooth((age - ShelterTouch) / .12) * (1 - Smooth((age - ShelterLanding) / .3));
        break;
    }
    case State::ShelterHidden: break;
    case State::ShelterPeek:
        DrawCel(frame, RainPeek.first + Index(RainPeek, age), bush, Ground);
        bend = -3 * Smooth((age - .22) / .76);
        break;
    case State::ShelterWait: {
        const double pulse = std::fmod(age, 5.) - 3.335;
        const bool wet = clock_ < rainStarted_ + RainSeconds;
        DrawCel(frame, RainBlink.first + (wet && pulse > 0 && pulse < .25 ? Index(RainBlink, pulse) : 0), bush, Ground);
        bend = -3;
        break;
    }
    case State::ShelterLeave: {
        const unsigned index = Index(RainLeave, age);
        if (index + 1 == RainLeave.count)
            DrawCel(frame, WalkStop.first + WalkStop.count - 1, bush + ShelterStandRoot, Ground, -1);
        else DrawCel(frame, RainLeave.first + index, bush, Ground);
        const double open = Smooth((age - ShelterExitTouch) / .55);
        bend = (-3 - 4 * open) * (1 - Smooth((age - ShelterExitClear) / .4));
        break;
    }
    default: Render(frame); break;
    }
    front(bend);

    if (state_ != State::ShelterWait || clock_ >= rainStarted_ + RainSeconds) return;
    const double drop = std::fmod(age, 5.);
    if (drop < 1.46 || drop >= 2.72 || frame.count == frame.sprites.size()) return;
    const float growth = static_cast<float>(std::clamp((drop - 1.35) / 1.07, 0., 1.));
    const float fall = static_cast<float>(std::clamp((drop - 2.42) / .3, 0., 1.));
    DrawCel(frame, ShelterWater, bush + WaterTipX, Ground + WaterTipY - land_.ground + 11 * fall * fall,
            1, .64f * growth + .12f * fall);
    frame.sprites[frame.count - 1].opacity = .85f * (1 - std::clamp((fall - .7f) / .3f, 0.f, 1.f));
}

void StrayCat::Render(SceneFrame& frame) const {
    const double age = clock_ - entered_;
    if (clip_) {
        const double u = std::clamp(age / (stateEnd_ - entered_), 0., 1.);
        const double time = (stateEnd_ - entered_) * (rateFrom_ * u + (rateTo_ - rateFrom_) * u * u * u * (1 - .5 * u));
        const unsigned i = clip_->first + Index(*clip_, time);
        const float x = x_ + facing_ * Cels[i].root * travelScale_;
        const auto index = frame.count;
        DrawCel(frame, i, x, Ground - Cels[i].lift, facing_);
        if (land_.fade && frame.count > index && state_ != State::Landing &&
            (route_ == Route::Arrival || route_ == Route::Exit)) {
            frame.sprites[index].opacity = static_cast<float>(Smooth((x - land_.entry) / land_.fade));
        }
        return;
    }
    switch (state_) {
    case State::Away: break;
    case State::Looking: DrawCel(frame, WalkStop.first + WalkStop.count - 1, x_, Ground, facing_); break;
    case State::Seated: DrawCel(frame, SitSleep.first, x_, Ground, facing_); break;
    case State::Lying: DrawCel(frame, SitSleep.first + Index(SitSleep, age), x_, Ground, facing_); break;
    case State::Sleeping:
    case State::WakeWait: {
        const double sleepAge = clock_ - asleepAt_;
        const double ear = state_ == State::WakeWait ? EarAge(entered_ - asleepAt_) + age : EarAge(sleepAge);
        RenderSleep(frame, sleepAge, ear, sleepAge, 1);
        break;
    }
    case State::Waking:
        DrawCel(frame, SitSleep.first + (age >= 93 / static_cast<double>(SitSleep.fps) ? 0 : 96 + Index(SitSleep, age)), x_, Ground, facing_);
        break;
    case State::Shooing: RenderEncounter(frame, age); break;
    default: break;
    }
}

}
