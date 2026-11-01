#pragma once
// Saves and persisted options (docs/formats/SAVEGAME.md).
//   options:  <dataDir>/options.sav — byte-identical to the original user\options.sav format (57-byte block).
//   games:    <dataDir>/saves/game%04d.f99s — native versioned chunk container, 100 slots like the exe.
// dataDir = $XDG_DATA_HOME/fifa99-native (fallback ~/.local/share/fifa99-native). Original files are only read.
#include "f99/gameplay/options.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace f99::gameplay {

struct Game;

inline constexpr int kSaveSlots = 100;  // game%04.4d.sav slots of LOADGAME/SAVEGAME
inline constexpr std::uint32_t kSaveVersion = 1;

std::filesystem::path dataDir();
std::filesystem::path savesDir();
std::filesystem::path slotPath(int slot);

void writeSave(const std::filesystem::path& p, const Game& g, std::string_view name);
void readSave(const std::filesystem::path& p, Game& g); // throws std::runtime_error; g untouched on failure

struct SaveInfo {
    int slot = 0;
    std::string name;
    std::uint8_t mode = 0;
};
std::vector<SaveInfo> listSaves(); // occupied slots in slot order

void saveOptions(const OptionsBlock& b, const std::filesystem::path& p = dataDir() / "options.sav");
std::optional<OptionsBlock> loadOptions(const std::filesystem::path& p = dataDir() / "options.sav");
// Import of an original user\options.sav (Options_load 0x43B0E8 semantics); the original is not modified.
OptionsBlock importOriginalOptions(const std::filesystem::path& originalOptionsSav);

} // namespace f99::gameplay
