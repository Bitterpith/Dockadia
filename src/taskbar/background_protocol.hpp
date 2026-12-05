#pragma once

#include <cstdint>
#include "../rendering/scene_frame.hpp"
#include "../rendering/taskbar_edge.hpp"

namespace dockadia {

inline constexpr CLSID BackgroundSiteId{0x17badcda, 0x2e91, 0x4cee, {0x9a, 0xc0, 0xe3, 0x29, 0xa3, 0x49, 0xd7, 0x03}};
inline constexpr auto BackgroundModule = L"DockadiaTaskbarScene20.dll";
inline constexpr auto BackgroundWindow = L"Dockadia.TaskbarBackground.20";
inline constexpr auto BackgroundEndpoint = L"Dockadia.BackgroundEndpoint.20";
inline constexpr auto PreviousEdgeEndpoint = L"Dockadia.BackgroundEndpoint.17";
inline constexpr auto HorizontalBackgroundEndpoint = L"Dockadia.BackgroundEndpoint.16";
inline constexpr auto PreviousBackgroundEndpoint = L"Dockadia.BackgroundEndpoint.15";
inline constexpr auto PreviewWindow = L"DockadiaPreview";
inline constexpr UINT BackgroundRestore = WM_APP + 1;
inline constexpr UINT BackgroundOwnerExited = WM_APP + 2;
inline constexpr UINT BackgroundHasImage = WM_APP + 3;
inline constexpr UINT BackgroundClearScene = WM_APP + 4;
inline constexpr UINT BackgroundAppRange = WM_APP + 5;
inline constexpr UINT BackgroundPrepareIcon = WM_APP + 6;
inline constexpr UINT BackgroundIconStatus = WM_APP + 7;
inline constexpr UINT BackgroundReleaseIcon = WM_APP + 8;
inline constexpr UINT BackgroundControlLayout = WM_APP + 10;
inline constexpr UINT BackgroundPresent = WM_APP + 11;
inline constexpr UINT BackgroundSurfaceLost = WM_APP + 12;
inline constexpr ULONG_PTR BackgroundSurfaceData = 0x44534231;
inline constexpr ULONG_PTR SceneTextureData = 0x44535438;
inline constexpr std::uint32_t MaxTextureBytes = 8 * 1024 * 1024;
inline constexpr std::uint32_t BackgroundMaxWidth = 16384;
inline constexpr std::uint32_t BackgroundMaxHeight = 512;
inline constexpr std::uint64_t BackgroundControlsReady = 1ull << 63;

// The shared surface dimensions are agreed at mount and never read from the live frame buffer.
struct SceneSurfaceInfo {
    std::uint64_t id;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t scene;
    TaskbarEdge edge; // Bottom encodes zero, the hidden-stroke setting on v15/v16.
};

struct SceneTextureHeader {
    std::uint32_t index, width, height, pixelated;
    std::uint32_t resource;
};

enum class BackgroundReply : LRESULT { Skipped, Applied, Detached };

}
