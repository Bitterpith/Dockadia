#pragma once

#include "rendering/scene.hpp"

#include <memory>
#include <string_view>

namespace dockadia {

struct SceneEntry {
    std::wstring_view command;
    const wchar_t* label;
    std::unique_ptr<Scene> (*create)();
    unsigned commandId;
    bool glass{};
};

std::span<const SceneEntry> SceneCatalog();

}
