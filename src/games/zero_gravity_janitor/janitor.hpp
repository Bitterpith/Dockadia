#pragma once
#include <memory>
#include "rendering/scene.hpp"

namespace dockadia {
std::unique_ptr<Scene> MakeZeroGravityJanitor();
}
