// f99-dbexplorer: joins FCDB.DBI with the STR0/STR1 name tables of one language and
// prints / exports leagues, teams and players, plus a consistency validation.
//   f99-dbexplorer <FE-dir> [--lang ENG] [--leagues] [--teams] [--team <index|name>]
//                  [--json out.json] [--csv out-dir] [--validate]
#include "common/json.hpp"
#include "f99/file.hpp"
#include "f99/formats/fcdb.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace f99;
using namespace f99::formats;
using tools::jstr;

namespace {

struct Db {
    FcdbDatabase db;
    FcdbNames names;        // STR0 of the selected language
    FcdbNames playerNames;  // STR1 (only ENG and JAP exist; JAP is empty)
    std::map<std::uint16_t, std::size_t> playerIndex, teamIndex;

    std::string player(std::uint16_t id) const {
        auto it = playerIndex.find(id);
        return it != playerIndex.end() && it->second < playerNames.players.size() ? cp1252ToUtf8(playerNames.players[it->second]) : "?";
    }
    std::string team(std::uint16_t id) const {
        auto it = teamIndex.find(id);
        return it != teamIndex.end() && it->second < names.teams.size() ? cp1252ToUtf8(names.teams[it->second].fullName) : "?";
    }
};

std::vector<std::uint8_t> load(const fs::path& dir, const std::string& name) {
    auto p = findCaseInsensitive(dir, name);
    if (p.empty()) throw std::runtime_error("missing " + (dir / name).string());
    return readFile(p);
}

std::string csvField(const std::string& s) {
    if (s.find_first_of(",\"\n") == std::string::npos) return s;
    std::string o = "\"";
    for (char c : s) o += c == '"' ? std::string("\"\"") : std::string(1, c);
    return o + "\"";
}

int validate(const Db& d) {
    int problems = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        problems += !ok;
    };
    const auto& db = d.db;
    check(d.names.leagues.size() == db.leagues.size(), std::format("league names {} == league records {}", d.names.leagues.size(), db.leagues.size()));
    check(d.names.teams.size() == db.teams.size(), std::format("team names {} == team records {}", d.names.teams.size(), db.teams.size()));
    check(d.playerNames.players.size() == db.players.size(), std::format("player names {} == player records {}", d.playerNames.players.size(), db.players.size()));
    check(d.teamIndex.size() == db.teams.size(), "team ids unique");
    bool asc = std::ranges::adjacent_find(db.players, [](auto& a, auto& b) { return a.id >= b.id; }) == db.players.end();
    check(asc, "player ids strictly ascending (binary-searched by the game)");
    int badRoster = 0, rosterRefs = 0, clubOut = 0, natMismatch = 0;
    for (const auto& t : db.teams) {
        for (auto id : t.roster) { ++rosterRefs; badRoster += !d.playerIndex.contains(id); }
        if (t.isClub && (t.roster.size() < 16 || t.roster.size() > 25)) ++clubOut;
        if (!t.isClub)
            for (auto id : t.roster)
                if (auto it = d.playerIndex.find(id); it != d.playerIndex.end() && db.players[it->second].nationality != t.nationality) ++natMismatch;
    }
    check(badRoster == 0, std::format("{} roster references resolve to players ({} unresolved)", rosterRefs, badRoster));
    check(clubOut == 0, std::format("club rosters within the manual's 16..25 players ({} outside)", clubOut));
    check(natMismatch == 0, std::format("national-team players carry the team's nationality code ({} mismatches)", natMismatch));
    int badLeague = 0;
    for (const auto& l : db.leagues)
        for (auto id : l.teamIds) badLeague += !d.teamIndex.contains(id);
    check(badLeague == 0, std::format("league team references resolve ({} unresolved)", badLeague));
    int gk = 0;
    for (const auto& p : db.players) gk += p.position == 0;
    std::printf("info %zu leagues, %zu teams (%zu clubs), %zu players (%d goalkeepers)\n", db.leagues.size(), db.teams.size(),
                std::ranges::count_if(db.teams, [](auto& t) { return t.isClub; }), db.players.size(), gk);
    return problems;
}

std::string playerJson(const Db& d, const FcdbPlayer& p, std::size_t index) {
    std::string j = std::format("{{\"id\":{},\"name\":{},\"nationality\":{},\"overall\":{},\"value\":{},\"position\":{},\"position2\":{},\"shirt\":{},\"attributes\":{{",
                                p.id, jstr(index < d.playerNames.players.size() ? cp1252ToUtf8(d.playerNames.players[index]) : ""), p.nationality,
                                p.overall, p.value, p.position, p.position2, p.shirtNumber);
    for (std::size_t k = 0; k < p.attributes.size(); ++k) j += std::format("{}{}:{}", k ? "," : "", jstr(kFcdbAttributeNames[k]), p.attributes[k]);
    return j + "}}";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: f99-dbexplorer <FE-dir> [--lang ENG] [--leagues] [--teams] [--team <index|name>] [--json f] [--csv dir] [--validate]\n");
        return 2;
    }
    fs::path dir = argv[1];
    std::string lang = "ENG", jsonOut, csvOut, teamSel;
    bool leagues = false, teams = false, doValidate = false;
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&] { if (i + 1 >= argc) throw std::runtime_error(a + " needs a value"); return std::string(argv[++i]); };
        if (a == "--lang") lang = next();
        else if (a == "--leagues") leagues = true;
        else if (a == "--teams") teams = true;
        else if (a == "--team") teamSel = next();
        else if (a == "--json") jsonOut = next();
        else if (a == "--csv") csvOut = next();
        else if (a == "--validate") doValidate = true;
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
    }
    Db d;
    d.db = FcdbDatabase::parse(load(dir, "FCDB.DBI"));
    d.names = FcdbNames::parse(load(dir, "FCDB_" + lang + ".DBI"));
    d.playerNames = FcdbNames::parse(load(dir, "FCDBP" + std::string(lang == "JAP" ? "JAP" : "ENG") + ".DBI"));
    for (std::size_t i = 0; i < d.db.players.size(); ++i) d.playerIndex[d.db.players[i].id] = i;
    for (std::size_t i = 0; i < d.db.teams.size(); ++i) d.teamIndex[d.db.teams[i].id] = i;

    if (leagues)
        for (std::size_t i = 0; i < d.db.leagues.size(); ++i)
            std::printf("%3zu id=%-4u %-28s %zu teams\n", i, d.db.leagues[i].id,
                        i < d.names.leagues.size() ? cp1252ToUtf8(d.names.leagues[i]).c_str() : "?", d.db.leagues[i].teamIds.size());
    if (teams)
        for (std::size_t i = 0; i < d.db.teams.size(); ++i) {
            const auto& t = d.db.teams[i];
            std::printf("%3zu id=%-4u %-5s %-24s %2zu players budget=%u\n", i, t.id, t.isClub ? "club" : "nat",
                        i < d.names.teams.size() ? cp1252ToUtf8(d.names.teams[i].fullName).c_str() : "?", t.roster.size(), t.budget);
        }
    if (!teamSel.empty()) {
        std::size_t ti = d.db.teams.size();
        for (std::size_t i = 0; i < d.names.teams.size(); ++i)
            if (cp1252ToUtf8(d.names.teams[i].fullName) == teamSel || std::to_string(i) == teamSel) ti = i;
        if (ti >= d.db.teams.size()) { std::fprintf(stderr, "no team %s\n", teamSel.c_str()); return 1; }
        std::printf("%s\n", cp1252ToUtf8(d.names.teams[ti].fullName).c_str());
        for (auto id : d.db.teams[ti].roster) {
            const auto& p = d.db.players[d.playerIndex.at(id)];
            std::printf("  #%-2u %-20s pos=%-2u ovr=%-2u nat=%-3u", p.shirtNumber, d.player(id).c_str(), p.position, p.overall, p.nationality);
            for (std::size_t k : {12, 0, 1, 4, 5, 6, 7, 10, 11, 13, 14}) std::printf(" %.5s=%-2u", kFcdbAttributeNames[k].data(), p.attributes[k]);
            std::printf("\n");
        }
    }
    if (!jsonOut.empty()) {
        std::string j = "{\"language\":" + jstr(lang) + ",\"leagues\":[";
        for (std::size_t i = 0; i < d.db.leagues.size(); ++i) {
            const auto& l = d.db.leagues[i];
            j += std::format("{}\n{{\"index\":{},\"id\":{},\"name\":{},\"teams\":[", i ? "," : "", i, l.id,
                             jstr(i < d.names.leagues.size() ? cp1252ToUtf8(d.names.leagues[i]) : ""));
            for (std::size_t k = 0; k < l.teamIds.size(); ++k) j += std::format("{}{}", k ? "," : "", l.teamIds[k]);
            j += "]}";
        }
        j += "],\"teams\":[";
        for (std::size_t i = 0; i < d.db.teams.size(); ++i) {
            const auto& t = d.db.teams[i];
            const FcdbTeamName none;
            const auto& n = i < d.names.teams.size() ? d.names.teams[i] : none;
            j += std::format("{}\n{{\"index\":{},\"id\":{},\"name\":{},\"shortName\":{},\"abbreviation\":{},\"isClub\":{},\"budget\":{},\"nationality\":{},\"rivalTeamId\":{},\"players\":[",
                             i ? "," : "", i, t.id, jstr(cp1252ToUtf8(n.fullName)), jstr(cp1252ToUtf8(n.shortName)), jstr(cp1252ToUtf8(n.abbreviation)),
                             t.isClub, t.budget, t.nationality, t.rivalTeamId);
            for (std::size_t k = 0; k < t.roster.size(); ++k) j += std::format("{}{}", k ? "," : "", t.roster[k]);
            j += "]}";
        }
        j += "],\"players\":[";
        for (std::size_t i = 0; i < d.db.players.size(); ++i) j += (i ? ",\n" : "\n") + playerJson(d, d.db.players[i], i);
        j += "]}\n";
        writeFile(jsonOut, std::span(reinterpret_cast<const std::uint8_t*>(j.data()), j.size()));
    }
    if (!csvOut.empty()) {
        std::string p = "id,name,nationality,overall,value,position,position2,shirt,teams";
        for (auto n : kFcdbAttributeNames) p += "," + std::string(n);
        p += "\n";
        std::map<std::uint16_t, std::string> memberOf;
        for (std::size_t i = 0; i < d.db.teams.size(); ++i)
            for (auto id : d.db.teams[i].roster) {
                auto& s = memberOf[id];
                s += (s.empty() ? "" : ";") + (i < d.names.teams.size() ? cp1252ToUtf8(d.names.teams[i].fullName) : std::to_string(i));
            }
        for (std::size_t i = 0; i < d.db.players.size(); ++i) {
            const auto& pl = d.db.players[i];
            p += std::format("{},{},{},{},{},{},{},{},{}", pl.id, csvField(d.player(pl.id)), pl.nationality, pl.overall, pl.value, pl.position,
                             pl.position2, pl.shirtNumber, csvField(memberOf[pl.id]));
            for (auto a : pl.attributes) p += std::format(",{}", a);
            p += "\n";
        }
        std::string t = "index,id,name,short,abbreviation,club,budget,nationality,rival,players\n";
        for (std::size_t i = 0; i < d.db.teams.size(); ++i) {
            const auto& tm = d.db.teams[i];
            const FcdbTeamName none;
            const auto& n = i < d.names.teams.size() ? d.names.teams[i] : none;
            t += std::format("{},{},{},{},{},{},{},{},{},{}\n", i, tm.id, csvField(cp1252ToUtf8(n.fullName)), csvField(cp1252ToUtf8(n.shortName)),
                             csvField(cp1252ToUtf8(n.abbreviation)), tm.isClub ? 1 : 0, tm.budget, tm.nationality, csvField(d.team(tm.rivalTeamId)), tm.roster.size());
        }
        std::string l = "index,id,name,teams\n";
        for (std::size_t i = 0; i < d.db.leagues.size(); ++i) {
            std::string ts;
            for (auto id : d.db.leagues[i].teamIds) ts += (ts.empty() ? "" : ";") + d.team(id);
            l += std::format("{},{},{},{}\n", i, d.db.leagues[i].id, csvField(i < d.names.leagues.size() ? cp1252ToUtf8(d.names.leagues[i]) : ""), csvField(ts));
        }
        auto w = [&](const char* f, const std::string& s) { writeFile(fs::path(csvOut) / f, std::span(reinterpret_cast<const std::uint8_t*>(s.data()), s.size())); };
        w("players.csv", p);
        w("teams.csv", t);
        w("leagues.csv", l);
    }
    if (doValidate) return validate(d) ? 1 : 0;
    return 0;
}
