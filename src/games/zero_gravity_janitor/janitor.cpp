#include "janitor.hpp"
#include "../../../assets/games/zero-gravity-janitor/production/orbital-wreckyard/native/art.hpp"
#include "rendering/sprite_pixels.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>

namespace dockadia {
namespace {

using namespace janitor_art;
constexpr float Unit = SceneHeight / ArtHeight;
constexpr float Pi = std::numbers::pi_v<float>;
constexpr float HomeX = 132.f, HomeY = 37.f;
constexpr unsigned ActorTexture = 0, EffectsTexture = 1, StarsTexture = 2, DebrisTexture = 3;
constexpr auto DebrisArt = janitor_art::Assets[DebrisTexture];
constexpr unsigned FrameBudget = std::size(Debris) + StarGroups + 3 + 1 + 1 + 1 + 4;
constexpr float AfterCollection = std::numeric_limits<float>::infinity();
static_assert(FrameBudget <= MaxSceneSprites);

float Clamp(float value) { return std::clamp(value, 0.f, 1.f); }
float Smooth(float value) {
    const float t = Clamp(value);
    return t * t * (3.f - 2.f * t);
}

struct Placement { int width, bay, planet, planetWidth, clearLeft, clearRight; };

Placement Place(const SceneLayout& layout) {
    const int width = std::max(stage.width + leftCap.width + rightCap.width,
        static_cast<int>(std::lround(layout.Width() / Unit)));
    const int clearLeft = width * ClearLeft / ReferenceWidth;
    const int clearRight = width * ClearRight / ReferenceWidth;
    const int left = std::max(leftCap.width, clearLeft);
    const int right = std::min(width - rightCap.width, clearRight);
    const int free = right - left;
    const int planetCandidate = std::clamp(free - stage.width - PlanetMinGap, 0, PlanetWidth);
    const int planetWidth = planetCandidate >= PlanetMinWidth ? planetCandidate : 0;
    const int planet = right - planetWidth;
    const int bay = planetWidth
        ? planet - std::min(PlanetGap, free - stage.width - planetWidth) - stage.width
        : std::clamp(right - stage.width, leftCap.width, width - rightCap.width - stage.width);
    return {width, bay, planet, planetWidth, clearLeft, clearRight};
}

int Mirrored(int offset, int width) {
    const int position = offset % (width * 2);
    return position < width ? position : width * 2 - position - 1;
}

struct StripColumn { int source, join{-1}; float blend{}; };

StripColumn SampleStripColumn(const Placement& field, int column) {
    const int bayEnd = field.bay + stage.width;
    const int tail = field.width - rightCap.width;
    if (column < leftCap.width) return {column};
    if (column < field.bay) {
        const int source = west.start + Mirrored(column - leftCap.width, west.width);
        const int gap = field.bay - column;
        return gap > JoinBlend ? StripColumn{source} :
            StripColumn{source, stage.start - gap, 1.f - static_cast<float>(gap) / JoinBlend};
    }
    if (column < bayEnd) return {stage.start + column - field.bay};
    if (column < tail) {
        const int source = east.start + Mirrored(column - bayEnd, east.width);
        const int gap = tail - column;
        return gap > JoinBlend ? StripColumn{source} :
            StripColumn{source, rightCap.start - gap, 1.f - static_cast<float>(gap) / JoinBlend};
    }
    return {rightCap.start + column - tail};
}

std::uint32_t Mix(std::uint32_t a, std::uint32_t b, float value) {
    return InterpolatePixel(a, b, static_cast<unsigned>(Clamp(value) * 256.f + .5f));
}

void PaintSearchlightBeam(std::span<std::uint32_t> pixels, const SceneLayout& layout, int lensX,
                          const Placement& field, std::span<const std::uint32_t> occlusion) {
    const int height = layout.pixelHeight;
    const int width = layout.pixelWidth;
    const int trayStart = layout.controls.trayStart > 0.f
        ? static_cast<int>(std::lround(layout.controls.trayStart * height / SceneHeight))
        : width - static_cast<int>(std::lround(464.f * height / ArtHeight));
    if (lensX <= 0) return;
    const int trayX = std::clamp(trayStart, 0, lensX - 1);
    const int reach = std::max(1, static_cast<int>(std::lround(height * 6.35f)));
    const int start = std::max(trayX, lensX - reach);
    const float length = static_cast<float>(lensX - start);
    const float fadeLength = std::max(1.f, .18f * length);
    const auto tint = layout.light ? 0xffbfe0f7u : 0xff3e6089u;
    const float intensity = layout.light ? 1.f : .67f;
    const int axis = static_cast<int>(std::lround(height * .525f));
    const float railLimit = std::min(axis, height - axis) - .095f * height;
    const float railFadeWidth = .08f * height;

    for (int x = start; x <= lensX; ++x) {
        const float distance = (lensX - x) / length;
        const float spread = 1.f - std::exp(-11.f * distance);
        const float halfWidth = height * (.155f + .153f * spread);
        const float edgeShape = 2.2f + 1.8f * std::exp(-6.5f * distance);
        const float brightness = .8f - .31f * std::min(1.f, distance) + .18f * std::exp(-9.f * distance);
        const float horizontal = intensity * brightness * Smooth((x - start) / fadeLength);
        const auto column = SampleStripColumn(field, x * field.width / width);
        const auto light = [&](int row, float opacity) {
            const int base = row * ArtHeight / height * StripWidth;
            const auto sample = [&](int source) { return static_cast<float>((occlusion[base + source] >> 16u) & 255u); };
            float blocked = sample(column.source);
            if (column.join >= 0) blocked = std::lerp(blocked, sample(column.join), column.blend);
            auto& pixel = pixels[static_cast<std::size_t>(row) * width + x];
            pixel = Mix(pixel, tint, opacity * (1.f - blocked / 255.f));
        };
        // Both sides share the same light profile and are occluded independently by station geometry.
        for (int row = 0; row + .5f < railLimit; ++row) {
            const float offset = row + .5f;
            const float railFade = Smooth((railLimit - offset) / railFadeWidth);
            const float vertical = std::exp2(-std::pow(offset / halfWidth, edgeShape));
            const float opacity = horizontal * vertical * railFade;
            light(axis - 1 - row, opacity);
            light(axis + row, opacity);
        }
    }
}

const Clip& Timing(Action action) { return Clips[static_cast<unsigned>(action)]; }
float Length(Action action) {
    const auto& clip = Timing(action);
    return static_cast<float>(clip.frames) / clip.fps;
}

unsigned PoseFrame(Action action, float time) {
    const auto& clip = Timing(action);
    const auto tick = static_cast<unsigned>(time * clip.fps);
    return clip.loop ? tick % clip.frames : std::min(tick, clip.frames - 1);
}

Region ActorCell(Action action, unsigned index) {
    const auto& clip = Timing(action);
    const unsigned slot = clip.first + (clip.reverse ? clip.frames - 1 - index : index);
    return {slot % ActorColumns * ActorWidth, slot / ActorColumns * ActorHeight, ActorWidth, ActorHeight};
}

bool IsCollectionAction(Action action) {
    return action == Action::CollectionCruise || action == Action::CollectionHover;
}

float SpawnX(const Placement& layout, const Spawn& spawn) {
    return spawn.x >= ReferenceBay && spawn.x < ReferenceBay + stage.width
        ? static_cast<float>(layout.bay + spawn.x - ReferenceBay)
        : static_cast<float>(spawn.x) * layout.width / ReferenceWidth;
}

struct StationArt {
    std::array<std::uint32_t, StripWidth * ArtHeight> base, searchlightOcclusion;
    std::array<std::uint32_t, PlanetWidth * PlanetHeight> planet;
    std::array<std::uint32_t, DebrisArt.width * DebrisArt.height> debris;
    std::array<std::uint32_t, ActorWidth * ActorHeight> idle;
    std::array<std::uint32_t, SearchlightWidth * ArtHeight> searchlight;
};

class JanitorScene final : public Scene {
public:
    bool Load() override {
        art_ = LoadSharedSpriteArt<StationArt>([](StationArt& art) {
            return LoadSpritePng(IDR_JANITOR_BASE, StripWidth, ArtHeight, art.base) &&
                LoadSpritePng(IDR_JANITOR_PLANET, PlanetWidth, PlanetHeight, art.planet) &&
                LoadSpritePng(DebrisArt.resource, DebrisArt.width, DebrisArt.height, art.debris) &&
                LoadSpritePng(IDR_JANITOR_STILL, ActorWidth, ActorHeight, art.idle) &&
                LoadSpritePng(IDR_JANITOR_SEARCHLIGHT, SearchlightWidth, ArtHeight, art.searchlight) &&
                LoadSpritePng(IDR_JANITOR_SEARCHLIGHT_OCCLUSION, StripWidth, ArtHeight, art.searchlightOcclusion);
        });
        return static_cast<bool>(art_);
    }

    void Paint(std::span<std::uint32_t> pixels, const SceneLayout& layout) const override {
        if (layout.pixelWidth <= 0 || layout.pixelHeight <= 0) return;
        const auto field = Place(layout);
        PaintBase(pixels, layout, field);
        const float scaleX = static_cast<float>(layout.pixelWidth) / field.width;
        const float scaleY = static_cast<float>(layout.pixelHeight) / ArtHeight;
        const auto draw = [&](std::span<const std::uint32_t> texture, int stride, Region region,
                              float x, float y, float scale = 1.f, SpriteSampling sampling = SpriteSampling::Nearest) {
            BlendSprite(pixels, layout.pixelWidth, layout.pixelHeight, texture, stride,
                {static_cast<int>(region.x), static_cast<int>(region.y), static_cast<int>(region.w), static_cast<int>(region.h)},
                x * scaleX, y * scaleY, region.w * scaleX * scale, region.h * scaleY * scale, false, sampling);
        };
        draw(art_->idle, ActorWidth, {0, 0, ActorWidth, ActorHeight}, field.bay + HomeX - PivotX, HomeY + ActorCropTop - PivotY);
        for (const auto& spawn : Debris) {
            const auto region = DebrisCells[spawn.effect];
            draw(art_->debris, DebrisArt.width, region, SpawnX(field, spawn) - region.w * spawn.scale * .5f,
                spawn.y - region.h * spawn.scale * .5f, spawn.scale, SpriteSampling::Area);
        }
    }

    bool PaintMotionBase(std::span<std::uint32_t> pixels, const SceneLayout& layout) const override {
        if (layout.pixelWidth <= 0 || layout.pixelHeight <= 0) return false;
        PaintBase(pixels, layout, Place(layout));
        return true;
    }

    std::span<const SceneAsset> Assets() const override { return janitor_art::Assets; }
    unsigned FrameIntervalMs() const override { return 42; }
    bool TracksTaskbarControls() const override { return true; }

    void SetLayout(const SceneLayout& layout) override {
        if (layout.pixelWidth <= 0 || layout.pixelHeight <= 0) return;
        const auto field = Place(layout);
        const float xUnit = layout.Width() / field.width;
        if (field.width == field_.width && xUnit == xUnit_) return;
        field_ = field;
        xUnit_ = xUnit;
        home_ = {field_.bay + HomeX, HomeY};
        appLeft_ = field_.width * (419.f / ReferenceWidth);
        appRight_ = field_.width * (1145.f / ReferenceWidth);
        westLimit_ = std::min(appLeft_ + 45.f, field_.bay + 50.f);
        eastLimit_ = std::max(westLimit_ + 100.f, field_.clearRight - 155.f);
        action_ = Action::Idle;
        age_ = clock_ = actionTime_ = glow_ = speed_ = 0.f;
        facing_ = gravity_ = 1;
        mode_ = Mode::Idle;
        phase_ = Phase::Flight;
        sweep_.reset();
        batchCount_ = 0;
        routeReadyAt_ = rangeReadAt_ = nextMisfireAt_ = 0.f;
        restRemaining_ = 0.f;
        nextRestAt_ = std::lerp(RestDelayMin, RestDelayMax, Random());
        appRangeKnown_ = false;
        waitingIcon_ = false;
        SeedDebris();
    }

    void SetIconAccess(TaskbarIconAccess* icons) override { icons_ = icons; }

    bool Interact() override {
        if (field_.width == 0 || (mode_ != Mode::Idle && mode_ != Mode::Fault)) return true;
        if (std::ranges::none_of(particles_, [](const Particle& p) { return !p.hidden && p.alpha > 0.f; }))
            return true;
        batchCount_ = 0;
        sweep_.reset();
        restRemaining_ = 0.f;
        waitingIcon_ = false;
        if (icons_) icons_->ReleaseIcon();
        for (auto& item : particles_) {
            if (item.hidden) item.readyAt = AfterCollection;
        }
        mode_ = Mode::Collect;
        glow_ = std::max(glow_, .2f);
        gravity_ = -gravity_;
        age_ = 0.f;
        const float left = static_cast<float>(field_.bay + LeftIntake.x);
        const float right = static_cast<float>(field_.bay + RightIntake.x);
        const float midpoint = (left + right) * .5f;
        const float pull = std::clamp(.8f + std::abs(home_.x - midpoint) / 780.f, .8f, 2.25f);
        const bool rewind = (Timing(action_).loop && actionTime_ <= Length(action_) * .5f) ||
            (action_ == Action::Start && PoseFrame(action_, actionTime_) < 3) || action_ == Action::Brake;
        collection_ = {.x = home_.x, .velocity = speed_ * facing_, .midpoint = midpoint,
                       .pull = pull, .end = pull, .rewind = rewind};
        speed_ = 0.f;
        for (unsigned i = 0; i < particles_.size(); ++i) {
            auto& particle = particles_[i];
            particle.collecting = !particle.hidden && particle.alpha > 0.f;
            if (!particle.collecting) continue;
            particle.from = particle.where;
            particle.fromScale = particle.scale;
            particle.fromAlpha = particle.alpha;
            const float x = particle.from.x;
            const bool goesLeft = x > right || (x >= left && (x < midpoint || (x == midpoint && gravity_ < 0)));
            particle.target = goesLeft ? Position{left, static_cast<float>(LeftIntake.y)}
                                       : Position{right, static_cast<float>(RightIntake.y)};
            const float distance = x - particle.target.x;
            particle.entry = particle.target.x + std::clamp(distance * .24f, -28.f, 28.f);
            particle.gravitySweep = std::min(16.f, std::abs(distance) * .18f);
            particle.duration = 1.05f + std::min(1.7f, std::abs(distance) / 910.f);
            collection_.end = std::max(collection_.end, i % 4 * .075f + particle.duration);
        }
        return true;
    }

    bool Advance(float seconds, SceneFrame& frame) override {
        if (field_.width == 0) return false;
        clock_ += seconds;
        age_ += seconds;
        UpdateActor(seconds);
        UpdateParticles(seconds);
        UpdateBatch(seconds);
        const float target = mode_ == Mode::Collect && age_ < collection_.end ? 1.f :
            mode_ == Mode::Collect || mode_ == Mode::Reward ? .4f : 0.f;
        glow_ = std::lerp(glow_, target, Clamp(seconds * (target > glow_ ? 9.f : 4.f)));
        Render(frame);
        return false;
    }

private:
    struct Position { float x, y; };
    enum class Mode { Idle, Collect, Reward, Fault };
    enum class Phase { Flight, Swallow, Recoil, Recover };
    struct Particle {
        Position where{}, spawn{}, from{}, target{};
        float entry{}, gravitySweep{}, duration{}, scale{}, alpha{}, fromScale{}, fromAlpha{}, readyAt{}, fadeFrom{-1.f};
        bool hidden{}, collecting{}, relocate{};
    };
    struct Pickup { unsigned index{}; Position from{}; float scale{}, elapsed{}; };
    struct Route { float x; int facing; float score; };
    struct Collection {
        float x{}, velocity{}, midpoint{}, pull{}, end{}, poseStart{}, relaxAt{};
        bool rewind{};
    };

    void PaintBase(std::span<std::uint32_t> pixels, const SceneLayout& layout, const Placement& field) const {
        const auto& strip = art_->base;
        for (int x = 0; x < layout.pixelWidth; ++x) {
            const int column = x * field.width / layout.pixelWidth;
            const auto sample = SampleStripColumn(field, column);
            const float shade = std::max(Clamp((field.clearLeft + 30.f - column) / 90.f),
                                         Clamp((column - field.clearRight + 64.f) / 110.f));
            for (int row = 0; row < layout.pixelHeight; ++row) {
                const int y = row * ArtHeight / layout.pixelHeight;
                auto pixel = strip[y * StripWidth + sample.source];
                if (sample.join >= 0) pixel = Mix(pixel, strip[y * StripWidth + sample.join], sample.blend);
                const float middle = 1.f - std::abs(y - ArtHeight * .5f) / (ArtHeight * .5f);
                pixel = Mix(pixel, 0xff060811u, shade * (.16f + .16f * middle));
                pixels[static_cast<std::size_t>(row) * layout.pixelWidth + x] = PlanetPixel(pixel, field, column, y);
            }
        }
        if (layout.secondary && layout.controls.trayStart <= 0.f) return;
        const int lampWidth = std::clamp(static_cast<int>(std::lround(
            static_cast<float>(layout.pixelHeight) * SearchlightWidth / ArtHeight)), 1, layout.pixelWidth);
        const int lampX = layout.pixelWidth - lampWidth;
        const int lensX = lampX + static_cast<int>(std::lround(lampWidth * .31f));
        PaintSearchlightBeam(pixels, layout, lensX, field, art_->searchlightOcclusion);
        BlendSprite(pixels, layout.pixelWidth, layout.pixelHeight, art_->searchlight, SearchlightWidth,
            {0, 0, SearchlightWidth, ArtHeight}, static_cast<float>(lampX), 0.f,
            static_cast<float>(lampWidth), static_cast<float>(layout.pixelHeight), false, SpriteSampling::Nearest);
    }

    std::uint32_t PlanetPixel(std::uint32_t backdrop, const Placement& field, int x, int y) const {
        if (!field.planetWidth || x < field.planet || x >= field.planet + field.planetWidth) return backdrop;
        const int h = std::max(1, PlanetHeight * field.planetWidth / PlanetWidth);
        const int top = PlanetTop + (PlanetHeight - h) / 2;
        if (y < top || y >= top + h) return backdrop;
        const int px = (x - field.planet) * PlanetWidth / field.planetWidth;
        const auto sample = art_->planet[(y - top) * PlanetHeight / h * PlanetWidth + px];
        const unsigned alpha = sample >> 24;
        if (alpha < 15) return backdrop;
        const auto channel = [&](unsigned shift) { return std::min(255u, ((sample >> shift) & 255u) * 255u / alpha); };
        const unsigned blue = channel(0), green = channel(8);
        if (blue < 46 || green <= ((backdrop >> 8) & 255u)) return backdrop;
        const auto oldBlue = static_cast<float>(backdrop & 255u);
        const auto oldGreen = static_cast<float>((backdrop >> 8) & 255u);
        float obstacle = Clamp((oldBlue - 45.f) / 35.f);
        if ((px >= 109 && px <= 159 && y >= 31) || y >= 52)
            obstacle = std::max(obstacle, Clamp((oldBlue - 41.f) / 16.f));
        if (oldGreen >= 52.f && oldGreen >= oldBlue * .76f) return backdrop;
        const float visibility = (alpha / 255.f) * Clamp((blue - 38.f) / 33.f) *
            Clamp((y - 8.f) / 4.f) * Clamp((66.f - y) / 14.f);
        const auto color = 0xff000000u | (std::max((backdrop >> 16) & 255u, channel(16)) << 16) | (green << 8) | blue;
        return Mix(backdrop, color, visibility * (1.f - obstacle) * .97f);
    }

    void SeedDebris() {
        for (unsigned i = 0; i < particles_.size(); ++i) {
            auto& p = particles_[i];
            p = {};
            p.spawn = p.where = {SpawnX(field_, Debris[i]), static_cast<float>(Debris[i].y)};
            p.scale = Debris[i].scale;
            p.alpha = 1.f;
        }
    }

    void UpdateParticles(float dt) {
        if (mode_ == Mode::Collect) {
            bool done = true;
            for (unsigned i = 0; i < particles_.size(); ++i) {
                auto& p = particles_[i];
                if (!p.collecting || p.hidden) continue;
                const float progress = Clamp((age_ - i % 4 * .075f) / p.duration);
                const float travel = Clamp(progress / .78f);
                const float pull = travel * travel * (.46f + .54f * travel);
                const float fade = Smooth((progress - .78f) / .22f);
                p.where.x = std::lerp(std::lerp(p.from.x, p.entry, pull) + gravity_ * p.gravitySweep * std::sin(Pi * travel),
                    p.target.x, fade);
                p.where.y = std::lerp(p.from.y, p.target.y, pull) + std::sin(Pi * progress) * 3.f * std::sin(i * 1.9f);
                p.scale = p.fromScale * (1.f - .65f * fade);
                p.alpha = p.fromAlpha * (1.f - fade);
                if (progress >= 1.f) {
                    p.hidden = true;
                    p.readyAt = AfterCollection;
                }
                done &= progress >= 1.f;
            }
            if (done && IsCollectionAction(action_) && age_ >= collection_.end + CollectionSettle) {
                mode_ = Mode::Reward;
                age_ = 0.f;
                SetAction(Action::Idle);
            }
            return;
        }
        if (mode_ == Mode::Reward) {
            if (age_ >= 2.2f) {
                mode_ = Mode::Idle;
                age_ = 0.f;
                nextRestAt_ = clock_ + std::lerp(RestDelayMin, RestDelayMax, Random());
                unsigned count = 0;
                for (unsigned index = 0; index < particles_.size(); ++index) {
                    auto& p = particles_[index * 7 % particles_.size()];
                    if (p.readyAt != AfterCollection) continue;
                    p.relocate = true;
                    p.readyAt = clock_ + RefillDelay + count / RefillGroupSize * RefillGroupGap +
                        count % RefillGroupSize * RefillItemGap;
                    ++count;
                }
            }
            return;
        }
        const float move = Clamp(dt * 4.f);
        for (unsigned i = 0; i < particles_.size(); ++i) {
            const auto& spawn = Debris[i];
            auto& p = particles_[i];
            if (p.hidden) {
                if (clock_ < p.readyAt) continue;
                if (p.relocate) Relocate(p);
                p.relocate = false;
                p.where = p.spawn;
                p.scale = spawn.scale;
                p.hidden = false;
                p.fadeFrom = clock_;
            }
            if (FindPickup(i)) continue;
            p.where.x = std::lerp(p.where.x, p.spawn.x + std::sin(clock_ * .93f + i * 1.9f) * 7.f, move);
            p.where.y = std::lerp(p.where.y, p.spawn.y + std::sin(clock_ * 1.46f + i * 1.9f) * 3.f, move);
            if (p.fadeFrom >= 0.f) {
                p.alpha = Smooth((clock_ - p.fadeFrom) / RefillFade);
                if (p.alpha == 1.f) p.fadeFrom = -1.f;
            }
        }
    }

    const Pickup* FindPickup(unsigned index) const {
        for (unsigned i = 0; i < batchCount_; ++i) if (batch_[i].index == index) return &batch_[i];
        return nullptr;
    }

    float Random() {
        random_ ^= random_ << 13;
        random_ ^= random_ >> 17;
        random_ ^= random_ << 5;
        return static_cast<float>(random_ & 0xffffu) / 65536.f;
    }

    void Relocate(Particle& item) {
        const float left = westLimit_ + 25.f, right = eastLimit_ - 25.f;
        const float separation = std::min(170.f, (right - left) * .27f);
        float best = item.spawn.x < (left + right) * .5f ? right : left;
        float score = -100.f;
        for (unsigned i = 0; i < 24; ++i) {
            const float x = std::lerp(left, right, Random());
            if (std::abs(x - item.spawn.x) < separation || std::abs(x - home_.x) < std::min(115.f, separation)) continue;
            const auto crowd = std::ranges::count_if(particles_, [&](const Particle& other) {
                return &other != &item && !other.hidden && std::abs(other.where.x - x) < 120.f;
            });
            const float candidate = Random() - static_cast<float>(crowd);
            if (candidate > score) { score = candidate; best = x; }
        }
        item.spawn = {best, 19.f + Random() * 33.f};
    }

    void UpdateBatch(float dt) {
        if (!batchCount_) return;
        bool done = true;
        for (unsigned i = 0; i < batchCount_; ++i) {
            auto& pickup = batch_[i];
            auto& particle = particles_[pickup.index];
            if (particle.hidden) continue;
            pickup.elapsed += dt;
            if (pickup.elapsed < 0.f) { done = false; continue; }
            const float t = Clamp(pickup.elapsed / PickupDuration);
            const float progress = Smooth(t);
            particle.where.x = std::lerp(pickup.from.x, home_.x + facing_ * PatrolMouthX, progress);
            particle.where.y = std::lerp(pickup.from.y, home_.y + PatrolMouthY, progress) + std::sin(t * Pi) * 4.f;
            particle.scale = pickup.scale * (1.f - .94f * progress);
            particle.alpha = 1.f - Smooth((t - .74f) / .26f);
            if (t >= 1.f) {
                particle.hidden = true;
                particle.readyAt = clock_ + PickupRespawn;
                particle.relocate = true;
            } else done = false;
        }
        if (done) {
            batchCount_ = 0;
            routeReadyAt_ = clock_ + .2f;
        }
    }

    bool IsPart(unsigned index) const {
        const auto& item = particles_[index];
        return !item.hidden && item.alpha > .55f && Debris[index].effect != DustCell;
    }

    bool Ahead(float x, int facing, unsigned index) const {
        const float distance = (particles_[index].where.x - x) * facing - PatrolMouthX;
        return IsPart(index) && distance >= -1.f && distance <= SuctionRange;
    }

    std::optional<Route> PickRoute() const {
        std::optional<Route> best;
        for (unsigned index = 0; index < particles_.size(); ++index) {
            const float target = particles_[index].where.x;
            if (!IsPart(index) || target < appLeft_ || target > eastLimit_ + PatrolMouthX) continue;
            for (const int direction : {-1, 1}) {
                const float x = std::clamp(target - direction * (PatrolMouthX + SweepLead), westLimit_, eastLimit_);
                unsigned count = 0;
                for (unsigned other = 0; other < particles_.size(); ++other) count += Ahead(x, direction, other);
                if (!count) continue;
                const float score = count * 3.f - std::abs(x - home_.x) / 210.f
                    + (target <= appRight_ ? 1.7f : 0.f) - (direction != facing_ ? .5f : 0.f)
                    - ((x - home_.x) * direction < -1.f ? 1.2f : 0.f);
                if (!best || score > best->score) best = Route{x, direction, score};
            }
        }
        return best;
    }

    void BeginBatch() {
        std::array<unsigned, std::size(Debris)> order{};
        for (unsigned i = 0; i < particles_.size(); ++i) if (Ahead(home_.x, facing_, i)) order[batchCount_++] = i;
        std::stable_sort(order.begin(), order.begin() + batchCount_, [&](unsigned a, unsigned b) {
            return (particles_[a].where.x - particles_[b].where.x) * facing_ < 0.f;
        });
        for (unsigned i = 0; i < batchCount_; ++i) {
            const auto& item = particles_[order[i]];
            batch_[i] = {order[i], item.where, item.scale, -static_cast<float>(i) * PickupStagger};
        }
        sweep_.reset();
        if (!batchCount_) routeReadyAt_ = clock_ + .2f;
    }

    void UpdateAppRange() {
        if (!icons_ || clock_ < rangeReadAt_) return;
        rangeReadAt_ = clock_ + 1.f;
        const auto range = icons_->AppRange();
        if (range.right <= range.left) { appRangeKnown_ = false; return; }
        appRangeKnown_ = true;
        appLeft_ = range.left / xUnit_;
        appRight_ = range.right / xUnit_;
        westLimit_ = std::min(appLeft_ + 45.f, field_.bay + 50.f);
        eastLimit_ = std::max(westLimit_ + 100.f, field_.clearRight - 155.f);
    }

    void SetAction(Action next, float time = 0.f) { action_ = next; actionTime_ = time; }

    void SetPhase(Phase next) { phase_ = next; age_ = 0.f; }

    bool AdvanceAction(float dt) {
        actionTime_ += dt;
        const float end = Length(action_);
        if (actionTime_ < end) return false;
        if (Timing(action_).loop) actionTime_ = std::fmod(actionTime_, end);
        return true;
    }

    void StartSettling(bool aligned) {
        if (action_ == Action::Start) {
            const auto& clip = Timing(Action::Settle);
            const auto frame = clip.frames - 1 - PoseFrame(Action::Start, actionTime_);
            SetAction(Action::Settle, static_cast<float>(frame) / clip.fps);
        } else if (action_ == Action::Cruise && aligned) {
            SetAction(Action::Settle);
        }
    }

    float ForwardDistance(float targetSpeed, float dt) {
        const float previous = speed_;
        const float response = targetSpeed > previous ? AccelerationResponse : DecelerationResponse;
        speed_ = std::lerp(previous, targetSpeed, 1.f - std::exp(-dt / response));
        return (previous + speed_) * .5f * dt;
    }

    void Glide(float targetSpeed, float dt) {
        const float next = home_.x + facing_ * ForwardDistance(targetSpeed, dt);
        home_.x = std::clamp(next, westLimit_, eastLimit_);
        if (home_.x != next || (targetSpeed == 0.f && speed_ < .5f)) speed_ = 0.f;
    }

    void BeginCollectionPose(Action next) {
        SetAction(next);
        collection_.poseStart = age_;
        float poseEnd = age_ + Length(next);
        if (next == Action::CollectionCruise) {
            const float naturalRelax = age_ + CollectionRelaxFrame / Timing(next).fps;
            collection_.relaxAt = std::max(naturalRelax, collection_.pull + CollectionArrivalHold);
            poseEnd += collection_.relaxAt - naturalRelax;
        }
        collection_.end = std::max(collection_.end, poseEnd);
    }

    void UpdateCollectionActor(float dt) {
        const float t = Clamp(age_ / collection_.pull);
        home_.x = std::lerp(collection_.x, collection_.midpoint, Smooth(t)) +
            collection_.velocity * collection_.pull * t * (1.f - t) * (1.f - t);
        if (IsCollectionAction(action_)) {
            const auto& clip = Timing(action_);
            const float elapsed = age_ - collection_.poseStart;
            if (action_ == Action::CollectionCruise) {
                // Stretch the surprised part only. Let the calm tail play at its original rate after arrival.
                const float surpriseAt = collection_.poseStart + CollectionSurpriseFrame / clip.fps;
                float frame = elapsed * clip.fps;
                if (age_ >= surpriseAt) {
                    const float progress = Clamp((age_ - surpriseAt) / (collection_.relaxAt - surpriseAt));
                    frame = std::lerp(CollectionSurpriseFrame, CollectionRelaxFrame, progress) +
                        std::max(0.f, age_ - collection_.relaxAt) * clip.fps;
                }
                actionTime_ = std::min(frame, clip.frames - .5f) / clip.fps;
            } else {
                actionTime_ = Clamp(elapsed / (collection_.end - collection_.poseStart)) *
                    (clip.frames - .5f) / clip.fps;
            }
            return;
        }
        // The pull starts immediately. Finish the visible gesture at a shared pose before playing the reaction.
        if (collection_.rewind) {
            actionTime_ = std::max(0.f, actionTime_ - dt);
            if (actionTime_ == 0.f) {
                const bool powered = action_ == Action::Cruise || action_ == Action::Brake;
                BeginCollectionPose(powered ? Action::CollectionCruise : Action::CollectionHover);
            }
            return;
        }
        const bool complete = AdvanceAction(dt);
        switch (action_) {
        case Action::Idle:
            if (complete || PoseFrame(action_, actionTime_) == 0) BeginCollectionPose(Action::CollectionHover);
            break;
        case Action::Cruise:
            if (complete || PoseFrame(action_, actionTime_) == 0) BeginCollectionPose(Action::CollectionCruise);
            break;
        case Action::Turn:
            if (complete) {
                facing_ = -facing_;
                BeginCollectionPose(Action::CollectionCruise);
            }
            break;
        case Action::Start:
            if (complete) BeginCollectionPose(Action::CollectionCruise);
            break;
        case Action::Settle:
        case Action::Recover:
            if (complete) BeginCollectionPose(Action::CollectionHover);
            break;
        case Action::Swallow:
            if (complete) SetAction(Action::Recoil);
            break;
        case Action::Recoil:
            if (complete) SetAction(Action::Recover);
            break;
        default: break;
        }
    }

    bool Rest(float dt, bool aligned) {
        if (restRemaining_ == 0.f && clock_ >= nextRestAt_ && (!sweep_ || clock_ >= nextRestAt_ + RestRouteGrace)) {
            sweep_.reset();
            const bool inAppStrip = home_.x >= appLeft_ && home_.x <= appRight_;
            restRemaining_ = std::lerp(RestMin, inAppStrip ? RestAppMax : RestMax, Random());
        }
        if (restRemaining_ == 0.f) return false;
        StartSettling(aligned);
        Glide(0.f, dt);
        if (action_ == Action::Idle && speed_ == 0.f) {
            restRemaining_ = std::max(0.f, restRemaining_ - dt);
            if (restRemaining_ == 0.f) nextRestAt_ = clock_ + std::lerp(RestDelayMin, RestDelayMax, Random());
        }
        return true;
    }

    void UpdateActor(float dt) {
        if (mode_ == Mode::Collect) {
            UpdateCollectionActor(dt);
            return;
        }
        const bool complete = AdvanceAction(dt);
        UpdateAppRange();
        if (action_ == Action::Turn) {
            if (complete) {
                facing_ = -facing_;
                SetAction(Action::Cruise);
            }
            return;
        }
        if (mode_ == Mode::Fault) {
            UpdateFault(dt, complete);
            return;
        }
        if (mode_ != Mode::Idle) return;
        if (action_ == Action::Settle) {
            Glide(0.f, dt);
            if (complete) SetAction(Action::Idle);
            return;
        }
        if (action_ == Action::Start && complete) SetAction(Action::Cruise);
        const bool aligned = complete || PoseFrame(action_, actionTime_) == 0;
        if (waitingIcon_) {
            Glide(0.f, dt);
            const auto state = icons_ ? icons_->IconState() : TaskbarIconState::Unavailable;
            if (state == TaskbarIconState::Ready && aligned) {
                waitingIcon_ = false;
                nextMisfireAt_ = clock_ + MisfireCooldown;
                mode_ = Mode::Fault;
                sweep_.reset();
                SetAction(Action::Brake);
                SetPhase(Phase::Flight);
            } else if (state == TaskbarIconState::Unavailable || clock_ >= iconDeadline_) {
                waitingIcon_ = false;
                if (icons_) icons_->ReleaseIcon();
                BeginBatch();
            }
            return;
        }
        if (batchCount_) {
            Glide(SweepSpeed, dt);
            return;
        }
        if (Rest(dt, aligned)) return;
        if (!sweep_ && clock_ >= routeReadyAt_) {
            sweep_ = PickRoute();
            if (!sweep_) routeReadyAt_ = clock_ + .9f;
        }
        if (!sweep_) {
            StartSettling(aligned);
            Glide(0.f, dt);
            return;
        }
        const float delta = sweep_->x - home_.x;
        const float distance = std::abs(delta);
        const int direction = distance <= .35f ? sweep_->facing : (delta < 0.f ? -1 : 1);
        if (action_ == Action::Idle) {
            Glide(0.f, dt);
            if (aligned) SetAction(Action::Start);
            return;
        }
        if (facing_ != direction) {
            Glide(0.f, dt);
            if (speed_ == 0.f && action_ == Action::Cruise && aligned) SetAction(Action::Turn);
            return;
        }
        const float targetSpeed = std::min(TravelSpeed, std::sqrt(2.f * ApproachDeceleration * distance));
        const float advance = std::min(distance, ForwardDistance(targetSpeed, dt));
        const bool arrived = distance - advance <= .35f;
        if (arrived) home_.x = sweep_->x;
        else home_.x += direction * advance;
        if (arrived && action_ == Action::Cruise && facing_ == sweep_->facing) {
            const float mouth = home_.x + facing_ * PatrolMouthX;
            const bool inApps = appRangeKnown_ && mouth >= appLeft_ - 28.f && mouth <= appRight_ + 28.f;
            const bool cleaning = [&] {
                for (unsigned i = 0; i < particles_.size(); ++i) if (Ahead(home_.x, facing_, i)) return true;
                return false;
            }();
            if (cleaning && inApps && icons_ && clock_ >= nextMisfireAt_ && Random() < MisfireChance) {
                waitingIcon_ = icons_->PrepareIcon(mouth * xUnit_, facing_);
                iconDeadline_ = clock_ + 1.5f;
            }
            if (!waitingIcon_) BeginBatch();
        }
    }

    void UpdateFault(float dt, bool complete) {
        switch (phase_) {
        case Phase::Flight:
            Glide(0.f, dt);
            if (complete) { SetAction(Action::Swallow); SetPhase(Phase::Swallow); }
            break;
        case Phase::Swallow:
            if (complete) { SetAction(Action::Recoil); SetPhase(Phase::Recoil); }
            break;
        case Phase::Recoil:
            if (complete) { SetAction(Action::Recover); SetPhase(Phase::Recover); }
            break;
        case Phase::Recover:
            if (complete) {
                if (icons_) icons_->ReleaseIcon();
                mode_ = Mode::Idle;
                routeReadyAt_ = clock_ + .25f;
                speed_ = 0.f;
                SetAction(Action::Idle);
            }
            break;
        }
    }

    void Emit(SceneFrame& frame, unsigned texture, Region region, float x, float y,
              float scale = 1.f, float alpha = 1.f, bool flip = false, float angle = 0.f) const {
        if (alpha < 0.f || frame.count >= frame.sprites.size()) return;
        frame.sprites[frame.count++] = {texture, region.x, region.y, region.w, region.h, flip ? 1u : 0u,
            std::round(x) * xUnit_, std::round(y) * Unit, region.w * scale * xUnit_, region.h * scale * Unit, alpha, angle};
    }

    void RenderPose(SceneFrame& frame) const {
        const auto& clip = Timing(action_);
        const unsigned index = PoseFrame(action_, actionTime_);
        const bool flip = facing_ != clip.facing;
        auto cell = ActorCell(action_, index);
        const int top = static_cast<int>(std::lround(home_.y)) + ActorCropTop - PivotY;
        const unsigned cropTop = static_cast<unsigned>(std::max(0, 8 - top));
        const unsigned cropBottom = static_cast<unsigned>(std::max(0, top + ActorHeight - 67));
        cell.y += cropTop;
        cell.h -= cropTop + cropBottom;
        Emit(frame, ActorTexture, cell, home_.x - PivotX, static_cast<float>(top) + cropTop, 1.f, 1.f, flip);
        if (action_ == Action::Recoil && index >= BlastStart) {
            const unsigned effect = index - BlastStart;
            if (effect < Timing(Action::Blast).frames) {
                const auto point = BlastAnchors[index];
                const float delta = static_cast<float>(point.x - PivotX);
                const float left = home_.x + (flip ? -delta + BlastOrigin.x - ActorWidth : delta - BlastOrigin.x);
                Emit(frame, ActorTexture, ActorCell(Action::Blast, effect), left,
                    home_.y + point.y - PivotY + ActorCropTop - BlastOrigin.y, 1.f, 1.f, flip);
            }
        }
    }

    void Render(SceneFrame& frame) const {
        for (unsigned i = 0; i < StarGroups; ++i) {
            const float phase = std::floor(clock_ * 12.f) / 12.f * (2.f * Pi / 2.7f) + i * .39f;
            frame.sprites[frame.count++] = {StarsTexture, 0, i * StarHeight, StarWidth, StarHeight, 0, 0, StarTop * Unit,
                                          frame.width, StarHeight * Unit, .14f + .55f * (.5f - .5f * std::cos(phase))};
        }
        const float breath = .10f * std::sin(clock_ * (2.f * Pi / 3.f));
        Emit(frame, EffectsTexture, Effects[0], static_cast<float>(field_.bay), 0.f, 1.f, std::lerp(.84f + breath, 1.f, glow_));
        Emit(frame, EffectsTexture, Effects[1], static_cast<float>(field_.bay), 0.f, 1.f, std::lerp(.84f - breath, 1.f, glow_));
        // Keep the robot's native visual in the same slot while the gates turn on and off.
        Emit(frame, EffectsTexture, Effects[2], static_cast<float>(field_.bay + GlowOrigin.x),
            static_cast<float>(GlowOrigin.y), 1.f, glow_ > .012f ? glow_ : 0.f);

        const float actorX = home_.x;
        RenderPose(frame);
        RenderSuction(frame, actorX);
        if (mode_ == Mode::Reward && age_ < .86f) {
            const auto heart = Effects[age_ < .14f ? 3 : age_ < .64f ? 4 : 5];
            Emit(frame, EffectsTexture, heart, actorX + 9.f - heart.w * HeartScale * .5f,
                home_.y - 15.f - heart.h * HeartScale * .5f - 7.f * Clamp(age_ / .86f),
                HeartScale, 1.f - Smooth((age_ - .67f) / .19f));
        }
        const auto backgroundCount = frame.count;
        for (unsigned i = 0; i < particles_.size(); ++i) {
            const auto& particle = particles_[i];
            if (particle.hidden) continue;
            const auto art = DebrisCells[Debris[i].effect];
            const auto pickup = FindPickup(i);
            const float tilt = pickup && pickup->elapsed >= 0.f
                ? Clamp(pickup->elapsed / PickupDuration) * Pi * 3.f
                : Debris[i].effect == DustCell ? 0.f : .14f * std::sin(clock_ * 1.4f + i * 1.9f);
            Emit(frame, DebrisTexture, art, particle.where.x - art.w * particle.scale * .5f,
                particle.where.y - art.h * particle.scale * .5f, particle.scale, particle.alpha, false, tilt);
        }
        if (mode_ == Mode::Fault) {
            if (phase_ == Phase::Flight) {
                const auto mouth = IconMouthOffsets[PoseFrame(Action::Brake, actionTime_)];
                frame.icon = {TaskbarIconPhase::Flight, Smooth(age_ / Length(Action::Brake)),
                    (home_.x + facing_ * mouth.x) * xUnit_, (home_.y + mouth.y) * Unit};
            }
            else if (phase_ == Phase::Swallow || phase_ == Phase::Recoil)
                frame.icon.phase = TaskbarIconPhase::Hidden;
            else if (phase_ == Phase::Recover)
                frame.icon = {TaskbarIconPhase::Restore, Smooth(age_ / .45f)};
        }
        frame.foregroundCount = frame.count - backgroundCount;
    }

    void RenderSuction(SceneFrame& frame, float actorX) const {
        if (mode_ != Mode::Idle || action_ == Action::Turn) return;
        const float cycle = std::fmod(clock_, 2.45f);
        if (cycle >= .62f) return;
        for (unsigned i = 0; i < 4; ++i) {
            const float t = (cycle - i * .085f) / .41f;
            if (t < 0.f || t >= 1.f) continue;
            Emit(frame, EffectsTexture, Effects[6 + i % 2],
                actorX + facing_ * (PatrolMouthX + 20.f * (1.f - t)),
                home_.y + PatrolMouthY + (i - 1.5f) * 3.f * (1.f - t) + std::sin(t * 4.f),
                1.f, std::sin(t * Pi));
        }
    }

    std::shared_ptr<const StationArt> art_;
    std::array<Particle, std::size(Debris)> particles_{};
    std::array<Pickup, std::size(Debris)> batch_{};
    unsigned batchCount_{};
    std::optional<Route> sweep_;
    TaskbarIconAccess* icons_{};
    std::uint32_t random_{0x22f1a83bu};
    float appLeft_{}, appRight_{}, westLimit_{}, eastLimit_{};
    float routeReadyAt_{}, rangeReadAt_{}, nextMisfireAt_{}, iconDeadline_{};
    bool appRangeKnown_{}, waitingIcon_{};
    float nextRestAt_{}, restRemaining_{};
    Collection collection_{};
    Placement field_{};
    Position home_{HomeX, HomeY};
    float xUnit_{Unit}, clock_{}, age_{}, actionTime_{}, glow_{}, speed_{};
    int facing_{1}, gravity_{1};
    Mode mode_{Mode::Idle};
    Phase phase_{Phase::Flight};
    Action action_{Action::Idle};
};

}

std::unique_ptr<Scene> MakeZeroGravityJanitor() { return std::make_unique<JanitorScene>(); }

}
