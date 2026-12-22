#include "scene_catalog.hpp"

#include "themes/default_background/default_background.hpp"
#include "themes/glass/glass.hpp"
#include "themes/watercolor_aquarium/motion.hpp"
#include "themes/watercolor_aquarium/resources.h"
#include "themes/moonlit_lily_pond/pond.hpp"
#include "themes/mist_glow/mist_glow.hpp"
#include "themes/beat_grid/beat_grid.hpp"
#include "games/stray_cat/cat_atlas.hpp"
#include "games/zero_gravity_janitor/janitor.hpp"

namespace dockadia {
namespace {

class AquariumScene final : public Scene {
public:
    bool Load() override { return art_.Load(); }

    void Paint(std::span<std::uint32_t> pixels, const SceneLayout& layout) const override {
        art_.Paint(pixels, layout.pixelWidth, layout.pixelHeight, layout.light, layout.leftAligned);
    }

    std::span<const SceneAsset> Assets() const override {
        static constexpr SceneAsset assets[]{{IDR_WATERCOLOR_CLIPS, AquariumAtlasWidth, AquariumAtlasHeight}};
        return assets;
    }

    void SetLayout(const SceneLayout& layout) override { motion_.Layout(layout.Width(), layout.leftAligned); }
    bool Advance(float dt, SceneFrame& frame) override { motion_.Advance(dt, frame); return false; }
    bool Interact() override {
        motion_.Feed();
        return true;
    }

private:
    WatercolorAquarium art_;
    WatercolorMotion motion_;
};

class PondScene final : public Scene {
public:
    bool Load() override { return art_.Load(); }

    void Paint(std::span<std::uint32_t> pixels, const SceneLayout& layout) const override {
        art_.Paint(pixels, layout);
    }

    std::span<const SceneAsset> Assets() const override { return cat_art::Assets; }
    void SetLayout(const SceneLayout& layout) override {
        if (layout.pixelHeight > 0) cat_.SetLand(PondArt::Land(layout.Width()));
    }
    bool Advance(float dt, SceneFrame& frame) override { cat_.Advance(dt, frame); return false; }
    unsigned FrameIntervalMs() const override { return cat_.FrameIntervalMs(); }
    bool Interact() override {
        cat_.Disturb();
        return true;
    }

private:
    PondArt art_;
    StrayCat cat_;
};

std::unique_ptr<Scene> MakeAquarium() { return std::make_unique<AquariumScene>(); }
std::unique_ptr<Scene> MakePond() { return std::make_unique<PondScene>(); }

constexpr SceneEntry Catalog[]{
    {L"--default", {L"默认", L"Default"}, MakeDefaultBackground, 7},
    {L"--mist-glow", {L"流光", L"Light Waves"}, MakeMistGlow, 0},
    {L"--beat-grid", {L"打击垫", L"Beat Pads"}, MakeBeatGrid, 6},
    {L"--frosted", {L"毛玻璃", L"Frosted Glass"}, MakeFrostedGlass, 1, true},
    {L"--liquid", {L"液态玻璃", L"Liquid Glass"}, MakeLiquidGlass, 2, true},
    {L"--aquarium", {L"鱼鱼", L"Fishies"}, MakeAquarium, 3},
    {L"--pond", {L"橘哩", L"Ginger"}, MakePond, 4},
    {L"--janitor", {L"轨道环卫", L"Space Janitor"}, MakeZeroGravityJanitor, 5},
};

}

std::span<const SceneEntry> SceneCatalog() { return Catalog; }

}
