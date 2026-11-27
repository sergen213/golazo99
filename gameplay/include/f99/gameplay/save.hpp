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
inline constexpr std::uint32_t kSaveVersion = 2; // 2: TMGT = 0x439B88 container of all four user tables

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

// user\xfer.db, tmmng.db, custom.db, cusplyr.db (strings 0x56BF64..): one RefPack(0x439B88 container) per table.
// 0x439DEC writes the tables in `mask` (team-management save); 0x439EA4 reads all four, a missing or malformed
// file leaves that table empty (0x4A6868). loadUserTables also re-derives Game::data rosters.
void saveUserTables(const Game& g, unsigned mask = 0xF, const std::filesystem::path& dir = dataDir() / "user");
void loadUserTables(Game& g, const std::filesystem::path& dir = dataDir() / "user");

// Original game%04d.sav (writer 0x43A3D8 / loader 0x43A744, docs/formats/SAVEGAME.md): 0xA0 header,
// RefPack(competition block 0x25EE0), RefPack(FCDB user-table blob with all four tables). Both throw
// std::runtime_error.
std::vector<std::uint8_t> exportOriginalSave(const Game& g);
void importOriginalSave(std::span<const std::uint8_t> data, Game& g); // g untouched on failure
// 0x43A64C: competition title shown in save lists (FCLG name of the type, or the custom setup name).
std::string competitionTitle(const Game& g);

} // namespace f99::gameplay
