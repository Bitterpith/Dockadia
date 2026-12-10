#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "default_background.hpp"

#include "rendering/palette/page_palette.hpp"
#include "rendering/palette/taskbar_surface.hpp"

#include <vector>

namespace dockadia {
namespace {

class DefaultBackground final : public Scene {
public:
    bool Load() override { return true; }
    void SetPlaying(bool playing) override {
        if (!playing) sampler_.DiscardCandidate();
    }

    void SetLayout(const SceneLayout& layout) override {
        const bool schemeChanged = layout.light != layout_.light;
        layout_ = layout;
        if (row_.empty()) target_ = NeutralTaskbarPalette(layout.light);
        else if (schemeChanged && !sampled_) Retarget(NeutralTaskbarPalette(layout.light));

        const auto width = static_cast<std::size_t>(layout.pixelWidth);
        if (width == row_.size()) return;
        row_.resize(width);
        colors_.resize(width);
        transition_ = PageColorTransitionSeconds;
        UpdateRow();
    }

    void Paint(std::span<std::uint32_t> pixels, const SceneLayout& layout) const override {
        auto* output = pixels.data();
        for (int y = 0; y < layout.pixelHeight; ++y) {
            output = std::copy(row_.begin(), row_.end(), output);
        }
    }

    bool Advance(float elapsed, SceneFrame&) override {
        if (const auto page = sampler_.Update(layout_)) {
            sampled_ = true;
            Retarget(*page);
        }
        if (elapsed <= 0.f || transition_ >= PageColorTransitionSeconds) return false;
        transition_ = std::min(transition_ + elapsed, PageColorTransitionSeconds);
        return UpdateRow();
    }

    unsigned FrameIntervalMs() const override {
        return transition_ < PageColorTransitionSeconds ? 33u : 150u;
    }

private:
    void Retarget(const PageColors& page) {
        if (page == target_) return;
        target_ = page;
        from_ = colors_;
        transition_ = 0.f;
    }

    bool UpdateRow() {
        const float progress = transition_ / PageColorTransitionSeconds;
        const float shade = target_.seam ? .004f : .021f;
        bool changed = false;
        for (std::size_t x = 0; x < row_.size(); ++x) {
            const float position = (static_cast<float>(x) + .5f) / static_cast<float>(row_.size());
            auto color = TaskbarBaseTone(TaskbarSurfaceAt(target_, position),shade);
            if (progress < 1.f) {
                color = MixOklab(from_[x], color, PageColorBlend(progress, PageColorDelay(position)));
            }
            colors_[x] = color;
            const auto pixel = ToPixel(color);
            changed |= row_[x] != pixel;
            row_[x] = pixel;
        }
        return changed;
    }

    SceneLayout layout_{};
    PagePaletteSampler sampler_;
    PageColors target_{};
    std::vector<Oklab> colors_, from_;
    std::vector<std::uint32_t> row_;
    float transition_{PageColorTransitionSeconds};
    bool sampled_{};
};

}

std::unique_ptr<Scene> MakeDefaultBackground() {
    return std::make_unique<DefaultBackground>();
}

}
