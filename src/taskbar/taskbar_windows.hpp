#pragma once

#include <windows.h>

#include <string_view>

namespace dockadia {

inline constexpr auto PrimaryTaskbarWindow = L"Shell_TrayWnd";
inline constexpr auto SecondaryTaskbarWindow = L"Shell_SecondaryTrayWnd";

inline bool IsTaskbarWindow(HWND window) {
    wchar_t name[32]{};
    if (!GetClassNameW(window, name, ARRAYSIZE(name))) return false;
    const std::wstring_view type{name};
    return type == PrimaryTaskbarWindow || type == SecondaryTaskbarWindow;
}

}
