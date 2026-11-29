#pragma once

#include "rendering/scene_frame.hpp"

#include <limits>
#include <random>

namespace dockadia {
namespace cat_art { struct Clip; struct Waypoint; }

struct CatLand {
    float origin, entry, limit, sleep, shore, ground, fade, shelter;
};

class StrayCat {
public:
    explicit StrayCat(std::uint32_t seed = std::random_device{}()) : random_(seed) {}
    void Advance(float seconds, SceneFrame& frame);
    void Reset();
    bool Disturb();
    void SetLand(CatLand land) { land_ = land; }
    unsigned FrameIntervalMs() const;

private:
    enum class State { Away, Landing, Seated, Rising, Starting, Stride, Braking, Looking,
                       Turning, Sitting, Lying, Sleeping, WakeWait, Waking, Shooing,
                       ShelterWalkStart, ShelterWalk, ShelterWalkStop, ShelterRunStart, ShelterRun,
                       ShelterJump, ShelterHidden, ShelterPeek, ShelterWait, ShelterLeave };
    enum class Route { Arrival, Garden, Exit, Shelter };

    double Between(double low, double high);
    void Enter();
    void Depart();
    void Finish();
    void Hold(State state, double seconds);
    void Move(State state, const cat_art::Clip& clip, double from = 1, double to = 1, float travelScale = 1.f);
    void StandThenGo();
    void Start();
    void Stride();
    void Brake();
    void Sit();
    void Sleep();
    void Wake();
    bool Encounter(bool requested = false);
    double RainEventTime() const;
    void BeginRain();
    void PrepareShelterRun();
    void RenderRain(SceneFrame& frame) const;
    void RenderShelter(SceneFrame& frame) const;
    void Render(SceneFrame& frame) const;
    void RenderSleep(SceneFrame& frame, double clock, double ear, double sleepAge, float zOpacity) const;
    void RenderEncounter(SceneFrame& frame, double age) const;

    struct FlyPoint { double time; float x, y; };
    std::array<FlyPoint, 24> flyRoute_{};
    std::size_t flyCount_{};
    std::mt19937 random_;
    State state_{State::Away};
    Route route_{Route::Arrival};
    const cat_art::Clip* clip_{};
    double clock_{}, entered_{}, stateEnd_{}, departAt_{std::numeric_limits<double>::infinity()}, asleepAt_{};
    double rateFrom_{1}, rateTo_{1}, pace_{1};
    double rainAt_{std::numeric_limits<double>::infinity()}, rainStarted_{};
    double noticeAt_{}, wakeAt_{}, swatAt_{}, fadeAt_{}, flyEnd_{}, lieAt_{};
    float width_{}, x_{}, destination_{};
    float travelScale_{1.f}, shelterTravelScale_{1.f};
    CatLand land_{};
    int facing_{1}, turnTo_{1}, lastEntrance_{-1};
    int strides_{}, legs_{}, walksSinceSleep_{}, shelterSteps_{};
    bool running_{}, useVariation_{}, hadEncounter_{}, seekingBed_{}, shelterWalking_{};
};

}
