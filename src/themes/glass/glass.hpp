#pragma once

#include "rendering/scene.hpp"

#include <memory>

namespace dockadia {

std::unique_ptr<Scene> MakeFrostedGlass();
std::unique_ptr<Scene> MakeLiquidGlass();

}
