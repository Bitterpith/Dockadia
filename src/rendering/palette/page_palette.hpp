#pragma once

#include "page_colors.hpp"
#include "rendering/scene.hpp"
#include "rendering/bitmap.hpp"

#include <vector>

namespace dockadia {

class PagePaletteSampler {
public:
    std::optional<PageColors> Update(const SceneLayout& layout);

private:
    Bitmap sample_, seamSample_;
    HWND foreground_{};
    std::array<HWND, SeamColors{}.size()> lastSources_{};
    std::array<bool, SeamColors{}.size()> lastBlocked_{};
    ULONGLONG nextSample_{}, holdUntil_{};
    std::vector<std::uint32_t> lastPixels_, lastSeamPixels_;
    std::optional<PageColors> measured_, accepted_;
};

}
