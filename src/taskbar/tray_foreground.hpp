#pragma once

#include "../rendering/tray_contrast.hpp"
#include "language_glyph.hpp"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
#include <vector>

namespace dockadia {
namespace xaml = winrt::Windows::UI::Xaml;
namespace animation = xaml::Media::Animation;

class TrayForeground {
    using Text = xaml::Controls::TextBlock;
    using SolidBrush = xaml::Media::SolidColorBrush;
    struct Item {
        Text text;
        animation::Storyboard overrideStyle{nullptr};
        SolidBrush brush{nullptr};

        void Stop() noexcept {
            try { if (overrideStyle) overrideStyle.Stop(); } catch (...) {}
            overrideStyle = nullptr;
            brush = nullptr;
        }

        void Apply(uint8_t gray) {
            const auto native = text.GetAnimationBaseValue(Text::ForegroundProperty()).try_as<SolidBrush>();
            if (!native) { Stop(); return; }
            const auto color = native.Color();
            const auto [low, high] = std::minmax({color.R, color.G, color.B});
            if (high - low > 12 || !color.A) { Stop(); return; }
            const winrt::Windows::UI::Color ink{color.A, gray, gray, gray};
            if (!overrideStyle) {
                // An animation layer leaves Explorer's bindings and local values intact.
                SolidBrush replacement(ink);
                replacement.Opacity(native.Opacity());
                animation::DiscreteObjectKeyFrame key;
                key.KeyTime({});
                key.Value(replacement);
                animation::ObjectAnimationUsingKeyFrames frames;
                frames.KeyFrames().Append(key);
                animation::Storyboard::SetTarget(frames, text);
                animation::Storyboard::SetTargetProperty(frames, L"Foreground");
                animation::Storyboard story;
                story.Children().Append(frames);
                story.Begin();
                overrideStyle = std::move(story);
                brush = std::move(replacement);
            } else {
                if (brush.Color() != ink) brush.Color(ink);
                if (brush.Opacity() != native.Opacity()) brush.Opacity(native.Opacity());
            }
        }
    };

    struct Node {
        xaml::DependencyObject element;
        bool systemGroup{}, glyph{}, language{}, languageImage{};
    };

    void Discover(const xaml::FrameworkElement& host) {
        std::vector<Text> found;
        std::vector<xaml::Controls::Image> images;
        std::vector<Node> pending{{host.XamlRoot().Content()}};
        while (!pending.empty()) {
            auto node = std::move(pending.back());
            pending.pop_back();
            if (!node.element) continue;
            const auto type = winrt::get_class_name(node.element);
            if (type == L"Taskbar.TaskListButton") continue;
            const auto fe = node.element.try_as<xaml::FrameworkElement>();
            if (fe) {
                const auto name = fe.Name();
                node.language |= (type == L"SystemTray.Stack" && name == L"NonActivatableStack") ||
                    type == L"SystemTray.LanguageImageIconContent" || type == L"SystemTray.LanguageTextIconContent" ||
                    (type == L"SystemTray.AdaptiveTextBlock" && name == L"LanguageInnerTextBlock");
                if (type == L"SystemTray.ImageIconContent" || type == L"SystemTray.LanguageImageIconContent") {
                    if (!node.language) continue;
                    node.languageImage = true;
                }
                if (node.languageImage) {
                    if (const auto image = fe.try_as<xaml::Controls::Image>()) { images.push_back(image); continue; }
                }
                if (type == L"SystemTray.DateTimeIconContent" || type == L"SystemTray.ChevronIconView" ||
                    name == L"ControlCenterButton" || name == L"NotificationCenterButton" ||
                    name == L"NonActivatableStack") node.systemGroup = true;
                if (type == L"SystemTray.DateTimeIconContent" || type == L"SystemTray.TextIconContent" ||
                    type == L"SystemTray.LanguageTextIconContent" || type == L"SystemTray.BatteryIconContent")
                    node.glyph = true;
                if ((node.systemGroup && node.glyph) || (node.language && !node.languageImage)) {
                    if (const auto text = fe.try_as<Text>()) { found.push_back(text); continue; }
                }
            }
            const auto count = xaml::Media::VisualTreeHelper::GetChildrenCount(node.element);
            for (int i = 0; i < count; ++i)
                pending.push_back({xaml::Media::VisualTreeHelper::GetChild(node.element, i), node.systemGroup, node.glyph,
                                   node.language, node.languageImage});
        }
        std::erase_if(images_, [&](const auto& item) {
            return std::ranges::find(images, item->Element()) == images.end();
        });
        for (const auto& image : images) {
            if (std::ranges::none_of(images_, [&](const auto& item) { return item->Element() == image; }))
                images_.push_back(std::make_shared<LanguageGlyph>(image));
        }
        std::erase_if(items_, [&](Item& item) {
            if (std::ranges::find(found, item.text) != found.end()) return false;
            item.Stop();
            return true;
        });
        for (const auto& text : found)
            if (std::ranges::find(items_, text, &Item::text) == items_.end()) items_.push_back({text});
    }

public:
    bool HighContrast() const { return highContrast_; }

    void Reset() noexcept {
        for (auto& item : items_) item.Stop();
        items_.clear();
        images_.clear();
        nextNativeCheck_ = 0;
        contrast_ = {};
        nextDiscovery_ = 0;
    }

    void Update(const xaml::FrameworkElement& host, std::span<const std::byte> pixels,
                unsigned width, unsigned height, bool dirty) {
        if (!host || !host.XamlRoot()) { Reset(); return; }
        const auto now = GetTickCount64();
        if (now >= nextAccessibility_) {
            HIGHCONTRASTW state{sizeof(state)};
            highContrast_ = !SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(state), &state, 0) ||
                            (state.dwFlags & HCF_HIGHCONTRASTON);
            nextAccessibility_ = now + 500;
        }
        if (highContrast_) {
            if (contrast_.gray >= 0) Reset();
            return;
        }
        if (dirty || contrast_.gray < 0) sample_ = TaskbarLuminance(pixels, width, height);
        const int previousGray = contrast_.gray;
        contrast_.Update(sample_, static_cast<float>(now - lastUpdate_) / 1000.f);
        lastUpdate_ = now;
        if (previousGray == contrast_.gray && now < nextNativeCheck_ && now < nextDiscovery_) return;
        nextNativeCheck_ = now + 150;
        if (now >= nextDiscovery_) {
            Discover(host);
            nextDiscovery_ = now + 2000;
        }
        for (const auto& image : images_) {
            try { image->Apply(static_cast<uint8_t>(contrast_.gray)); } catch (...) {}
        }
        for (auto& item : items_) {
            try { item.Apply(static_cast<uint8_t>(contrast_.gray)); } catch (...) { item.Stop(); }
        }
    }

private:
    std::vector<Item> items_;
    std::vector<std::shared_ptr<LanguageGlyph>> images_;
    ULONGLONG lastUpdate_{}, nextNativeCheck_{};
    TrayContrast contrast_;
    float sample_{};
    bool highContrast_{};
    ULONGLONG nextAccessibility_{}, nextDiscovery_{};
};
}
