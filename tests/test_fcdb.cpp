#include "check.hpp"
#include "f99/file.hpp"
#include "f99/formats/fcdb.hpp"
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace f99::formats;
using Bytes = std::vector<std::uint8_t>;

static void le32(Bytes& b, std::uint32_t v) { for (int s = 0; s < 32; s += 8) b.push_back(std::uint8_t(v >> s)); }
static void put32(Bytes& b, std::size_t at, std::uint32_t v) { std::memcpy(&b[at], &v, 4); }

static void synthetic() {
    // FCDB: 1 league (id 7, 1 team), 1 team (id 5, budget 1234, club, roster [42]), 1 player (id 42).
    Bytes b = {'F', 'C', 'D', 'B'};
    le32(b, 501); le32(b, 0); le32(b, 0); le32(b, 0);
    put32(b, 8, std::uint32_t(b.size()));
    le32(b, 1); le32(b, 0); le32(b, 12);           // league table, offset to record
    le32(b, 7u | 1u << 26); b.push_back(5); b.push_back(0);
    put32(b, 12, std::uint32_t(b.size()));
    le32(b, 1); le32(b, 80);
    std::size_t team = b.size();
    b.resize(team + 80);
    put32(b, team, 5u | 1234u << 11);
    put32(b, team + 16, 1u << 30);
    put32(b, team + 20, 1u << 15);
    b[team + 28] = 42;
    put32(b, 16, std::uint32_t(b.size()));
    le32(b, 1); le32(b, 20);
    le32(b, 42u | 13u << 14 | 96u << 25); le32(b, 777); le32(b, 0x76543210); le32(b, 0xFEDCBA98); le32(b, 0xC | 3u << 4 | 5u << 15);
    auto db = FcdbDatabase::parse(b);
    CHECK(db.leagues.size() == 1 && db.leagues[0].id == 7 && db.leagues[0].teamIds == std::vector<std::uint16_t>{5});
    CHECK(db.teams[0].id == 5 && db.teams[0].budget == 1234 && db.teams[0].isClub && db.teams[0].roster == std::vector<std::uint16_t>{42});
    const auto& p = db.players[0];
    CHECK(p.id == 42 && p.nationality == 13 && p.overall == 96 && p.value == 777 && p.shirtNumber == 3 && p.position == 5);
    CHECK(p.attributes[0] == 0 && p.attributes[1] == 2 && p.attributes[14] == 1 && p.attributes[13] == 0xC && p.attributes[12] == 0xF);
    Bytes bad = b; put32(bad, 4, 500);
    CHECK_THROWS(FcdbDatabase::parse(bad));
    Bytes trunc(b.begin(), b.end() - 4);
    CHECK_THROWS(FcdbDatabase::parse(trunc));

    // STR0: one league name, one team entry with fixed abbreviation/short fields.
    Bytes s = {'S', 'T', 'R', '0'};
    le32(s, 501); le32(s, 20); le32(s, 0); le32(s, 0);
    le32(s, 1); le32(s, 0); le32(s, 12); for (char c : std::string("LIGA")) s.push_back(std::uint8_t(c)); s.push_back(0);
    put32(s, 12, std::uint32_t(s.size()));
    le32(s, 1); le32(s, 0); le32(s, 12);
    const char t[] = "Abc\0\0\0Abcdef\0\0\0\0\0Abcdef Town";
    s.insert(s.end(), t, t + sizeof t);
    auto n = FcdbNames::parse(s);
    CHECK(n.leagues == std::vector<std::string>{"LIGA"} && n.teams.size() == 1);
    CHECK(n.teams[0].abbreviation == "Abc" && n.teams[0].shortName == "Abcdef" && n.teams[0].fullName == "Abcdef Town");

    const char l[] = "FCLG\0V1.7\0one\0\0two\0\0\0\0";
    auto fl = FclgStrings::parse(std::span(reinterpret_cast<const std::uint8_t*>(l), sizeof l - 1));
    CHECK(fl.strings == (std::vector<std::string>{"FCLG", "V1.7", "one", "", "two"}));
    CHECK(cp1252ToUtf8("\xD6l\x80") == "\xC3\x96l\xE2\x82\xAC");
}

static void original() {
    auto root = gameDirOrSkip();
    auto fe = [&](const char* n) { return f99::readFile(f99::findCaseInsensitive(root, std::string("DATA/CMN/FE/") + n)); };
    auto db = FcdbDatabase::parse(fe("FCDB.DBI"));
    auto names = FcdbNames::parse(fe("FCDB_ENG.DBI"));
    auto players = FcdbNames::parse(fe("FCDBPENG.DBI"));
    CHECK(db.leagues.size() == 53 && db.teams.size() == 288 && db.players.size() == 5741);
    CHECK(names.leagues.size() == db.leagues.size() && names.teams.size() == db.teams.size() && players.players.size() == db.players.size());
    // Manual: 12 selectable national leagues + the 20-club European Dream League.
    CHECK(names.leagues[0] == "ENGLAND" && names.leagues[13] == "EUROPEAN DREAM LEAGUE" && db.leagues[13].teamIds.size() == 20);
    std::map<std::uint16_t, std::size_t> idx;
    for (std::size_t i = 0; i < db.players.size(); ++i) idx[db.players[i].id] = i;
    // AC Milan 1998/99: Maldini wears 3, Weah 14, Bierhoff 20; the rival field points at Inter Milan.
    std::size_t milan = 0, inter = 0;
    for (std::size_t i = 0; i < names.teams.size(); ++i) {
        if (names.teams[i].fullName == "AC Milan") milan = i;
        if (names.teams[i].fullName == "Inter Milan") inter = i;
    }
    CHECK(milan && inter && db.teams[milan].rivalTeamId == db.teams[inter].id && db.teams[inter].rivalTeamId == db.teams[milan].id);
    std::map<std::string, std::uint8_t> shirts;
    for (auto id : db.teams[milan].roster) {
        CHECK(idx.contains(id));
        shirts[players.players[idx[id]]] = db.players[idx[id]].shirtNumber;
    }
    CHECK(shirts["Maldini"] == 3 && shirts["Weah"] == 14 && shirts["Bierhoff"] == 20);
    // Every language has the same string count; id 2261 is the "Speed" label used by the EXE's attribute table.
    auto eng = FclgStrings::parse(fe("FCENG.BIN"));
    CHECK(eng.strings.size() == 2628 && eng.strings[2261] == "Speed" && eng.strings[229] == "Accel");
    for (const char* l : {"FCGER.BIN", "FCFRE.BIN", "FCITA.BIN", "FCSPA.BIN", "FCDUT.BIN", "FCSWE.BIN", "FCBRP.BIN"})
        CHECK(FclgStrings::parse(fe(l)).strings.size() == eng.strings.size());
    auto ger = FcdbNames::parse(fe("FCDB_GER.DBI"));
    CHECK(ger.leagues[8] == "DEUTSCHLAND" && ger.teams.size() == names.teams.size());
}

int main() {
    synthetic();
    original();
    return 0;
}
