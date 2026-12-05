#pragma once

#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <memory>

namespace dockadia {

// Some Windows input-mode indicators deliver the actual character as a transparent image.
class LanguageGlyph : public std::enable_shared_from_this<LanguageGlyph> {
    using Preview = winrt::Windows::UI::Xaml::Hosting::ElementCompositionPreview;
    using Image = winrt::Windows::UI::Xaml::Controls::Image;
public:
    explicit LanguageGlyph(Image image) : image_(std::move(image)) {}
    const Image& Element() const { return image_; }
    ~LanguageGlyph() { Detach(); }

    void Apply(uint8_t gray) {
        const auto source = image_.Source();
        if (source != source_) {
            Detach();
            source_ = source;
            ++version_;
            checked_ = monochrome_ = false;
            retry_ = 0;
        }
        if (!source || image_.ActualWidth() <= 0 || image_.ActualHeight() <= 0) return;
        if (!checked_ && GetTickCount64() >= retry_) {
            checked_ = true;
            Inspect(weak_from_this(), image_, version_);
        }
        if (!monochrome_) return;
        const winrt::Windows::UI::Color ink{255, gray, gray, gray};
        const auto child = Preview::GetElementChildVisual(image_);
        if (overlay_ && child != overlay_) Detach();
        if (overlay_) {
            if (brush_.Color() != ink) brush_.Color(ink);
            return;
        }
        if (child) return;
        const auto mask = image_.GetAlphaMask();
        if (!mask) return;
        const auto compositor = Preview::GetElementVisual(image_).Compositor();
        auto brush = compositor.CreateColorBrush(ink);
        auto fill = compositor.CreateMaskBrush();
        fill.Mask(mask);
        fill.Source(brush);
        auto visual = compositor.CreateSpriteVisual();
        visual.IsHitTestVisible(false);
        visual.RelativeSizeAdjustment({1, 1});
        visual.Brush(fill);
        Preview::SetElementChildVisual(image_, visual);
        overlay_ = std::move(visual);
        brush_ = std::move(brush);
    }

private:
    static winrt::fire_and_forget Inspect(std::weak_ptr<LanguageGlyph> weak, Image image, unsigned version) {
        try {
            winrt::Windows::UI::Xaml::Media::Imaging::RenderTargetBitmap bitmap;
            co_await bitmap.RenderAsync(image, 48, 48);
            const auto pixels = co_await bitmap.GetPixelsAsync();
            const auto self = weak.lock();
            if (!self || self->version_ != version || self->source_ != image.Source()) co_return;
            unsigned coverage{}, clear{}, colored{};
            const auto data = pixels.data();
            for (unsigned i = 0; i + 3 < pixels.Length(); i += 4) {
                const auto alpha = data[i + 3];
                if (alpha < 20) ++clear;
                if (alpha < 96) continue;
                ++coverage;
                const auto [lo, hi] = std::minmax({data[i], data[i + 1], data[i + 2]});
                if ((hi - lo) * 255 > 24 * alpha) ++colored;
            }
            if (coverage) {
                self->monochrome_ = clear > pixels.Length() / 64 && colored * 100 < coverage;
                co_return;
            }
        } catch (...) {}
        if (const auto self = weak.lock(); self && self->version_ == version) {
            self->checked_ = false;
            self->retry_ = GetTickCount64() + 2000;
        }
    }

    void Detach() noexcept {
        try {
            if (overlay_ && Preview::GetElementChildVisual(image_) == overlay_)
                Preview::SetElementChildVisual(image_, nullptr);
        } catch (...) {}
        overlay_ = nullptr;
        brush_ = nullptr;
    }

    Image image_;
    winrt::Windows::UI::Xaml::Media::ImageSource source_{nullptr};
    winrt::Windows::UI::Composition::SpriteVisual overlay_{nullptr};
    winrt::Windows::UI::Composition::CompositionColorBrush brush_{nullptr};
    unsigned version_{};
    ULONGLONG retry_{};
    bool checked_{}, monochrome_{};
};
}
