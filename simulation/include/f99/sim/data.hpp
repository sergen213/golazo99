#pragma once
// Read-only match inputs loaded from the user's game files by the caller (never hashed, never
// mutated by the simulation). Subsystem owners append the loaded tables they need.
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

#include "f99/formats/fcdb.hpp"
#include "f99/formats/gen4tbls.hpp"
#include "f99/sim/aiscript.hpp"
#include "f99/sim/anim.hpp"

namespace f99::sim {

// One side's team sheet as the front end hands it to the match: the FCDB team record and its
// squad in roster order (the first 11 start). Team_buildMatchPlayerAttrs 0x478B08 turns these
// into the 0x44-byte match attribute records.
struct TeamSheet {
    formats::FcdbTeam team;
    std::vector<formats::FcdbPlayer> squad;
    // Front-end tactics block (FUN_0052168C output, TeamState::blk layout; 0x52D530 copies it to team+0x0C).
    // Byte +2 == 0: slot tags and taker words still hold DB player ids (converted by 0x49E970 at kick-off).
    // Absent: Team_buildTacticsBlock builds the FE default block.
    std::optional<std::array<std::uint8_t, 0x178>> tactics;
};

struct MatchData {
    TeamSheet sheets[2];
    formats::Gen4Tables formations; // GEN4TBLS.T (Formation_loadTables 0x4CE374)
    // --- SpAnim: AISEQS.TBI sequences + MOAI.VIV clips (loadMatchAnimData, anim.hpp) ---
    AnimData anim;
    // --- AISCRIPT.VIV cut-scene scripts (loadScriptData, aiscript.hpp; loaded by loadMatchAnimData) ---
    ScriptData script;
    std::optional<Vec3> stadiumEntry; // absent for a bare simulation without the stadium loader
};

formats::FcdbDatabase loadFcdb(const std::filesystem::path& gameDir); // DATA/CMN/FE/FCDB.DBI
// Sheet for db.teams[teamIndex], squad in roster order.
TeamSheet makeTeamSheet(const formats::FcdbDatabase& db, std::size_t teamIndex);
// Reads <gameDir>/DATA/CMN/AI/GEN4TBLS.T (case-insensitive lookup) into d.formations; false on failure.
bool loadFormationTables(MatchData& d, const std::filesystem::path& gameDir);

} // namespace f99::sim
