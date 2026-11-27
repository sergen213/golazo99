#pragma once
// Non-GUI launcher helpers shared by the window, the self-test and the troubleshooting page.
#include "f99/config/settings.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace f99::launcher {

struct Paths {
    std::filesystem::path settings; // $XDG_CONFIG_HOME/fifa99-native/settings.ini
    std::filesystem::path game;     // $XDG_DATA_HOME/fifa99-native/game (ISO extraction target)
    std::filesystem::path saves;    // $XDG_DATA_HOME/fifa99-native/saves
    std::filesystem::path logs;     // $XDG_STATE_HOME/fifa99-native/logs
};
Paths paths();

struct GpuInfo {
    std::string name, type, apiVersion, driverName, driverInfo, driverVersion, uuid; // uuid: pipelineCacheUUID hex
    bool rayQuery = false; // VK_KHR_acceleration_structure + VK_KHR_ray_query (RT shadows / GI)
};
struct VulkanInfo {
    bool loader = false;         // vkCreateInstance succeeded
    std::string instanceVersion; // "1.4.363"
    std::string error;
    std::vector<GpuInfo> gpus;
};
VulkanInfo queryVulkan();
std::vector<std::string> openalDevices();
std::string sdlVersion(); // "3.4.18 (compiled against 3.4.18)"

// Locates the game executable: next to the launcher, then $PATH. Empty when not found.
std::filesystem::path findGame();

// Full multi-line report for "Copy diagnostics" and --self-test.
std::string diagnostics();

// Game command line: Play opens the front end (`--scene frontend`; network games are hosted or joined from the
// game's own Multiplayer lobby); `network` builds the Network page's direct match from the
// `[network]` section of settings.ini (mode = host|join, docs/NETWORK_PROTOCOL.md). The game itself
// ignores that section; it is the launcher's own, kept by f99_config as an unknown section.
std::string networkSetting(const config::Settings& s, std::string_view key, std::string_view fallback = {});
void setNetworkSetting(config::Settings& s, std::string_view key, std::string value);
std::vector<std::string> gameArguments(const config::Settings& s, bool network = false);

} // namespace f99::launcher
