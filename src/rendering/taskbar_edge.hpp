#pragma once

#include <cstdint>

namespace dockadia {

// Scene x follows the controls. Scene y runs from the page to the outside of the screen.
enum class TaskbarEdge : std::uint32_t { Bottom, Top, Left, Right };

constexpr bool Vertical(TaskbarEdge edge) {
    return edge == TaskbarEdge::Left || edge == TaskbarEdge::Right;
}

template<class Rect>
constexpr Rect ToSceneRect(Rect r, TaskbarEdge edge) {
    switch (edge) {
    case TaskbarEdge::Top:   return {r.left, -r.bottom, r.right, -r.top};
    case TaskbarEdge::Left:  return {r.top, -r.right, r.bottom, -r.left};
    case TaskbarEdge::Right: return {r.top, r.left, r.bottom, r.right};
    default: return r;
    }
}

template<class Rect>
constexpr Rect ToScreenRect(Rect r, TaskbarEdge edge) {
    if (edge == TaskbarEdge::Left) return {-r.bottom, r.left, -r.top, r.right};
    return ToSceneRect(r, edge);
}

// Row-major screen-buffer index for a pixel in the logical length-by-thickness image.
constexpr int ScreenIndex(int u, int v, int length, int thickness, TaskbarEdge edge) {
    switch (edge) {
    case TaskbarEdge::Top:   return (thickness-1-v)*length+u;
    case TaskbarEdge::Left:  return u*thickness+thickness-1-v;
    case TaskbarEdge::Right: return u*thickness+v;
    default: return v*length+u;
    }
}

}
