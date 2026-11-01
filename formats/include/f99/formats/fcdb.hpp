#pragma once
// FIFA 99 team/player database: FCDB*.DBI ("FCDB" records, "STR0"/"STR1" name tables) and
// FC<lang>.BIN ("FCLG" UI string table). See docs/formats/FCDB.md for evidence and confidence.
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace f99::formats {

// The 17 player attribute nibbles (0..15) in record order. Names come from the EXE's
// {index, long string id, short string id} table (file offset 0x184640 in the rip FIFA99.EXE);
// slots 2, 3, 8, 9, 15, 16 are not in that table and stay unnamed (see FCDB.md).
inline constexpr std::array<std::string_view, 17> kFcdbAttributeNames = {
    "acceleration", "agility", "hidden2", "hidden3", "ballControl", "creativity", "fitness", "headingAccuracy",
    "hidden8", "hidden9", "shotPower", "shotAccuracy", "speed", "tackling", "aggression", "hidden15", "hidden16"};

struct FcdbLeague {
    std::uint16_t id = 0;     // bits 0..11
    std::uint16_t field12 = 0; // bits 12..23, meaning unknown
    bool flag24 = false, flag25 = false;
    std::vector<std::uint16_t> teamIds;
};

struct FcdbTeam {
    std::uint16_t id = 0;         // t0 bits 0..10
    std::uint32_t budget = 0;     // t0 bits 11..27, transfer bankroll (0 for national teams)
    bool isClub = false;          // t4 bit 30
    std::uint8_t nationality = 0; // t5 bits 20..27: nationality code of a national team (0 for clubs)
    std::uint16_t rivalTeamId = 0; // t6 bits 11..21 (Milan<->Inter, Celtic<->Rangers, ...)
    std::vector<std::uint16_t> roster; // player ids (t5 bits 15..19 = count, u16 list at byte 28)
    std::array<std::uint32_t, 20> raw{};
};

struct FcdbPlayer {
    std::uint16_t id = 0;          // w0 bits 0..13 (ascending)
    std::uint16_t nationality = 0; // w0 bits 14..24
    std::uint8_t overall = 0;      // w0 bits 25..31
    std::uint16_t value = 0;       // w1 bits 0..15 (hypothesis: market value)
    std::uint8_t position = 0;     // w4 bits 15..19 (0 = goalkeeper)
    std::uint8_t position2 = 0;    // w4 bits 10..14 (alternative position, selected by the team's club flag)
    std::uint8_t shirtNumber = 0;  // w4 bits 4..9
    std::array<std::uint8_t, 17> attributes{}; // see kFcdbAttributeNames
    std::array<std::uint32_t, 5> raw{};
};

struct FcdbDatabase {
    std::vector<FcdbLeague> leagues;
    std::vector<FcdbTeam> teams;
    std::vector<FcdbPlayer> players;
    static FcdbDatabase parse(std::span<const std::uint8_t> data); // FCDB.DBI; throws FormatError
};

struct FcdbTeamName {
    std::string abbreviation, shortName, fullName;
};

// STR0 (FCDB_<lang>.DBI: league + team names) or STR1 (FCDBP<lang>.DBI: player names).
// Entries are in the same order as the corresponding FCDB tables.
struct FcdbNames {
    std::string magic; // "STR0" / "STR1"
    std::vector<std::string> leagues;
    std::vector<FcdbTeamName> teams;
    std::vector<std::string> players;
    static FcdbNames parse(std::span<const std::uint8_t> data); // throws FormatError
};

// FC<lang>.BIN: NUL-separated cp1252 strings; string id = index (id 0 is the "FCLG" magic itself).
struct FclgStrings {
    std::vector<std::string> strings;
    static FclgStrings parse(std::span<const std::uint8_t> data); // throws FormatError
};

// Recognises FCDB / STR0 / STR1 DBI files (all start with a 4-char magic and version 501).
[[nodiscard]] bool isDbi(std::span<const std::uint8_t> data);

// cp1252 -> UTF-8 (for JSON/CSV export of database and UI strings).
std::string cp1252ToUtf8(std::string_view s);

} // namespace f99::formats
