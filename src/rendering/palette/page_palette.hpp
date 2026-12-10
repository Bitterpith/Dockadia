#pragma once

#include "page_colors.hpp"
#include "rendering/scene.hpp"
#include "rendering/page_strip.hpp"

#include <vector>

namespace dockadia {

inline constexpr int PageSampleColumns = 48;

class PagePaletteSampler {
public:
    std::optional<PageColors> Update(const SceneLayout& layout);
    void DiscardCandidate() { candidateSince_.reset(); }

private:
    Bitmap sample_;
    PageStrip strip_;
    std::vector<std::uint32_t> lastCapture_;
    std::array<float,PageSampleColumns> lastCoverage_{};
    RECT lastArea_{};
    TaskbarEdge lastEdge_{};
    HWND foreground_{};
    ULONGLONG nextSample_{};
    std::optional<PageColors> measured_;
    std::optional<ULONGLONG> candidateSince_; // When set, measured_ is awaiting confirmation.
    std::optional<PageColors> accepted_;
};

}
