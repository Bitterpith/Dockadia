#pragma once

#include "bitmap.hpp"
#include "taskbar_edge.hpp"
#include <algorithm>

namespace dockadia {

// Expose the page strip in scene coordinates before GDI downsamples it. This keeps the
// exact contact pixel and the same rounding at every depth, including on reversed edges.
class PageStrip {
public:
    HDC Prepare(HDC screen, RECT& area, TaskbarEdge edge) {
        if (edge == TaskbarEdge::Bottom) return screen;
        const auto physical = ToScreenRect(area, edge);
        const int length = area.right-area.left, depth = area.bottom-area.top;
        const int width = physical.right-physical.left, height = physical.bottom-physical.top;
        if (!physical_.Resize(screen,width,height) || !logical_.Resize(screen,length,depth) ||
            !BitBlt(physical_.Dc(),0,0,width,height,screen,physical.left,physical.top,SRCCOPY) || !GdiFlush()) return nullptr;
        const auto src = physical_.Pixels();
        auto dst = logical_.Pixels();
        for (int v=0; v<depth; ++v)
            for (int u=0; u<length; ++u)
                dst[v*length+u] = src[ScreenIndex(u,v,length,depth,edge)];
        area = {0,0,length,depth};
        return logical_.Dc();
    }

private:
    Bitmap physical_, logical_;
};

}
