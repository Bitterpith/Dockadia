#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "scene_host.hpp"
#include "taskbar/background_protocol.hpp"

namespace dockadia {

std::span<const std::byte> ResourceBytes(unsigned id) {
    const auto module = GetModuleHandleW(nullptr);
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    const auto data = resource ? LoadResource(module, resource) : nullptr;
    const auto bytes = data ? static_cast<const std::byte*>(LockResource(data)) : nullptr;
    return bytes ? std::span(bytes, SizeofResource(module, resource)) : std::span<const std::byte>{};
}

void SceneHost::Select(std::unique_ptr<Scene> scene) {
    SetPlaying(false);
    scene_ = std::move(scene);
    ++generation_;
    layout_ = {};
    nextControls_ = nextCheck_ = 0;
    pixelsDirty_ = true;
    texturesReady_ = sentFrame_ = false;
    lastFrame_ = {};
}

void SceneHost::SetPlaying(bool playing) {
    if (playing_ != playing) {
        scene_->SetPlaying(playing);
        playing_ = playing;
    }
    if (!playing) ResetFrameClock();
}

void SceneHost::Pause(TaskbarBackground& background) {
    background.ReleaseIcon();
    if (sentFrame_ && scene_->RestoreStaticOnPause() && lastFrame_.count) {
        const SceneFrame still{layout_.Width()};
        if (!background.HasSurface(generation_) || background.Present(PaintPixels(true, false), &still)) {
            lastFrame_ = still;
            sentFrame_ = false;
        }
    }
    SetPlaying(false);
}

std::span<const std::uint32_t> SceneHost::PaintPixels(bool required, bool motionBase) {
    if (!required && !motionBase) return {};
    pixels_.resize(static_cast<std::size_t>(layout_.pixelWidth) * layout_.pixelHeight);
    if (!(motionBase && scene_->PaintMotionBase(pixels_, layout_))) {
        if (!required) return {};
        scene_->Paint(pixels_, layout_);
    }
    if (layout_.edge == TaskbarEdge::Bottom) return pixels_;
    const int length = layout_.pixelWidth, thickness = layout_.pixelHeight;
    screenPixels_.resize(pixels_.size());
    for (int v=0; v<thickness; ++v)
        for (int u=0; u<length; ++u)
            screenPixels_[ScreenIndex(u,v,length,thickness,layout_.edge)] = pixels_[v*length+u];
    return screenPixels_;
}

bool SceneHost::LoadTextures(TaskbarBackground& background, HWND owner) {
    if (texturesReady_) return true;
    const auto assets = scene_->Assets();
    if (!assets.empty() && !background.ClearScene(owner)) return false;
    for (unsigned i = 0; i < assets.size(); ++i) {
        const auto& asset = assets[i];
        const auto bytes = asset.bytes.empty() ? ResourceBytes(asset.resource) : asset.bytes;
        if (!background.SetTexture(owner, i, asset, bytes)) return false;
    }
    texturesReady_ = true;
    return true;
}

bool SceneHost::Refresh(TaskbarBackground& background, HWND owner, HWND taskbar, const SceneLayout& requested,
                        bool visible, bool playing, bool verify) {
    if (!scene_ || !visible || !background.Connect(taskbar, owner, requested.edge)) {
        Pause(background);
        return false;
    }
    if (!SceneSurface::ValidSize(requested.pixelWidth, requested.pixelHeight)) {
        Pause(background);
        background.Restore(owner);
        return false;
    }
    const auto now = GetTickCount64();
    if (background.HasSurface(generation_) && (verify || (playing && now >= nextCheck_))) {
        nextCheck_ = now + 3000;
        if (background.ImageStatus(owner) == BackgroundReply::Detached) background.ForgetSurface();
    }
    const bool mounted = background.HasSurface(generation_);
    if (!mounted) texturesReady_ = sentFrame_ = false;

    auto layout = requested;
    if (scene_->TracksTaskbarControls()) {
        const bool sameGeometry = layout.pixelWidth == layout_.pixelWidth && layout.pixelHeight == layout_.pixelHeight &&
            layout.leftAligned == layout_.leftAligned && layout.edge == layout_.edge;
        if (sameGeometry) layout.controls = layout_.controls;
        if (!sameGeometry || !mounted || (playing && now >= nextControls_)) {
            if (const auto controls = background.ControlLayout(owner, layout)) layout.controls = *controls;
            nextControls_ = now + 1000;
        }
    }
    if (layout != layout_) {
        auto previous = layout_;
        previous.controls = layout.controls;
        if (layout != previous) background.ReleaseIcon();
        layout_ = layout;
        scene_->SetLayout(layout_);
        pixelsDirty_ = true;
    }

    const int width = Vertical(layout_.edge) ? layout_.pixelHeight : layout_.pixelWidth;
    const int height = Vertical(layout_.edge) ? layout_.pixelWidth : layout_.pixelHeight;
    if (!mounted || !background.HasSize(width, height, layout_.edge)) {
        const auto pixels = PaintPixels(true, sentFrame_ && !scene_->Assets().empty());
        if (!background.Mount(owner, generation_, width, height, layout_.edge, pixels)) {
            Pause(background);
            return false;
        }
        pixelsDirty_ = false;
        sentFrame_ = false;
    }

    if (!playing) {
        Pause(background);
        if (pixelsDirty_ && background.Present(PaintPixels(true, sentFrame_ && !scene_->Assets().empty()))) {
            pixelsDirty_ = false;
        }
        return false;
    }
    if (!LoadTextures(background, owner)) {
        Pause(background);
        return false;
    }

    scene_->SetIconAccess(&background);
    SetPlaying(true);
    return pixelsDirty_ || !sentFrame_ || scene_->NeedsFrame();
}

bool SceneHost::Tick(TaskbarBackground& background) {
    if (!playing_) return false;
    const auto now = std::chrono::steady_clock::now();
    const auto maxStep = std::chrono::milliseconds(std::max(67u, 3 * scene_->FrameIntervalMs()));
    const auto elapsed = lastTick_ ? now - *lastTick_ : std::chrono::steady_clock::duration::zero();
    const float step = std::min(std::chrono::duration<float>(elapsed), std::chrono::duration<float>(maxStep)).count();
    lastTick_ = now;

    SceneFrame frame{layout_.Width()};
    pixelsDirty_ |= scene_->Advance(step, frame);
    const bool hasSprites = !scene_->Assets().empty();
    const bool updateSprites = hasSprites && (!sentFrame_ || frame.width != lastFrame_.width ||
        frame.count != lastFrame_.count || frame.foregroundCount != lastFrame_.foregroundCount ||
        frame.icon != lastFrame_.icon ||
        !std::equal(frame.sprites.begin(), frame.sprites.begin() + frame.count, lastFrame_.sprites.begin()));
    const auto pixels = PaintPixels(pixelsDirty_, hasSprites && (!sentFrame_ || pixelsDirty_));
    if ((!pixels.empty() || updateSprites) && !background.Present(pixels, updateSprites ? &frame : nullptr)) return true;
    if (updateSprites) lastFrame_ = frame;
    pixelsDirty_ = false;
    sentFrame_ = true;
    const bool more = scene_->NeedsFrame();
    if (!more) ResetFrameClock();
    return more;
}

}
