#pragma once

#include "rendering/scene.hpp"

#include <memory>
#include <string_view>

namespace dockadia {

struct UiText {
    const wchar_t* chinese;
    const wchar_t* english;
};

struct SceneEntry {
    std::wstring_view command;
    UiText label;
    std::unique_ptr<Scene> (*create)();
    unsigned commandId;
    bool glass{};
};

std::span<const SceneEntry> SceneCatalog();

}
