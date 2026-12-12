// f99-sim-port: the port side of the exe-vs-port differential oracle (reverse/simulation/oracle/).
// Line protocol on stdin/stdout, one reply line per command:
//   layout                      -> "name offset size addr kind" rows, then "end"
//   dump                        -> "name hex" rows (exe byte image: player refs as exe pointers), then "end"
//   load <name> <hex>           -> "ok"  (exe byte image of one field)
//   reset                       -> "ok"  (fresh default World)
//   <fn> <int args...>          -> "<int results...>"  (see the dispatch table below)
// Integers are decimal or 0x-hex, results decimal. The oracle never reads the exe at runtime here;
// the exe runs only inside the research harness.
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "f99/sim/sim.hpp"

using namespace f99::sim;

namespace {

struct Row {
    const char* name;
    std::size_t off, size;
    std::uint32_t addr;
    int kind;
};

// Offsets are taken at run time (World holds std::arrays, so offsetof cannot index them).
const World kShape{};
std::size_t offOf(const void* p) { return static_cast<std::size_t>(static_cast<const char*>(p) - reinterpret_cast<const char*>(&kShape)); }
#define F(path, addr, kind) {#path, offOf(&kShape.path), sizeof(kShape.path), addr, kind},
#define R(path, rec, base, kind)                                                                        \
    {#path, offOf(&kShape.path), sizeof(kShape.path),                                                   \
     static_cast<std::uint32_t>(base + offOf(&kShape.path) - offOf(&kShape.rec)), kind},
const std::vector<Row> kRows = {
#include "layout.inc"
};
#undef F
#undef R

constexpr std::uint32_t kPlayerBase = 0x65AA60, kPlayerSize = 0x26C; // Players_initArrays 0x4511D0

std::unique_ptr<World> g = std::make_unique<World>();
std::unique_ptr<MatchData> gData; // load_data
std::string hexBytes(const void* p, std::size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<const unsigned char*>(p)[i];
        s += d[c >> 4];
        s += d[c & 15];
    }
    return s;
}

std::uint32_t toExeRef(std::int32_t id) { return id < 0 ? 0 : kPlayerBase + static_cast<std::uint32_t>(id) * kPlayerSize; }
std::int32_t fromExeRef(std::uint32_t p) {
    if (p == 0) return -1;
    return static_cast<std::int32_t>((p - kPlayerBase) / kPlayerSize);
}

std::string hexOf(const Row& r) {
    std::vector<unsigned char> b(r.size);
    std::memcpy(b.data(), reinterpret_cast<const unsigned char*>(g.get()) + r.off, r.size);
    if (r.kind == 1)
        for (std::size_t i = 0; i + 4 <= r.size; i += 4) {
            std::int32_t id;
            std::memcpy(&id, &b[i], 4);
            const std::uint32_t p = toExeRef(id);
            std::memcpy(&b[i], &p, 4);
        }
    static const char* d = "0123456789abcdef";
    std::string s;
    for (unsigned char c : b) { s += d[c >> 4]; s += d[c & 15]; }
    return s;
}

void loadHex(const Row& r, const std::string& hex) {
    if (hex.size() != r.size * 2) throw std::runtime_error(std::string("size mismatch for ") + r.name);
    std::vector<unsigned char> b(r.size);
    for (std::size_t i = 0; i < r.size; ++i) b[i] = static_cast<unsigned char>(std::stoul(hex.substr(i * 2, 2), nullptr, 16));
    if (r.kind == 1)
        for (std::size_t i = 0; i + 4 <= r.size; i += 4) {
            std::uint32_t p;
            std::memcpy(&p, &b[i], 4);
            const std::int32_t id = fromExeRef(p);
            std::memcpy(&b[i], &id, 4);
        }
    std::memcpy(reinterpret_cast<unsigned char*>(g.get()) + r.off, b.data(), r.size);
}

// Exercise Team_convertTacticsIds (0x49E970) with real FCDB ids rather than preconverted indices.
// Swap two outfield slots, use opposite reserve formations and leave one taker for automatic selection.
void selectDbTactics(TeamState& team, TeamSheet& sheet, int side) {
    auto setTag = [&](std::uint8_t* tag, int index) {
        const std::uint16_t id = index < 0 ? 0xffff : sheet.squad.at(index).id;
        std::memcpy(tag, &id, sizeof id);
    };
    team.blk[2] = 0;
    // Team_initPlayers (0x451210) always starts on record zero.
    std::memcpy(team.rec(0), team.rec(side + 1), 0x6e);
    for (int record = 0; record < 3; ++record) {
        int index = 0;
        for (int slot = 0; slot < kSlots; ++slot) {
            auto* entry = team.rec(record) + 8 + slot * 6;
            if (!entry[0]) continue;
            setTag(entry + 4, index == 1 ? 2 : index == 2 ? 1 : index);
            ++index;
        }
    }
    for (int k = 0; k < 9; ++k) setTag(team.blk + 0x154 + 2 * k, k == 3 ? -1 : 10 - k);
    std::memcpy(sheet.tactics.emplace().data(), team.blk, sizeof team.blk);
}

using Args = std::vector<std::int64_t>;
using Out = std::vector<std::int64_t>;
Fixed I(const Args& a, std::size_t i) { return static_cast<Fixed>(a.at(i)); }
Vec3 V(const Args& a, std::size_t i) { return {I(a, i), I(a, i + 1), I(a, i + 2)}; }

const std::map<std::string, std::function<Out(const Args&)>> kFns = {
    {"rng_seed", [](const Args& a) { g->rng.seed(static_cast<std::uint32_t>(a.at(0))); return Out{}; }},
    {"rng_next", [](const Args&) { return Out{g->rng.next()}; }},
    {"sincos", [](const Args& a) { const SinCos s = sinCos(I(a, 0)); return Out{s.s, s.c}; }},
    {"atan2", [](const Args& a) { return Out{atan2i(I(a, 0), I(a, 1))}; }},
    {"octlen", [](const Args& a) { return Out{octLength(I(a, 0), I(a, 1))}; }},
    {"octdist", [](const Args& a) { const OctDist d = octDistance(V(a, 0), V(a, 3)); return Out{d.dist, d.dx, d.dz}; }},
    {"offset", [](const Args& a) { const Vec3 v = offsetInDirection(V(a, 0), I(a, 3), I(a, 4)); return Out{v.x, v.z}; }},
    {"isqrt", [](const Args& a) { return Out{Math_isqrt(static_cast<std::uint32_t>(a.at(0)))}; }},
    {"mlength", [](const Args& a) { return Out{Math_length(I(a, 0), I(a, 1))}; }},
    {"atan2_16", [](const Args& a) { return Out{Math_atan2_16(I(a, 0), I(a, 1))}; }},
    {"sin16", [](const Args& a) { return Out{Math_sin16(I(a, 0))}; }},
    {"cos16", [](const Args& a) { return Out{Math_cos16(I(a, 0))}; }},
    {"sincos16", [](const Args& a) { Fixed s, c; Math_sinCos16(I(a, 0), &s, &c); return Out{s, c}; }},
    {"vecto", [](const Args& a) { const OctDist d = Math_vecTo(V(a, 0), V(a, 3)); return Out{d.dist, d.dx, d.dz}; }},
    {"pitch_make", [](const Args& a) { g->pitch = Pitch::make(I(a, 0)); Formation_initZoneScales(*g); return Out{}; }},
    {"ball_init", [](const Args&) { Ball_init(*g); return Out{}; }},
    {"ball_set_surface", [](const Args& a) { Ball_setSurface(*g, I(a, 0)); return Out{}; }},
    {"ball_net_bounds", [](const Args&) { Ball_buildNetBounds(*g); return Out{}; }},
    {"ball_place", [](const Args& a) { Ball_placeAt(*g, V(a, 0), a.at(3) != 0, I(a, 4)); return Out{}; }},
    {"ball_kick", [](const Args& a) { Ball_kick(*g, I(a, 0), I(a, 1), I(a, 2), I(a, 3), I(a, 4)); return Out{}; }},
    {"ball_integrate", [](const Args& a) { Ball_integrateTrajectory(*g, I(a, 0)); return Out{}; }},
    {"ball_consume", [](const Args& a) { Ball_consumeTrajectory(*g, I(a, 0)); return Out{}; }},
    {"flight_time_table", [](const Args&) { Ball_buildFlightTimeTable(*g); return Out{}; }},
    {"spin_table", [](const Args& a) { Ball_buildSpinTable(*g, I(a, 0), I(a, 1), I(a, 2)); return Out{}; }},
    {"lob_table", [](const Args&) { Ball_buildLobTable(*g); return Out{}; }},
    {"flight_select", [](const Args& a) { Flight_selectSet(*g, I(a, 0)); return Out{}; }},
    {"find_flight_time", [](const Args& a) { return Out{Ball_findFlightTime(*g, I(a, 0), I(a, 1))}; }},
    {"solve_ground", [](const Args& a) {
         Vec3 o{};
         const int f = Ball_solveGroundPass(*g, V(a, 0), V(a, 3), I(a, 6), I(a, 7), o);
         return Out{f, o.x, o.y, o.z};
     }},
    {"solve_timed", [](const Args& a) {
         Vec3 o{};
         const int f = Ball_solveTimedFlight(*g, V(a, 0), V(a, 3), I(a, 6), I(a, 7), o);
         return Out{f, o.x, o.y, o.z};
     }},
    {"solve_lowarc", [](const Args& a) {
         Vec3 o{};
         const int f = Ball_solveFlightLowArc(*g, V(a, 0), V(a, 3), I(a, 6), I(a, 7), I(a, 8), o);
         return Out{f, o.x, o.y, o.z};
     }},
    {"solve_target", [](const Args& a) {
         Vec3 o{};
         const int f = Ball_solveFlightToTarget(*g, V(a, 0), V(a, 3), I(a, 6), I(a, 7), I(a, 8), I(a, 9), I(a, 10), o);
         return Out{f, o.x, o.y, o.z};
     }},
    {"match_init", [](const Args& a) { g->data = gData.get(); Match_init(*g, static_cast<std::uint32_t>(a.at(0))); return Out{}; }},
    {"start_period", [](const Args&) { Match_startPeriod(*g); return Out{}; }},
    {"decide_period", [](const Args&) { Match_decidePeriodOutcome(*g); return Out{}; }},
    {"comm_load", [](const Args&) { Commentary_matchLoad(*g); return Out{}; }},
    {"script_load_all", [](const Args&) { Script_loadAll(*g); return Out{}; }},
    {"train_start", [](const Args& a) { Training_start_46D420(*g, I(a, 0), I(a, 1), I(a, 2), I(a, 3), I(a, 4)); return Out{}; }},
    {"train_restart", [](const Args&) { Training_restart_46D570(*g); return Out{}; }},
    {"assign", [](const Args& a) { Input_assignController(*g, I(a, 0), I(a, 1), I(a, 2)); return Out{}; }},
    {"pad", [](const Args& a) { g->controllers.at(static_cast<std::size_t>(I(a, 0))).padBits = static_cast<std::uint32_t>(I(a, 1)); return Out{}; }},
    {"sim_advance", [](const Args& a) { Sim_advance(*g, I(a, 0), I(a, 1)); return Out{Match_periodResult(*g)}; }},
    {"clock_update", [](const Args&) { MatchClock_update(*g); return Out{}; }},
    {"check_ball_out", [](const Args&) { Rules_checkBallOut(*g); return Out{}; }},
};

} // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream ls(line);
        std::string cmd;
        if (!(ls >> cmd)) continue;
        try {
            if (cmd == "layout") {
                for (const Row& r : kRows) std::cout << r.name << ' ' << r.off << ' ' << r.size << ' ' << r.addr << ' ' << r.kind << '\n';
                std::cout << "end\n";
            } else if (cmd == "dump") {
                for (const Row& r : kRows) std::cout << r.name << ' ' << hexOf(r) << '\n';
                std::cout << "end\n";
            } else if (cmd == "load") {
                std::string name, hex;
                ls >> name >> hex;
                bool found = false;
                for (const Row& r : kRows)
                    if (name == r.name) { loadHex(r, hex); found = true; }
                std::cout << (found ? "ok" : "error unknown field") << '\n';
            } else if (cmd == "load_data") { // load_data <gameDir> <home> <away>
                std::string dir;
                std::size_t h = 0, a = 0;
                ls >> dir >> h >> a;
                const auto db = loadFcdb(dir);
                gData = std::make_unique<MatchData>();
                gData->sheets[0] = makeTeamSheet(db, h);
                gData->sheets[1] = makeTeamSheet(db, a);
                if (!loadFormationTables(*gData, dir) || !loadMatchAnimData(*gData, dir)) throw std::runtime_error("load");
                g->data = gData.get();
                std::cout << gData->sheets[0].squad.size() << ' ' << gData->sheets[1].squad.size() << '\n';
            } else if (cmd == "fe_team") { // fe_team <t>: expanded team record at *(0x65EF58) (FE 0x4ABE84);
                int t = 0;                   // only byte +0x6F is read by the simulation (0x451348)
                ls >> t;
                World tmp;
                tmp.data = gData.get();
                unsigned char b[0x100] = {};
                b[0x6f] = static_cast<unsigned char>(Team_dbByte6f(tmp, t));
                std::cout << hexBytes(b, sizeof b) << '\n';
            } else if (cmd == "fe_blk" || cmd == "fe_db_tactics") { // FE tactics block (0x178) at *(0x65EF5C)
                int t = 0;
                ls >> t;
                World tmp;
                tmp.data = gData.get();
                Team_buildTacticsBlock(tmp, t);
                if (cmd == "fe_db_tactics") selectDbTactics(tmp.teams[t], gData->sheets[t], t);
                std::cout << hexBytes(tmp.teams[t].blk, sizeof tmp.teams[t].blk) << '\n';
            } else if (cmd == "fe_dbp") { // fe_dbp <t> <squad>: expanded DB player (0x3E) at 0x65EF60[t*0x4D+i]
                int t = 0, i = 0;
                ls >> t >> i;
                World tmp;
                tmp.data = gData.get();
                unsigned char b[0x3e];
                for (int k = 0; k < 0x3e; ++k) b[k] = Player_dbByte(tmp, t, i, k);
                const std::uint16_t id = gData->sheets[t].squad.at(i).id; // 0x49E9C9: expanded player +0
                std::memcpy(b, &id, sizeof id);
                std::cout << hexBytes(b, sizeof b) << '\n';
            } else if (cmd == "reset") {
                g = std::make_unique<World>();
                std::cout << "ok\n";
            } else if (const auto it = kFns.find(cmd); it != kFns.end()) {
                Args a;
                std::string tok;
                while (ls >> tok) a.push_back(std::stoll(tok, nullptr, 0));
                const Out o = it->second(a);
                for (std::size_t i = 0; i < o.size(); ++i) std::cout << (i ? " " : "") << o[i];
                std::cout << '\n';
            } else {
                std::cout << "error unknown command " << cmd << '\n';
            }
        } catch (const std::exception& e) {
            std::cout << "error " << e.what() << '\n';
        }
        std::cout.flush();
    }
}
