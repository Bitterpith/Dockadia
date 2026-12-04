#pragma once

#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.Graphics.Imaging.h>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <vector>

#include "../rendering/scene.hpp"

namespace dockadia {

namespace xaml = winrt::Windows::UI::Xaml;

struct TaskbarIcon {
    xaml::Controls::Image image{nullptr};
    xaml::FrameworkElement button{nullptr};
    xaml::Media::ImageSource source{nullptr};
    winrt::hstring id;
    float x{}, y{}, width{}, height{};
};

inline std::vector<xaml::FrameworkElement> TaskbarAppButtons(const xaml::FrameworkElement& host) {
    if (!host || !host.XamlRoot()) return {};
    std::vector<winrt::Windows::UI::Xaml::DependencyObject> stack{host.XamlRoot().Content()};
    std::vector<xaml::FrameworkElement> buttons;
    while (!stack.empty()) {
        auto element = stack.back();
        stack.pop_back();
        if (!element) continue;
        if (winrt::get_class_name(element) == L"Taskbar.TaskListButton") {
            if (const auto button = element.try_as<xaml::FrameworkElement>()) buttons.push_back(button);
            continue;
        }
        for (int index = 0; index < xaml::Media::VisualTreeHelper::GetChildrenCount(element); ++index)
            stack.push_back(xaml::Media::VisualTreeHelper::GetChild(element, index));
    }
    return buttons;
}

inline winrt::Windows::Foundation::Rect LayoutRect(const xaml::FrameworkElement& element,
                                                   const xaml::FrameworkElement& host, TaskbarEdge edge) {
    if (!element || !host || element.Visibility() != xaml::Visibility::Visible ||
        !host.XamlRoot() || element.XamlRoot() != host.XamlRoot()) return {};
    const auto height = static_cast<float>(Vertical(edge) ? host.ActualWidth() : host.ActualHeight());
    if (height <= 0.f) return {};
    const float unit = SceneHeight / height;
    const float width = static_cast<float>(element.ActualWidth());
    const float elementHeight = static_cast<float>(element.ActualHeight());
    if (width <= 0 || elementHeight <= 0) return {};
    const auto origin = element.TransformToVisual(host).TransformPoint({0.f, 0.f});
    struct Bounds { float left, top, right, bottom; };
    const auto rect = ToSceneRect(Bounds{origin.X,origin.Y,origin.X+width,origin.Y+elementHeight}, edge);
    const auto hostRect = ToSceneRect(Bounds{0,0,static_cast<float>(host.ActualWidth()),
                                              static_cast<float>(host.ActualHeight())}, edge);
    return {(rect.left-hostRect.left)*unit, (rect.top-hostRect.top)*unit,
            (rect.right-rect.left)*unit, (rect.bottom-rect.top)*unit};
}

struct TaskbarMetrics {
    TaskbarControlLayout controls{};
    TaskbarAppRange apps{};
    bool ready{};
};

inline TaskbarMetrics ReadTaskbarMetrics(const xaml::FrameworkElement& host, TaskbarEdge edge) {
    if (!host || !host.XamlRoot() || host.ActualHeight() <= 0. || host.ActualWidth() <= 0.) return {};
    const float width = static_cast<float>(Vertical(edge) ? host.ActualHeight()*SceneHeight/host.ActualWidth()
                                                          : host.ActualWidth()*SceneHeight/host.ActualHeight());
    TaskbarMetrics result{};
    auto& controls = result.controls;
    TaskbarAppRange apps{16384.f, 0.f};
    winrt::Windows::Foundation::Rect start{}, search{};
    std::vector<xaml::DependencyObject> stack{host.XamlRoot().Content()};
    while (!stack.empty()) {
        auto element = stack.back();
        stack.pop_back();
        if (!element) continue;
        if (const auto framework = element.try_as<xaml::FrameworkElement>()) {
            const auto className = winrt::get_class_name(element);
            const std::wstring_view type(className.c_str());
            const auto id = xaml::Automation::AutomationProperties::GetAutomationId(element);
            const bool app = type == L"Taskbar.TaskListButton";
            const bool tray = type.starts_with(L"SystemTray.");
            const bool startButton = id == L"StartButton" || framework.Name() == L"StartButton";
            const bool searchButton = id == L"SearchButton" || framework.Name() == L"SearchButton";
            if (app || tray || startButton || searchButton) {
                const auto bounds = LayoutRect(framework, host, edge);
                const auto right = bounds.X + bounds.Width;
                if (bounds.Width > 0.f && bounds.X >= 0.f && right <= width + 2.f) {
                    if (app || startButton || searchButton) controls.leadingEnd = std::max(controls.leadingEnd, right);
                    if (app && right < 16384.f) {
                        apps.left = std::min(apps.left, bounds.X);
                        apps.right = std::max(apps.right, right);
                    }
                    if (startButton && !start.Width) start = bounds;
                    if (searchButton && !search.Width) search = bounds;
                    if (tray && bounds.X > width * .45f &&
                        (!controls.trayStart || bounds.X < controls.trayStart)) controls.trayStart = bounds.X;
                }
            }
            if (app) continue;
        }
        for (int index = 0; index < xaml::Media::VisualTreeHelper::GetChildrenCount(element); ++index)
            stack.push_back(xaml::Media::VisualTreeHelper::GetChild(element, index));
    }
    if (start.Width > 0.f && start.X < width * .10f) {
        controls.entranceStart = start.X + start.Width - 6.f * SceneHeight / 71.f;
        if (search.Width > 0.f && search.X < controls.entranceStart + SceneHeight * 1.5f)
            controls.entranceStart = std::max(controls.entranceStart, search.X + std::min(search.Width, SceneHeight * 1.64f));
    }
    if (apps.left < apps.right) result.apps = apps;
    result.ready = width > 0.f;
    return result;
}

inline xaml::Controls::Image ButtonIcon(const xaml::FrameworkElement& button) {
    std::vector<xaml::DependencyObject> stack{button};
    while (!stack.empty()) {
        auto element = stack.back();
        stack.pop_back();
        if (const auto image = element.try_as<xaml::Controls::Image>(); image && image.Name() == L"Icon" && image.Source())
            return image;
        for (int index = 0; index < xaml::Media::VisualTreeHelper::GetChildrenCount(element); ++index)
            stack.push_back(xaml::Media::VisualTreeHelper::GetChild(element, index));
    }
    return nullptr;
}

inline TaskbarIcon FindTaskbarIcon(const xaml::FrameworkElement& host, float mouth, int direction,
                                  const xaml::FrameworkElement& previous, TaskbarEdge edge) {
    TaskbarIcon best;
    float nearest = 27.f;
    for (const auto& button : TaskbarAppButtons(host)) {
        if (button == previous) continue;
        const auto bounds = LayoutRect(button, host, edge);
        if (bounds.Width <= 0.f || std::abs(bounds.X + bounds.Width * .5f - mouth) > 77.f) continue;
        const auto image = ButtonIcon(button);
        const auto rect = LayoutRect(image, host, edge);
        const float x = rect.X + rect.Width * .5f;
        const float distance = (x - mouth) * direction;
        if (!image || rect.Width < 10.f || rect.Width > 45.f || rect.Height < 10.f || rect.Height > 45.f ||
            distance < 0.f || distance >= nearest || rect.Y < 0.f || rect.Y + rect.Height > SceneHeight) continue;
        nearest = distance;
        best = {image, button, image.Source(), xaml::Automation::AutomationProperties::GetAutomationId(button),
                x, rect.Y + rect.Height * .5f, rect.Width, rect.Height};
    }
    return best;
}

inline bool StillTaskbarIcon(const TaskbarIcon& icon, const xaml::FrameworkElement& host, TaskbarEdge edge) {
    if (!icon.image || !icon.button || icon.image.Source() != icon.source ||
        xaml::Automation::AutomationProperties::GetAutomationId(icon.button) != icon.id) return false;
    auto parent = xaml::Media::VisualTreeHelper::GetParent(icon.image);
    while (parent && parent != icon.button) parent = xaml::Media::VisualTreeHelper::GetParent(parent);
    if (!parent) return false;
    const auto rect = LayoutRect(icon.image, host, edge);
    return std::abs(rect.Width - icon.width) < 1.f && std::abs(rect.Height - icon.height) < 1.f &&
        std::abs(rect.X + rect.Width * .5f - icon.x) < 2.f && std::abs(rect.Y + rect.Height * .5f - icon.y) < 2.f;
}

}
