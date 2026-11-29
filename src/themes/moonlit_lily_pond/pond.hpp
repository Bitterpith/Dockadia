#pragma once

#include "games/stray_cat/stray_cat.hpp"
#include "rendering/scene.hpp"

#include <memory>

namespace dockadia {

class PondArt {
public:
    bool Load();
    void Paint(std::span<std::uint32_t> pixels, const SceneLayout& layout) const;
    static CatLand Land(float width);

private:
    struct Art;
    std::shared_ptr<const Art> art_;
};

}
