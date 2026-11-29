#pragma once

#include "audio/light_pad/light_pad_analysis.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace dockadia::beat_grid {

// Fixed design reference, not a fresh baseline on each device or launch.
// Current approved taskbar: 3200 x 106 px, DPI 211, 48 px pitch, 66 columns.
// All presentation distances use this one scale; audio and durations do not.
struct PadGeometry {
    static constexpr float ReferenceColumns = 66.f;
    static constexpr std::array RoleOrder{audio::PadRole::Action, audio::PadRole::Detail, audio::PadRole::Body};

    int columns{};
    float scale{};
    std::array<std::array<int, 2>, 3> lanes{};

    static PadGeometry ForColumns(int columns) {
        PadGeometry result;
        if (columns <= 0) return result;
        result.columns = columns;
        result.scale = columns / ReferenceColumns;
        const int endMargin = std::min((columns - 1) / 2, (columns + 9) / 10);
        const int active = columns - 2 * endMargin;
        // Round the cumulative boundaries so the 5:3:2 lanes share edges.
        std::array edges{0, (active + 1) / 2, (8 * active + 5) / 10, active};
        if (active >= 3) {
            edges[1] = std::clamp(edges[1], 1, active - 2);
            edges[2] = std::clamp(edges[2], edges[1] + 1, active - 1);
        }
        for (std::size_t slot = 0; slot < RoleOrder.size(); ++slot) {
            const int first = std::min(edges[slot], active - 1);
            const int last = std::max(first, edges[slot + 1] - 1);
            result.lanes[static_cast<unsigned>(RoleOrder[slot])] = {endMargin + first, endMargin + last};
        }
        return result;
    }

    std::array<int, 2> Bounds(unsigned role) const {
        return lanes[role];
    }

    int Anchor(unsigned role, float position) const {
        const auto [first, last] = Bounds(role);
        constexpr auto defaultPositions = audio::LightPadFrame{}.positions;
        const float offset = (position - defaultPositions[role]) * columns;
        return std::clamp(static_cast<int>(std::lround(.5f * (first + last) + offset)), first, last);
    }
};

}
