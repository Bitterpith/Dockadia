#pragma once

#include <shlwapi.h>
#include <shcore.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.h>

#include <cmath>
#include <memory>
#include <vector>

#include "background_protocol.hpp"

namespace dockadia {

class SceneVisuals {
    struct Texture {
        unsigned width{}, height{};
        winrt::Windows::UI::Composition::SpriteVisual source{nullptr};
        bool pixelated{};
        HWND owner{};
        unsigned resource{};
    };
    struct Sprite {
        winrt::Windows::UI::Composition::SpriteVisual visual{nullptr};
        winrt::Windows::UI::Composition::CompositionVisualSurface region{nullptr};
        SceneSprite state{};
        bool visible{};
    };
    using SpritePool = std::array<Sprite, MaxSceneSprites>;

public:
    void Clear() {
        using winrt::Windows::UI::Xaml::Hosting::ElementCompositionPreview;
        ReleaseTaskbarIcon();
        ClearForeground();
        if (host_ && ElementCompositionPreview::GetElementChildVisual(host_) == root_) {
            ElementCompositionPreview::SetElementChildVisual(host_, nullptr);
        }
        sprites_ = {};
        textures_ = {};
        root_ = nullptr;
        host_ = nullptr;
        width_ = actualWidth_ = actualHeight_ = 0.f;
        nextForegroundProbe_ = 0;
    }

    bool SetTexture(const winrt::Windows::UI::Xaml::FrameworkElement& host, HWND owner,
                    SceneTextureHeader header, const BYTE* bytes, UINT length) {
        using namespace winrt::Windows::UI;
        if (header.index >= textures_.size() || !header.width || !header.height ||
            header.width > 4096 || header.height > 4096 || header.pixelated > 1 || !Attach(host)) return false;
        const auto compositor = root_.Compositor();
        auto& slot = textures_[header.index];
        const auto matches = [&](const Texture& texture) {
            return texture.owner == owner && texture.resource == header.resource &&
                texture.width == header.width && texture.height == header.height &&
                texture.pixelated == (header.pixelated != 0);
        };
        if (slot) return matches(*slot);
        // Composition visuals stay on their own compositor. Share an atlas only when
        // both taskbars use that compositor and belong to the same application session.
        thread_local std::vector<std::weak_ptr<const Texture>> cache;
        if (header.resource) {
            std::erase_if(cache, [](const auto& texture) { return texture.expired(); });
            for (const auto& entry : cache) {
                if (const auto texture = entry.lock(); texture && matches(*texture) && texture->source.Compositor() == compositor) {
                    slot = texture;
                    return true;
                }
            }
        }
        if (!length) return false;
        winrt::com_ptr<IStream> memory;
        memory.attach(SHCreateMemStream(bytes, length));
        if (!memory) return false;
        winrt::Windows::Storage::Streams::IRandomAccessStream stream{nullptr};
        winrt::check_hresult(CreateRandomAccessStreamOverStream(memory.get(), BSOS_DEFAULT,
            winrt::guid_of<decltype(stream)>(), winrt::put_abi(stream)));
        const auto image = Xaml::Media::LoadedImageSurface::StartLoadFromStream(stream);
        auto source = compositor.CreateSpriteVisual();
        source.Size({static_cast<float>(header.width), static_cast<float>(header.height)});
        auto brush = compositor.CreateSurfaceBrush(image);
        brush.Stretch(Composition::CompositionStretch::Fill);
        if (header.pixelated) brush.BitmapInterpolationMode(Composition::CompositionBitmapInterpolationMode::NearestNeighbor);
        source.Brush(brush);
        slot = std::make_shared<Texture>(
            Texture{header.width, header.height, std::move(source), header.pixelated != 0, owner, header.resource});
        if (header.resource) cache.push_back(slot);
        return true;
    }

    BackgroundReply Present(const SceneFrame& frame, TaskbarEdge edge) {
        using namespace winrt::Windows::UI::Composition;
        using winrt::Windows::UI::Xaml::Hosting::ElementCompositionPreview;
        if (!root_ || ElementCompositionPreview::GetElementChildVisual(host_) != root_) {
            return BackgroundReply::Detached;
        }
        if (!std::isfinite(frame.width) || frame.width <= 0 || frame.width > 16384 ||
            frame.count > sprites_.size() || frame.foregroundCount > frame.count) return BackgroundReply::Skipped;
        for (unsigned i = 0; i < frame.count; ++i) {
            if (!Valid(frame.sprites[i])) return BackgroundReply::Skipped;
        }
        const float actualWidth = static_cast<float>(host_.ActualWidth());
        const float actualHeight = static_cast<float>(host_.ActualHeight());
        if (actualWidth <= 0 || actualHeight <= 0) return BackgroundReply::Skipped;
        const bool geometryChanged = frame.width != width_ || actualWidth != actualWidth_ || actualHeight != actualHeight_ || edge != edge_;
        if (geometryChanged) {
            root_.Size({frame.width, SceneHeight});
            const float along = (Vertical(edge) ? actualHeight : actualWidth) / frame.width;
            const float across = (Vertical(edge) ? actualWidth : actualHeight) / SceneHeight;
            using winrt::Windows::Foundation::Numerics::float4x4;
            auto matrix = float4x4::identity();
            matrix.m11 = along;
            matrix.m22 = across;
            if (Vertical(edge)) {
                matrix.m11 = matrix.m22 = 0.f;
                matrix.m12 = along;
                matrix.m21 = edge == TaskbarEdge::Left ? -across : across;
                if (edge == TaskbarEdge::Left) matrix.m41 = actualWidth;
            } else if (edge == TaskbarEdge::Top) {
                matrix.m22 = -across;
                matrix.m42 = actualHeight;
            }
            root_.TransformMatrix(matrix);
            edge_ = edge;
            width_ = frame.width;
            actualWidth_ = actualWidth;
            actualHeight_ = actualHeight;
        }
        if (foreground_ && (foregroundHost_.XamlRoot() != host_.XamlRoot() ||
            ElementCompositionPreview::GetElementChildVisual(foregroundHost_) != foreground_))
            ClearForeground();
        bool mountedForeground = false;
        if (frame.foregroundCount && !foreground_ && GetTickCount64() >= nextForegroundProbe_) {
            nextForegroundProbe_ = GetTickCount64() + 1000;
            AttachForeground();
            mountedForeground = static_cast<bool>(foreground_);
        }
        if (foreground_ && (geometryChanged || mountedForeground)) {
            try {
                const auto origin = host_.TransformToVisual(foregroundHost_).TransformPoint({0.f, 0.f});
                foreground_.Offset({origin.X, origin.Y, 0.f});
                foreground_.Size(root_.Size());
                foreground_.TransformMatrix(root_.TransformMatrix());
            } catch (...) {
                ClearForeground();
            }
        }
        const unsigned lowerCount = foreground_ ? frame.count - frame.foregroundCount : frame.count;
        PresentSprites(root_, sprites_, frame.sprites.data(), lowerCount);
        if (foreground_)
            PresentSprites(foreground_, foregroundSprites_, frame.sprites.data() + lowerCount, frame.foregroundCount);
        return BackgroundReply::Applied;
    }

    void DrawTaskbarIcon(const winrt::Windows::UI::Xaml::Media::LoadedImageSurface& surface,
                         float x, float y, float width, float height, float angle, float opacity) {
        const auto root = foreground_ ? foreground_ : root_;
        if (icon_ && root != iconRoot_) ReleaseTaskbarIcon();
        if (!root || !surface || opacity <= 0.f) {
            if (icon_) icon_.IsVisible(false);
            return;
        }
        if (!icon_) {
            const auto compositor = root.Compositor();
            icon_ = compositor.CreateSpriteVisual();
            icon_.IsHitTestVisible(false);
            auto brush = compositor.CreateSurfaceBrush(surface);
            brush.Stretch(winrt::Windows::UI::Composition::CompositionStretch::Fill);
            icon_.Brush(brush);
            root.Children().InsertAtTop(icon_);
            iconRoot_ = root;
        }
        const float w = Vertical(edge_) ? height : width;
        const float h = Vertical(edge_) ? width : height;
        icon_.Size({w,h});
        using namespace winrt::Windows::Foundation::Numerics;
        // The snapshot already faces the screen. Undo the scene orientation before its flight spin.
        auto basis = float4x4::identity();
        if (Vertical(edge_)) {
            basis.m11 = basis.m22 = 0.f;
            basis.m12 = edge_ == TaskbarEdge::Left ? -1.f : 1.f;
            basis.m21 = 1.f;
        } else if (edge_ == TaskbarEdge::Top) {
            basis.m22 = -1.f;
        }
        icon_.TransformMatrix(make_float4x4_translation(-w*.5f,-h*.5f,0.f) * basis *
                              make_float4x4_rotation_z(angle) * make_float4x4_translation(x,y,0.f));
        icon_.Opacity(opacity);
        icon_.IsVisible(true);
    }

    void ReleaseTaskbarIcon() {
        if (iconRoot_ && icon_) iconRoot_.Children().Remove(icon_);
        icon_ = nullptr;
        iconRoot_ = nullptr;
    }

private:
    void PresentSprites(const winrt::Windows::UI::Composition::ContainerVisual& root,
                        SpritePool& pool, const SceneSprite* commands, unsigned count) {
        using namespace winrt::Windows::UI::Composition;
        for (unsigned i = 0; i < count; ++i) {
            const auto& command = commands[i];
            auto& sprite = pool[i];
            if (!sprite.visual) {
                const auto compositor = root.Compositor();
                sprite.visual = compositor.CreateSpriteVisual();
                sprite.visual.IsHitTestVisible(false);
                sprite.region = compositor.CreateVisualSurface();
                auto brush = compositor.CreateSurfaceBrush(sprite.region);
                brush.Stretch(CompositionStretch::Fill);
                sprite.visual.Brush(brush);
                if (root == iconRoot_ && icon_) root.Children().InsertBelow(sprite.visual, icon_);
                else root.Children().InsertAtTop(sprite.visual);
            }
            const auto& previous = sprite.state;
            if (!sprite.visible || command.texture != previous.texture) {
                const auto& texture = *textures_[command.texture];
                sprite.region.SourceVisual(texture.source);
                sprite.visual.Brush().as<CompositionSurfaceBrush>().BitmapInterpolationMode(texture.pixelated
                    ? CompositionBitmapInterpolationMode::NearestNeighbor
                    : CompositionBitmapInterpolationMode::Linear);
            }
            if (!sprite.visible || command.sourceX != previous.sourceX || command.sourceY != previous.sourceY) {
                sprite.region.SourceOffset({static_cast<float>(command.sourceX), static_cast<float>(command.sourceY)});
            }
            if (!sprite.visible || command.sourceWidth != previous.sourceWidth || command.sourceHeight != previous.sourceHeight) {
                sprite.region.SourceSize({static_cast<float>(command.sourceWidth), static_cast<float>(command.sourceHeight)});
            }
            if (!sprite.visible || command.width != previous.width || command.height != previous.height) {
                sprite.visual.Size({command.width, command.height});
                sprite.visual.CenterPoint({command.width * .5f, command.height * .5f, 0.f});
            }
            if (!sprite.visible || command.opacity != previous.opacity) sprite.visual.Opacity(command.opacity);
            if (!sprite.visible || command.angle != previous.angle) sprite.visual.RotationAngle(command.angle);
            if (!sprite.visible || command.flip != previous.flip) {
                sprite.visual.Scale({command.flip ? -1.f : 1.f, 1.f, 1.f});
            }
            if (!sprite.visible || command.x != previous.x || command.y != previous.y) {
                sprite.visual.Offset({command.x, command.y, 0.f});
            }
            if (!sprite.visible) sprite.visual.IsVisible(true);
            sprite.state = command;
            sprite.visible = true;
        }
        for (std::size_t i = count; i < pool.size() && pool[i].visible; ++i) {
            pool[i].visual.IsVisible(false);
            pool[i].visible = false;
        }
    }

    void AttachForeground() noexcept {
        namespace xaml = winrt::Windows::UI::Xaml;
        using xaml::Hosting::ElementCompositionPreview;
        try {
            const auto island = host_.XamlRoot();
            if (!island) return;
            auto parent = island.Content().try_as<xaml::FrameworkElement>();
            if (!parent || parent == host_ || ElementCompositionPreview::GetElementChildVisual(parent)) {
                parent = nullptr;
                for (auto element = xaml::Media::VisualTreeHelper::GetParent(host_); element;
                     element = xaml::Media::VisualTreeHelper::GetParent(element)) {
                    if (winrt::get_class_name(element) == L"Taskbar.TaskbarFrame") {
                        parent = element.try_as<xaml::FrameworkElement>();
                        break;
                    }
                }
            }
            if (!parent || parent.XamlRoot() != island || ElementCompositionPreview::GetElementChildVisual(parent)) return;
            const auto compositor = root_.Compositor();
            auto visual = compositor.CreateContainerVisual();
            visual.Clip(compositor.CreateInsetClip());
            visual.IsHitTestVisible(false);
            ElementCompositionPreview::SetElementChildVisual(parent, visual);
            foregroundHost_ = std::move(parent);
            foreground_ = std::move(visual);
        } catch (...) {
        }
    }

    void ClearForeground() {
        using winrt::Windows::UI::Xaml::Hosting::ElementCompositionPreview;
        if (foreground_ && iconRoot_ == foreground_) ReleaseTaskbarIcon();
        if (foregroundHost_ && ElementCompositionPreview::GetElementChildVisual(foregroundHost_) == foreground_)
            ElementCompositionPreview::SetElementChildVisual(foregroundHost_, nullptr);
        foregroundSprites_ = {};
        foreground_ = nullptr;
        foregroundHost_ = nullptr;
    }

    bool Attach(const winrt::Windows::UI::Xaml::FrameworkElement& host) {
        using winrt::Windows::UI::Xaml::Hosting::ElementCompositionPreview;
        if (root_) return host_ == host && ElementCompositionPreview::GetElementChildVisual(host) == root_;
        if (!host) return false;
        auto compositor = ElementCompositionPreview::GetElementVisual(host).Compositor();
        auto root = compositor.CreateContainerVisual();
        root.Clip(compositor.CreateInsetClip());
        // The rectangle normally has no child visual. Leave an existing custom tree intact.
        if (ElementCompositionPreview::GetElementChildVisual(host)) return false;
        ElementCompositionPreview::SetElementChildVisual(host, root);
        host_ = host;
        root_ = std::move(root);
        return true;
    }

    bool Valid(const SceneSprite& command) const {
        if (command.texture >= textures_.size() || !textures_[command.texture]) return false;
        const auto& texture = *textures_[command.texture];
        return texture.source && command.sourceX < texture.width && command.sourceY < texture.height &&
            command.sourceWidth && command.sourceWidth <= texture.width - command.sourceX &&
            command.sourceHeight && command.sourceHeight <= texture.height - command.sourceY && command.flip <= 1 &&
            std::isfinite(command.x) && std::isfinite(command.y) && std::isfinite(command.angle) &&
            command.opacity >= 0 && command.opacity <= 1 &&
            command.width > 0 && command.width <= 16384 &&
            command.height > 0 && command.height <= 512;
    }

    winrt::Windows::UI::Xaml::FrameworkElement host_{nullptr};
    winrt::Windows::UI::Xaml::FrameworkElement foregroundHost_{nullptr};
    winrt::Windows::UI::Composition::ContainerVisual root_{nullptr};
    winrt::Windows::UI::Composition::ContainerVisual foreground_{nullptr};
    winrt::Windows::UI::Composition::ContainerVisual iconRoot_{nullptr};
    winrt::Windows::UI::Composition::SpriteVisual icon_{nullptr};
    std::array<std::shared_ptr<const Texture>, MaxSceneTextures> textures_{};
    SpritePool sprites_{}, foregroundSprites_{};
    ULONGLONG nextForegroundProbe_{};
    TaskbarEdge edge_{};
    float width_{}, actualWidth_{}, actualHeight_{};
};

}
