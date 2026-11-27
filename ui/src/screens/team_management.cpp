// Team management screens (docs/FRONTEND.md "Team management"). Transfers use the traced xfer.db rules in
// gameplay/team_management.cpp; line-up, formations, strategy, positions and kick takers edit the tactics block of
// the team-management module (gameplay/tm_editor.hpp, exe [0x592FB0]) which IC03/IC05 store into tmmng.db.
#include "f99/gameplay/save.hpp"
#include "f99/gameplay/tactics.hpp"
#include "f99/gameplay/team_management.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/gameplay/tm_editor.hpp"
#include "f99/ui/frontend.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace f99::ui {

using gameplay::Game;

namespace {

// Screen table 0x58654C (front-end context 0x586548 = 0): tmmenu, tmforma, tmpositn, tmstratg, tmkickrs, tmstart, tmtranfr.
std::string g_tmExit = "MATCHSEL"; // where TMMENU returns (seasons enter from the table screens, IC08)
std::size_t g_tmTeam = 0;          // db.teams index managed
int g_dialog = 0;
struct Pending { std::uint16_t player = 0; std::size_t from = 0, to = 0; } g_pending;

bool isTm(const std::string& s) { return s.starts_with("TM") || s == "PLYREDIT" || s == "TEAMEDIT"; }

// League / team list pair (same model as x TEAM, 0x51EFB0): league list `lg`, team list `tm`.
std::vector<std::size_t> fillTeams(FrontEnd& fe, const char* lg, const char* tm, std::size_t current) {
    Screen& s = fe.screen();
    Game& g = fe.game();
    auto leagues = gameplay::teamSelectLeagues(g.options[gameplay::opt::Language]);
    auto& ll = s.list(lg);
    if (ll.size() == 0) {
        std::uint16_t want = 0;
        for (const auto& l : g.data.db.leagues)
            if (std::ranges::find(l.teamIds, g.data.db.teams.at(current).id) != l.teamIds.end()) { want = l.id; break; }
        for (std::size_t i = 0; i < leagues.size(); ++i) {
            auto li = gameplay::leagueIndex(g.data, leagues[i]);
            ll.add({li < g.data.teamNames.leagues.size() ? g.data.teamNames.leagues[li] : std::string()});
            if (leagues[i] == want) ll.selected = ll.top = int(i);
        }
    }
    auto teams = gameplay::teamSelectTeams(g.data, leagues[std::size_t(std::clamp(ll.selected, 0, int(leagues.size()) - 1))]);
    auto& tl = s.list(tm);
    int keep = tl.selected;
    tl.reset();
    for (std::size_t i = 0; i < teams.size(); ++i) {
        tl.add({g.data.teamName(teams[i])});
        if (teams[i] == current) keep = int(i);
    }
    tl.selected = tl.top = std::clamp(keep, 0, std::max(0, tl.size() - 1));
    return teams;
}
std::size_t pickTeam(FrontEnd& fe, const char* lg, const char* tm, std::size_t current) {
    auto teams = fillTeams(fe, lg, tm, current);
    int t = fe.screen().list(tm).selected;
    return t >= 0 && t < int(teams.size()) ? teams[std::size_t(t)] : current;
}

void quit(FrontEnd& fe) { g_dialog = 100, fe.messageBox(fe.game().data.string(0x11C), 1); }

// Team-management module state (0x592FB0) shared by the sub screens; 0x66C760 IGM preset, 0x66C6E8 screen copy of
// the line sets, 0x66C748 last IGM tab (0 tmforma, 1 tmpositn, 2 tmstratg; screen table 0x58654C).
gameplay::TmEditor g_tm;
bool g_tmLoaded = false;
int g_preset = 0, g_tab = 0;
std::array<gameplay::TmLines, 3> g_lines{};
constexpr const char* kTabs[3] = {"TMFORMA", "TMPOSITN", "TMSTRATG"};

void loadTm(FrontEnd& fe) { // 0x48E3F4: 0x52507C(team, preset, 0x66C6E8, 0x66C750)
    g_tm.load(fe.game(), g_tmTeam, g_preset);
    g_lines = g_tm.lines();
    g_tmLoaded = true;
}
std::string fclgFmt(FrontEnd& fe, int id, int v) {
    std::string t = fe.game().data.string(std::size_t(id));
    if (auto p = t.find("%d"); p != std::string::npos) t.replace(p, 2, std::to_string(v));
    return t;
}

void paintField(FrontEnd& fe, int arrow = -1);

// ---- TMMENU 0x48E4B4 --------------------------------------------------------------------------------------
bool tmMenu(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    auto team = [&] {
        std::size_t t = pickTeam(fe, "LEAG", "TEAM", g_tmTeam);
        if (t != g_tmTeam || !g_tmLoaded) g_tmTeam = t, loadTm(fe);
        fe.screen().setText("TXT1", g.data.teamName(g_tmTeam));
        paintField(fe); // 0x48E3F4 -> OMFIELD_UPDATE
    };
    switch (m.id) {
    case SM_INIT:
        if (!isTm(fe.previousName()) && !fe.previousName().empty() && fe.previousName() != "MESSAGE") g_tmExit = fe.previousName();
        g_tmLoaded = false; // SM_INIT runs 0x48E3F4: the module reloads the managed team
        if (g.competition.active() && !g.competition.humanTeams().empty() && !isTm(fe.previousName()))
            if (auto i = g.data.teamIndex(g.competition.humanTeams()[0]); i != std::size_t(-1)) g_tmTeam = i;
        team();
        return false;
    case SM_PROCESS_SELECTION:
        team();
        if (m.from("TRAN")) fe.gotoScreen("TMTRANFR");
        else if (m.from("KICK")) fe.gotoScreen("TMKICKRS");
        else if (m.from("IGMS")) fe.gotoScreen(kTabs[g_tab]);
        else if (m.from("STRT")) fe.gotoScreen("TMSTART");
        return true;
    case SM_FORWARD: case SM_BACKWARD: fe.gotoScreen(g_tmExit); return true;
    case SM_GOTO_SCREEN:
        if (m.from("TRAN") || m.from("KICK") || m.from("IGMS") || m.from("STRT")) return tmMenu(fe, {.id = SM_PROCESS_SELECTION, .senderName = m.senderName});
        if (m.from("IC03") || m.from("IC02")) fe.gotoScreen(g_tmExit);
        else if (m.from("IC01")) quit(fe);
        // 0x487710(string, set 1, dialog): IC05 save to disk, RSTT reset team, IC14 reset all tactics, RSTA reset transfers.
        else if (m.from("IC05")) g_dialog = 5, fe.messageBox(g.data.string(0x827), 1);
        else if (m.from("RSTT")) g_dialog = 3, fe.messageBox(g.data.string(0x7A0), 1);
        else if (m.from("IC14")) g_dialog = 4, fe.messageBox(g.data.string(0x79A), 1);
        else if (m.from("RSTA")) g_dialog = 6, fe.messageBox(g.data.string(0x79C), 1);
        return true;
    case SM_DIALOG_RETURN:
        if (m.param1 == 0) switch (g_dialog) { // Yes (ECX 1)
            case 100: fe.quit(); break;
            case 3: gameplay::eraseTmmng(g, g.data.db.teams[g_tmTeam].id), loadTm(fe); break; // 0x4A89A8
            case 4: g.teamManagement.tmmng.clear(), loadTm(fe); break;                         // 0x4A8F3C(0x5874F4)
            case 6: g.teamManagement.transfers.clear(), gameplay::syncRosters(g), loadTm(fe); break; // 0x4A8F3C(0x5874C8)
            case 5: gameplay::saveUserTables(g, gameplay::kUserXfer | gameplay::kUserTmmng); break; // 0x521344 -> 0x43B578
            default: break;
            }
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// ---- TMTRANFR 0x4EE12C: club-to-club transfers (checks 0x52D084, confirm 0x4EEB00) -------------------------
std::size_t g_otherTeam = 1;
// 0x4A68BC: money in the display currency of language `lang` (16.16 factor, rounded).
std::int64_t money(std::int64_t v, int lang) {
    static constexpr std::int64_t kFactor[8] = {0x326E9, 0x10000, 0x960C4, 0x2CC8B, 0xAC80000, 0x20432, 0xEDE666, 0xD970A};
    const std::int64_t p = v * (lang >= 0 && lang < 8 ? kFactor[lang] : 0x10000);
    return lang == 4 ? p >> 16 : (p >> 16) + (p >> 15 & 1); // case 4 has no rounding term
}
void paintSquad(FrontEnd& fe, const char* list, const char* bank, std::size_t team) {
    Screen& s = fe.screen();
    Game& g = fe.game();
    const int lang = g.options[gameplay::opt::Language];
    static constexpr int kPosName[17] = {0x3EF, 0x81A, 0x760, 0x761, 0x1B1, 0x501, 0x500, 0x772, 0x763, 0x1BE, 0x503, 0x50C, 0x771, 0x762, 0x1B2, 0x502, 0x509};
    auto& l = s.list(list);
    l.reset();
    for (auto p : gameplay::squad(g, team)) {
        auto rec = gameplay::playerRecord(g, p);
        if (!rec) continue;
        // Row callback 0x4EE5EC: "%s%s;%s;%d" = "%c." initial (runtime +0x3A when set and not ' ') + name, position name
        // (0x48F64C table 0x48F600; TMTRANFR lists clubs, so the club position +0x11), value (+6) via 0x4A68BC.
        const char initial = char(rec->raw[4] >> 20 & 0xFF);
        std::string name = (initial && initial != ' ' ? std::format("{}.", initial) : std::string()) + g.data.playerName(g.data.playerIndex(p));
        std::string pos = rec->position < 17 ? g.data.string(std::size_t(kPosName[rec->position])) : std::string();
        l.add({name, pos, std::to_string(money(rec->value, lang))});
    }
    // 0x4EE684: BNK3 / BNK4 = FCLG 0xA43 ("£%s") of "%d" bankroll (+0x38) via 0x4A68BC.
    std::string fmt = g.data.string(0xA43), amount = std::to_string(money(gameplay::bankroll(g, team), lang));
    if (auto at = fmt.find("%s"); at != std::string::npos) fmt.replace(at, 2, amount);
    s.setText(bank, fmt);
}
void paintTransfers(FrontEnd& fe) {
    g_tmTeam = pickTeam(fe, "LEAG", "TEAM", g_tmTeam);
    g_otherTeam = pickTeam(fe, "LEA2", "TEA2", g_otherTeam);
    paintSquad(fe, "LST1", "BNK3", g_tmTeam);
    paintSquad(fe, "LST2", "BNK4", g_otherTeam);
}
void proposeTransfer(FrontEnd& fe, std::size_t from, std::size_t to, const char* list) {
    Game& g = fe.game();
    auto sq = gameplay::squad(g, from);
    int i = fe.screen().list(list).selected;
    if (i < 0 || i >= int(sq.size())) return;
    if (!g.data.db.teams[from].isClub || !g.data.db.teams[to].isClub) return; // both teams must be clubs (buf +0x6E)
    g_pending = {sq[std::size_t(i)], from, to};
    auto r = gameplay::checkTransfer(g, g_pending.player, from, to);
    int left = int(gameplay::kTransferCapacity - g.teamManagement.transfers.size());
    std::string text;
    switch (r) {
    case gameplay::TransferResult::Ok:
        g_dialog = 7;
        text = g.data.string(0xA0D);
        if (auto p = text.find("%d"); p != std::string::npos) text.replace(p, 2, std::to_string(left));
        if (auto p = text.find("%s"); p != std::string::npos) text.replace(p, 2, g.data.playerName(g.data.playerIndex(g_pending.player)));
        if (auto p = text.find("%s"); p != std::string::npos) text.replace(p, 2, g.data.teamName(to));
        fe.messageBox(text, 1);
        return;
    case gameplay::TransferResult::BuyerFull: text = g.data.string(0xA03); break;
    case gameplay::TransferResult::SellerTooFew: text = g.data.string(0xA21); break;
    case gameplay::TransferResult::NoMoney: text = g.data.string(0xA0A); break;
    default:
        text = g.data.string(0xA0E);
        if (auto p = text.find("%d"); p != std::string::npos) text.replace(p, 2, std::to_string(g.teamManagement.transfers.size()));
    }
    g_dialog = 8;
    fe.messageBox(text, 0);
}
bool tmTransfer(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT:
        g_otherTeam = g_tmTeam + 1 < fe.game().data.db.teams.size() ? g_tmTeam + 1 : 0;
        paintTransfers(fe);
        return false;
    case SM_PROCESS_SELECTION:
        // The exe picks a player from LST1/LST2 and drops him on the other list (0x4EE910 / 0x4EEA14); here
        // selecting a player offers him to the other team, then the same confirm (0x4EEB00) follows.
        if (m.from("LST1")) proposeTransfer(fe, g_tmTeam, g_otherTeam, "LST1");
        else if (m.from("LST2")) proposeTransfer(fe, g_otherTeam, g_tmTeam, "LST2");
        else paintTransfers(fe);
        return true;
    case SM_FORWARD: case SM_BACKWARD: fe.gotoScreen("TMMENU"); return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC03") || m.from("IC02")) fe.gotoScreen("TMMENU");
        else if (m.from("IC01")) quit(fe);
        return true;
    case SM_DIALOG_RETURN:
        if (g_dialog == 100 && m.param1 == 0) fe.quit();
        if (g_dialog == 7 && m.param1 == 0) { // case 7, ECX 1: perform (0x52CFE4)
            gameplay::transferPlayer(fe.game(), g_pending.player, g_pending.from, g_pending.to);
            paintTransfers(fe);
        }
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// ---- Sub screens: TMSTART 0x490D0C, TMFORMA 0x49012C, TMSTRATG 0x490980, TMPOSITN 0x48F8C4, TMKICKRS 0x48F054 -----

// Team widget player entries (0x54F770, mode 0): the used slots of the current preset (starters, status 0, +0x40 =
// slot), then squad players that are neither starters nor subs (status 1), then the subs of block +0x166 (status 2).
// +0x48 flags: bit 0 injured, bit 2 suspended (rows greyed by 0x4919C0 and refused by 0x491C98).
struct TmPlayer {
    std::uint16_t id = 0;
    int status = 0, slot = -1;
    std::uint32_t flags = 0;
};
std::vector<TmPlayer> tmPlayers(const Game& g) {
    const auto& b = g_tm.block();
    auto rd16 = [&](std::size_t o) { return std::uint16_t(b[o] | b[o + 1] << 8); };
    std::vector<TmPlayer> out;
    const std::size_t rec = 0xA + std::size_t(g_preset) * 0x6E + 8;
    for (int s = 0; s < 17; ++s)
        if (b[rec + std::size_t(s) * 6]) out.push_back({rd16(rec + std::size_t(s) * 6 + 4), 0, s});
    auto taken = [&](std::uint16_t id) {
        if (std::ranges::any_of(out, [&](const TmPlayer& p) { return p.id == id; })) return true;
        for (std::size_t o = 0x166; o < 0x178; o += 2)
            if (rd16(o) == id) return true;
        return false;
    };
    for (auto id : gameplay::squad(g, g_tmTeam))
        if (!taken(id)) out.push_back({id, 1});
    for (std::size_t o = 0x166; o < 0x178; o += 2)
        if (rd16(o)) out.push_back({rd16(o), 2});
    for (auto& p : out) {
        auto st = g.competition.playerStats(p.id);
        p.flags = (st.injuryGames > 0 ? 1u : 0u) | (st.suspended ? 4u : 0u);
    }
    return out;
}
std::string tmName(const Game& g, std::uint16_t id) { return g.data.playerName(g.data.playerIndex(id)); }

// FELD positions: 0x525918 (default slot 0x592FB4 + line option offset 0x59303C) through 0x525804 (0.001 field
// units over the FELD rect), plus the slot offset in 1/32 player-shape units (+0x384 = -x * w / 32, +0x388 = y * h / 32).
constexpr int kSlotPos[17][2] = {{500, 110}, {500, 225}, {150, 325}, {325, 325}, {500, 325}, {675, 325}, {850, 325},
                                 {150, 490}, {325, 490}, {500, 490}, {675, 490}, {850, 490},
                                 {150, 715}, {325, 715}, {500, 715}, {675, 715}, {850, 715}};
constexpr int kSlotRole[17] = {0, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3};
constexpr int kLineOffset[60] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 175, -56, 0, 0, -175, 56, 0, 0,
                                 0, 0, 0, 0, 0, -56, 0, 0, 0, 0, 0, 0, 175, -56, 0, 0, -175, 56, 0, 0, 0, 0, 0, 28, 0, -56, 0, 28, 0, 0};
std::pair<int, int> fieldShape(FrontEnd& fe) {
    Screen& s = fe.screen(); // +0x29C / +0x2A0: player shape size (0x510A5C -> 0x525E94)
    const std::string* t = s.layout().objects[std::size_t(s.find("FELD"))].prop("PID");
    auto wh = t ? s.shapeSize("FELD", *t) : std::pair{0, 0};
    return wh.first > 0 ? wh : std::pair{1, 1};
}
std::pair<int, int> slotPixel(FrontEnd& fe, int slot, bool withOffset) {
    Screen& s = fe.screen();
    const auto& o = s.layout().objects[std::size_t(s.find("FELD"))];
    const auto& L = g_lines[std::size_t(g_preset)];
    int role = kSlotRole[slot], x = kSlotPos[slot][0], y = kSlotPos[slot][1];
    if (L[std::size_t(4 + role)] == 1) {
        int k = L[std::size_t(role)] * 5 + slot - (role == 2 ? 7 : 12);
        if (k >= 0 && k < 30) x += kLineOffset[k * 2], y += kLineOffset[k * 2 + 1];
    }
    int X = int(std::lrintf(float(o.width) * (float(x) * 0.001f))) + o.x;
    int Y = int(std::lrintf(float(o.height) * (float(y) * 0.001f))) + o.y;
    if (withOffset) {
        auto [w, h] = fieldShape(fe);
        const auto& b = g_tm.block();
        std::size_t sl = 0xA + std::size_t(g_preset) * 0x6E + 8 + std::size_t(slot) * 6;
        X = int(std::lrintf(float(X) + -(float(std::int8_t(b[sl + 1])) * float(w)) * 0.03125f));
        Y = int(std::lrintf(float(Y) + float(std::int8_t(b[sl + 2])) * float(h) * 0.03125f));
    }
    return {X, Y};
}
int g_fieldHilite = -1; // player entry hilited on FELD (OMFIELD_SETHILITEPLAYER)
bool g_dragging = false;
void paintField(FrontEnd& fe, int arrow) { // OMFIELD_UPDATE 0xBB
    Screen& s = fe.screen();
    if (s.find("FELD") < 0) return;
    auto& fm = s.field("FELD");
    fm.players.clear();
    for (const auto& p : tmPlayers(fe.game())) {
        if (p.status != 0) break;
        auto [x, y] = slotPixel(fe, p.slot, true);
        auto pi = fe.game().data.playerIndex(p.id);
        fm.players.push_back({x, y, p.slot == 0, pi == std::size_t(-1) ? std::string() : std::to_string(fe.game().data.db.players[pi].shirtNumber)});
    }
    fm.hilite = g_fieldHilite, fm.arrow = arrow;
}
int fieldHit(FrontEnd& fe, int x, int y) { // 0x510EC4: inside half the player shape around a position
    auto [w, h] = fieldShape(fe);
    const auto& ps = fe.screen().field("FELD").players;
    for (std::size_t i = 0; i < ps.size(); ++i)
        if (std::abs(x - ps[i].x) < w / 2 && std::abs(y - ps[i].y) < h / 2) return int(i);
    return -1;
}

// Common header: IGMT presets ("IGM %d", FCLG 0x499), FORM tab title, IGM1..3 summaries.
void tabHeader(FrontEnd& fe, int title) {
    Screen& s = fe.screen();
    if (s.find("IGMT") >= 0) {
        auto& l = s.list("IGMT");
        l.reset();
        for (int i = 1; i <= 3; ++i) l.add({fclgFmt(fe, 0x499, i)});
        l.selected = l.top = g_preset;
    }
    if (s.find("FORM") >= 0) {
        auto& l = s.list("FORM");
        l.reset(), l.add({fe.game().data.string(std::size_t(title))});
    }
}
void formaSummary(FrontEnd& fe) { // 0x49059C "%d-%d-%d"
    for (int f = 0; f < 3; ++f)
        fe.screen().setText(std::format("IGM{}", f + 1), std::format("{}-{}-{}", g_lines[std::size_t(f)][1], g_lines[std::size_t(f)][2], g_lines[std::size_t(f)][3]));
}

// Line option lists TXT3..TXT5 (0x5865E8): values per line from 0x5865C4 {0,2},{0,1},{0,1}, labels Flat 0x3BD /
// Diamond 0x2DE / Sweeper 0x915; count lists TXT6..TXT8 (0x5865DC) hold "0".."9".
constexpr int kOpt[3][2] = {{0, 2}, {0, 1}, {0, 1}};
void formaShow(FrontEnd& fe) { // 0x48FF3C(EDX 0)
    Screen& s = fe.screen();
    const auto& L = g_lines[std::size_t(g_preset)];
    for (int l = 0; l < 3; ++l) {
        auto& cnt = s.list(std::format("TXT{}", 6 + l));
        cnt.selected = cnt.top = std::clamp(L[std::size_t(1 + l)], 0, std::max(0, cnt.size() - 1));
        std::string opt = std::format("TXT{}", 3 + l);
        int v = L[std::size_t(5 + l)];
        s.enable(opt, v != 3);
        for (int k = 0; k < 2; ++k)
            if (kOpt[l][k] == v) s.list(opt).selected = s.list(opt).top = k;
    }
    formaSummary(fe);
    paintField(fe);
}
void formaRead(FrontEnd& fe) { // 0x48FF3C(EDX 1) -> 0x525A80
    Screen& s = fe.screen();
    auto& L = g_lines[std::size_t(g_preset)];
    for (int l = 0; l < 3; ++l) {
        L[std::size_t(1 + l)] = s.list(std::format("TXT{}", 6 + l)).selected;
        L[std::size_t(5 + l)] = kOpt[l][std::clamp(s.list(std::format("TXT{}", 3 + l)).selected, 0, 1)];
    }
    g_tm.setLines(fe.game(), g_lines);
}

// Attribute columns of TMSTART (0x586640: runtime slot, long name, short name); values are slot + 1 (0x4914B4).
int g_attrCol = 0;
bool g_pitch = false; // 0x586630
constexpr int kAttrCols[11][3] = {{12, 2261, 2262}, {10, 2213, 2199}, {11, 2207, 2198}, {0, 229, 229}, {13, 2357, 2364}, {7, 1159, 1156},
                                  {4, 380, 346}, {1, 264, 264}, {6, 953, 954}, {5, 642, 642}, {14, 261, 261}};
void fillPlayers(FrontEnd& fe) { // 0x51FE68 -> LST1 rows; TMSTART also LST2 header (0x49142C) and LST3 grid (0x4914B4)
    Screen& s = fe.screen();
    Game& g = fe.game();
    auto ps = tmPlayers(g);
    // Position names: FCLG ids by runtime position (0x48F600, 17 entries); club teams use +0x11, national +0x12.
    static constexpr int kPosName[17] = {0x3EF, 0x81A, 0x760, 0x761, 0x1B1, 0x501, 0x500, 0x772, 0x763, 0x1BE, 0x503, 0x50C, 0x771, 0x762, 0x1B2, 0x502, 0x509};
    const bool club = g.data.db.teams[g_tmTeam].isClub;
    auto& l = s.list("LST1");
    int keep = l.selected;
    l.reset();
    for (const auto& p : ps) {
        auto pi = g.data.playerIndex(p.id);
        auto info = gameplay::playerSetupInfo(g, p.id);
        int pos = club ? info.clubPosition : info.natPosition;
        std::string shirt = pi == std::size_t(-1) ? std::string() : std::to_string(g.data.db.players[pi].shirtNumber);
        std::string posName = pos < 17 ? g.data.string(std::size_t(kPosName[pos])) : std::string();
        if (fe.currentName() == "TMSTART") {
            // [inferred] status column: Injured 0x4B6 / Suspended 0x90E / Substitute 0x900 / Reserve 0x78F.
            int st = (p.flags & 1) ? 0x4B6 : (p.flags & 4) ? 0x90E : p.status == 2 ? 0x900 : p.status == 1 ? 0x78F : -1;
            l.add({shirt, tmName(g, p.id), posName, "", st < 0 ? std::string() : g.data.string(std::size_t(st)), "", ""});
        } else if (fe.currentName() == "TMPOSITN") l.add({"", shirt, tmName(g, p.id), posName});
        else l.add({shirt, tmName(g, p.id), posName, ""});
        if (fe.currentName() == "TMSTART" && (p.flags & 7)) l.status.back() |= 1; // 0x4919C0
    }
    l.selected = std::clamp(keep, 0, std::max(0, l.size() - 1));
    if (fe.currentName() == "TMKICKRS") { // ATTR column names, LAT1 the chosen attribute per player (0x4914B4 EBX 1)
        auto& at = s.list("ATTR");
        if (at.size() == 0)
            for (const auto& c : kAttrCols) at.add({g.data.string(std::size_t(c[1]))});
        int col = std::clamp(at.selected, 0, 10);
        auto& v = s.list("LAT1");
        v.reset();
        for (const auto& p : ps) {
            auto pi = g.data.playerIndex(p.id);
            v.add({pi == std::size_t(-1) ? std::string() : std::to_string(g.data.db.players[pi].attributes[std::size_t(kAttrCols[col][0])] + 1)});
        }
    }
    if (fe.currentName() != "TMSTART") return;
    // LST2 / LST3 show 4 of the 11 columns (NumColumns 4); AR01 / AR02 scroll them (OMSBAR_SCROLLRIGHT/LEFT).
    auto& h = s.list("LST2");
    h.reset();
    for (int c = g_attrCol; c < g_attrCol + 4; ++c) h.add({g.data.string(std::size_t(kAttrCols[c][2]))});
    auto& a = s.list("LST3");
    a.reset();
    for (const auto& p : ps) {
        auto pi = g.data.playerIndex(p.id);
        for (int c = g_attrCol; c < g_attrCol + 4; ++c)
            a.add({pi == std::size_t(-1) ? std::string() : std::to_string(g.data.db.players[pi].attributes[std::size_t(kAttrCols[c][0])] + 1)});
    }
}
// 0x4917E0: ICON toggles the pitch (FELD) and the attribute grid.
void startView(FrontEnd& fe, bool pitch) {
    Screen& s = fe.screen();
    s.show("FELD", pitch);
    for (const char* n : {"LST2", "LST3", "AR01", "AR02", "ATTR", "DOTS"}) s.show(n, !pitch);
}

// TMSTART pick/swap (0x491A60 / 0x491B70 / 0x491C98 / 0x491ECC): first pick marks a row, picking it again clears,
// a second row swaps the two players (0x525FD8) unless one is injured/suspended or both are subs / both reserves.
int g_pick = -1;
void startPick(FrontEnd& fe, int row) {
    Game& g = fe.game();
    auto ps = tmPlayers(g);
    if (row < 0 || row >= int(ps.size())) return;
    if (g_pick < 0) { g_pick = row; return; }
    int a = std::exchange(g_pick, -1);
    if (a == row) return;
    const auto &x = ps[std::size_t(a)], &y = ps[std::size_t(row)];
    if ((x.flags & 5) || (y.flags & 5)) return;
    if (x.status != 0 && x.status == y.status) return;
    g_tm.swap(g, x.id, y.id);
    fillPlayers(fe);
}

// TMKICKRS: BARS rows 0..3 / BRS2 rows 0..4 -> takers 0..3 / 4..8 (0x586584); rows read "%c.%s" (0x570B60/0x570B74).
int g_takerRow = -1, g_takerList = 0, g_takerPlayer = -1; // 0x66C76C, 0x66C768 (0 BARS, 1 BRS2), 0x66C770
void paintTakers(FrontEnd& fe) { // 0x48EDA4
    Screen& s = fe.screen();
    Game& g = fe.game();
    const auto& b = g_tm.block();
    for (int list = 0; list < 2; ++list) {
        auto& l = s.list(list ? "BRS2" : "BARS");
        int keep = l.selected;
        l.reset();
        for (int r = 0; r < (list ? 5 : 4); ++r) {
            std::size_t o = 0x154 + std::size_t(list ? 4 + r : r) * 2;
            std::uint16_t id = std::uint16_t(b[o] | b[o + 1] << 8);
            auto pi = g.data.playerIndex(id);
            l.add({"", pi == std::size_t(-1) ? std::string() : g.data.playerName(pi)});
        }
        l.selected = std::clamp(keep, 0, l.size() - 1);
    }
}
void kickPick(FrontEnd& fe, const ScreenMsg& m) { // 0x48F4F4 / 0x48F3E0 / 0x48F560
    Screen& s = fe.screen();
    if (m.from("BARS") || m.from("BRS2")) g_takerList = m.from("BRS2"), g_takerRow = s.list(m.senderName).selected;
    else if (m.from("LST1")) g_takerPlayer = s.list("LST1").selected;
    else return;
    if (g_takerRow < 0 || g_takerPlayer < 0) return;
    auto ps = tmPlayers(fe.game());
    if (g_takerPlayer < int(ps.size())) g_tm.setTaker(g_takerList ? 4 + g_takerRow : g_takerRow, ps[std::size_t(g_takerPlayer)].id);
    g_takerRow = g_takerPlayer = -1;
    paintTakers(fe);
}

void leaveTm(FrontEnd& fe, bool forward) { // 0x4900EC
    Game& g = fe.game();
    if (g_tm.dirty()) {
        if (!forward) { // 0x490618: "Cancel Changes?" -> Yes reverts (dialog 1)
            g_dialog = 1, fe.messageBox(g.data.string(5), 1);
            return;
        }
        // 0x49066C: with room in tmmng.db the change is saved (SM_DIALOG_RETURN 2 -> 0x525668), else 0xA1F (dialog 8)
        if (!gameplay::findTmmng(g, g.data.db.teams[g_tmTeam].id) && g.teamManagement.tmmng.size() >= gameplay::kTmmngCapacity) {
            g_dialog = 8, fe.messageBox(g.data.string(0xA1F), 0);
            return;
        }
        g_tm.save(g);
    }
    fe.gotoScreen("TMMENU");
}
void setPreset(FrontEnd& fe) { // 0x48FC68
    if (fe.screen().find("IGMT") >= 0) g_preset = std::clamp(fe.screen().list("IGMT").selected, 0, 2);
    g_tm.setFormation(g_preset);
    g_fieldHilite = -1;
}

bool tmSub(FrontEnd& fe, const ScreenMsg& m) {
    Game& g = fe.game();
    Screen& s = fe.screen();
    const std::string name = fe.currentName();
    const int tab = name == "TMFORMA" ? 0 : name == "TMPOSITN" ? 1 : name == "TMSTRATG" ? 2 : -1;
    auto repaint = [&] {
        if (tab == 0) formaShow(fe);
        else if (tab == 2) { // 0x490868: BAR1 shape = mentality, IGM1..3 = {4,2,0,-2,-4}[m] (0x49072C), FELD arrow
            static constexpr int kM[5] = {4, 2, 0, -2, -4};
            s.setShapeNo("BAR1", g_tm.mentality(g_preset));
            for (int f = 0; f < 3; ++f) s.setText(std::format("IGM{}", f + 1), std::to_string(kM[std::clamp(g_tm.mentality(f), 0, 4)]));
            paintField(fe, g_tm.mentality(g_preset));
        } else paintField(fe);
    };
    switch (m.id) {
    case SM_INIT:
        if (!g_tmLoaded) loadTm(fe);
        if (tab >= 0) g_tab = tab, tabHeader(fe, tab == 0 ? 0x3C1 : tab == 1 ? 0x706 : 0x8FA);
        if (tab == 0) { // 0x48FCFC
            for (int l = 0; l < 3; ++l) {
                auto& cnt = s.list(std::format("TXT{}", 6 + l));
                cnt.reset();
                for (int k = 0; k < 10; ++k) cnt.add({std::to_string(k)});
                auto& opt = s.list(std::format("TXT{}", 3 + l));
                opt.reset();
                for (int k : kOpt[l]) opt.add({g.data.string(k == 0 ? 0x3BD : k == 1 ? 0x2DE : 0x915)});
            }
        }
        if (name == "TMSTART") { // card shapes YE<n>/RE<n>: per-row placement for booked players (0x4917E0) not ported; hidden
            g_attrCol = 0, g_pitch = false, startView(fe, false);
            for (const auto& o : s.layout().objects)
                if ((o.name.starts_with("YE") || o.name.starts_with("RE")) && o.name.size() == 4) s.show(o.name, false);
        }
        if (name == "TMSTART" || name == "TMPOSITN" || name == "TMKICKRS") fillPlayers(fe);
        if (name == "TMKICKRS") paintTakers(fe);
        g_fieldHilite = -1, g_dragging = false, g_pick = -1, g_takerRow = g_takerPlayer = -1;
        repaint();
        return false;
    case SM_FORWARD: leaveTm(fe, true); return true;
    case SM_BACKWARD: leaveTm(fe, false); return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC03")) leaveTm(fe, true);
        else if (m.from("IC02")) leaveTm(fe, false);
        else if (m.from("IC01")) quit(fe);
        else if (tab >= 0 && (m.from("BTL1") || m.from("BTR1"))) fe.gotoScreen(kTabs[(tab + (m.from("BTR1") ? 1 : 2)) % 3]);
        return true;
    case SM_PROCESS_SELECTION:
        if (m.from("BTL2") || m.from("BTR2") || m.from("IGMT")) setPreset(fe), repaint();
        else if (tab == 0 && (m.senderName.starts_with("BTN") || m.senderName.starts_with("BAR"))) formaRead(fe), formaShow(fe);
        else if (tab == 2 && (m.from("BUT1") || m.from("BUT2"))) { // 0x4908C8
            g_tm.setMentality(g_tm.mentality(g_preset) + (m.from("BUT1") ? 1 : -1));
            repaint();
        } else if (name == "TMSTART" && (m.from("LST1") || m.from("LST3"))) startPick(fe, m.from("LST3") ? s.list("LST3").selected / 11 : s.list("LST1").selected);
        else if (name == "TMPOSITN" && m.from("LST1")) g_fieldHilite = s.list("LST1").selected, repaint(); // 0x48FBB0
        else if (name == "TMSTART" && (m.from("AR01") || m.from("AR02"))) g_attrCol = std::clamp(g_attrCol + (m.from("AR01") ? 1 : -1), 0, 7), fillPlayers(fe);
        else if (name == "TMSTART" && m.from("ICON")) g_pitch = !g_pitch, startView(fe, g_pitch);
        else if (name == "TMKICKRS" && (m.from("ARR1") || m.from("ARR2") || m.from("ATTR"))) fillPlayers(fe);
        else if (name == "TMKICKRS") kickPick(fe, m);
        return true;
    case SM_BUTTON_DOWN:
        if (m.sender >= 0 && s.name(m.sender) == "FELD") { // 0x5200F0: hilite the player under the pointer
            int hit = fieldHit(fe, m.param1, m.param2);
            if (hit >= 0) {
                g_fieldHilite = hit, g_dragging = tab == 1;
                if (s.find("LST1") >= 0 && tab == 1) s.list("LST1").selected = hit;
                repaint();
            }
        }
        return false;
    case SM_BUTTON_UP:
        if (g_dragging && g_fieldHilite >= 0) { // positioning drag end: 0x525EC0 offset, then 0x5255EC
            g_dragging = false;
            auto ps = tmPlayers(g);
            if (g_fieldHilite < int(ps.size()) && ps[std::size_t(g_fieldHilite)].status == 0) {
                int slot = ps[std::size_t(g_fieldHilite)].slot;
                auto [x0, y0] = slotPixel(fe, slot, false);
                auto [w, h] = fieldShape(fe);
                int ox = std::clamp(int(std::lrint(-double(m.param1 - x0) * 32.0 / w)), -0x20, 0x1F);
                int oy = std::clamp(int(std::lrint(double(m.param2 - y0) * 32.0 / h)), -0x20, 0x1F);
                g_tm.setSlotOffset(slot, ox, oy);
                g_tm.refresh(g);
                repaint();
            }
        }
        return false;
    case SM_DIALOG_RETURN:
        if (g_dialog == 100 && m.param1 == 0) fe.quit();
        else if (g_dialog == 1 && m.param1 == 0) g_tm.revert(g), g_lines = g_tm.lines(), fe.gotoScreen("TMMENU"); // 0x52576C
        g_dialog = 0;
        return true;
    default: return false;
    }
}

// ---- PLYREDIT 0x4F4E7C / TEAMEDIT 0x4F437C: entered from Match Select; edit packers untraced (exit only) -----
bool editScreen(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_FORWARD: case SM_BACKWARD: fe.gotoScreen("MATCHSEL"); return true;
    case SM_GOTO_SCREEN:
        if (m.from("IC03") || m.from("IC02")) fe.gotoScreen("MATCHSEL");
        else if (m.from("IC01")) quit(fe);
        return true;
    case SM_DIALOG_RETURN:
        if (g_dialog == 100 && m.param1 == 0) fe.quit();
        g_dialog = 0;
        return true;
    default: return false;
    }
}

} // namespace

void registerTeamManagementScreens(Registry& r) {
    add(r, "TMMENU", 0x48E4B4, tmMenu);
    add(r, "TMTRANFR", 0x4EE12C, tmTransfer);
    add(r, "TMSTART", 0x490D0C, tmSub);
    add(r, "TMFORMA", 0x49012C, tmSub);
    add(r, "TMSTRATG", 0x490980, tmSub);
    add(r, "TMPOSITN", 0x48F8C4, tmSub);
    add(r, "TMKICKRS", 0x48F054, tmSub);
    add(r, "PLYREDIT", 0x4F4E7C, editScreen);
    add(r, "TEAMEDIT", 0x4F437C, editScreen);
}

} // namespace f99::ui
