#pragma once

#include "rendering/scene_frame.hpp"
#include "clip_atlas.hpp"
#include "watercolor.hpp"

#include <array>

namespace dockadia {

class WatercolorMotion {
public:
    void Layout(float width, bool leftAligned);
    bool Feed();
    void Advance(float seconds, SceneFrame& frame);

private:
    struct Fish {
        float x{}, y{}, vx{}, vy{}, yaw{}, phase{}, target{}, rest{};
        bool right{};
    };
    struct Feeding {
        int fish = -1;
        float x{}, y{}, age{}, chew{}, timeout{};
        bool fromLeft{};
    };
    struct Bubble { float x{}, y{}, age{}; bool active{}; };

    void Update(float seconds);
    void DrawFish(SceneFrame& frame, std::size_t index) const;
    void DrawFood(SceneFrame& frame) const;
    void DrawBubble(SceneFrame& frame, float age, float x, float y, float size) const;
    void DrawScenery(SceneFrame& frame) const;
    static float Lane(std::size_t index);

    std::array<Fish, 2> fish_{};
    std::array<Bubble, 2> bubbles_{};
    Feeding feeding_;
    double elapsed_{};
    float offset_{}, width_{}, left_{}, right_{};
    bool leftAligned_{};
};

}

