#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "glass.hpp"

#include "rendering/page_strip.hpp"
#include "rendering/materials/frost.hpp"

namespace dockadia {
namespace {

class GlassScene final : public Scene {
public:
    explicit GlassScene(GlassStyle style) : style_(style) {}

    bool Load() override { return true; }
    void SetLayout(const SceneLayout& layout) override { layout_ = layout; }

    void Paint(std::span<std::uint32_t> pixels, const SceneLayout& layout) const override {
        if (!sampled_) {
            const std::uint32_t neutral = layout.light ? 0xffe4e6ea : 0xff30343c;
            material_.Update({&neutral, 1}, 1, 1, layout.light, style_);
        }
        material_.Paint(pixels, layout.pixelWidth, layout.pixelHeight, layout.light);
    }

    bool Advance(float, SceneFrame&) override {
        if (GetTickCount64() < desktopSampleAfterMs) return false;
        sampleAttempted_ = true;
        const int width = layout_.pixelWidth;
        const int height = layout_.pixelHeight;
        const bool frosted = style_ == GlassStyle::Frosted;
        const int bottom = layout_.screenY - 2;
        const int depth = frosted ? std::max(8, height / 4) : height;
        const int top = std::max(layout_.monitorTop, bottom - depth);
        if (width <= 0 || bottom <= top) return false;

        const int sampleWidth = std::clamp((width + 7) / 8, 1, 1024);
        const int sampleHeight = std::clamp((bottom - top + 7) / 8, frosted ? 1 : 4, 28);
        const auto screen = GetDC(nullptr);
        if (!screen) return false;
        bool changed = false;
        RECT area{layout_.screenX,top,layout_.screenX+width,bottom};
        const auto source = strip_.Prepare(screen,area,layout_.edge);
        if (source && sample_.Resize(screen, sampleWidth, sampleHeight)) {
            SetStretchBltMode(sample_.Dc(), HALFTONE);
            SetBrushOrgEx(sample_.Dc(), 0, 0, nullptr);
            if (StretchBlt(sample_.Dc(), 0, 0, sampleWidth, sampleHeight, source,
                           area.left, area.top, width, bottom - top, SRCCOPY)) {
                GdiFlush();
                changed = material_.Update(sample_.Pixels(), sampleWidth, sampleHeight, layout_.light, style_);
                sampled_ = true;
            }
        }
        ReleaseDC(nullptr, screen);
        if (changed) lastChange_ = GetTickCount64();
        return changed;
    }

    unsigned FrameIntervalMs() const override {
        if (!sampleAttempted_) return 16;
        const auto quiet = GetTickCount64() - lastChange_;
        if (quiet < 250) return 33;
        if (quiet < 700) return 100;
        if (quiet < 3'500) return 250;
        return style_ == GlassStyle::Frosted ? 400u : 300u;
    }

private:
    GlassStyle style_;
    SceneLayout layout_{};
    Bitmap sample_;
    PageStrip strip_;
    mutable GlassMaterial material_;
    ULONGLONG lastChange_{};
    bool sampled_{}, sampleAttempted_{};
};

}

std::unique_ptr<Scene> MakeFrostedGlass() { return std::make_unique<GlassScene>(GlassStyle::Frosted); }
std::unique_ptr<Scene> MakeLiquidGlass() { return std::make_unique<GlassScene>(GlassStyle::Liquid); }

}
