// f99-simrun: runs a full headless match of the reconstructed FIFA 99 simulation between two
// original database teams and writes the event log, the final score and optionally a state hash
// per tick.
//   f99-simrun [--game DIR] [--home N] [--away N] [--seed N] [--half-minutes M] [--speed N]
//              [--pitch N] [--mode N] [--tie-break N] [--json out.json] [--hashes out.txt] [--input script.txt]
//              [--max-ticks N] [--quiet] [--trace N] [--drill TYPE,N0,N1,K0,K1]
// --drill sets training mode (gameMode 1) and starts that drill (SimRunner::startTrainingDrill).
// DIR defaults to $F99_GAME_DIR. Teams are FCDB team indices (see f99-dbexplorer --teams).
// --half-minutes must be one of the front-end choices 4 6 8 10 20 45 120 (0x44E330).
// Input script (human pads, one controller per human; AI plays every unbound side):
//   bind <controller> <team 0|1> <device type 0..8>      Input_assignController 0x4554C0 at match start
//   <tick> <controller> <pad word hex>                  ControllerState::padBits from that tick on
// Pad word bits as Input_readPadBits 0x4664F8 (docs/INPUT.md): 1 up 2 down 4 right 8 left, 0x10 lob,
// 0x20 pass, 0x40 shoot, 0x100 sprint, ...
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "f99/sim/sim.hpp"

namespace fs = std::filesystem;
using namespace f99::sim;

namespace {

struct Script {
    std::vector<HumanBinding> binds;
    std::multimap<long, std::pair<int, std::uint32_t>> pads; // tick -> {controller, pad word}
};

Script loadScript(const std::string& path) {
    Script s;
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        if (const auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ls(line);
        std::string first;
        if (!(ls >> first)) continue;
        if (first == "bind") {
            HumanBinding b;
            if (!(ls >> b.controller >> b.team >> b.devType) || b.controller < 0 || b.controller >= kMaxControllers ||
                b.devType < 0 || b.devType > 8)
                throw std::runtime_error(path + ":" + std::to_string(lineNo) + ": bad bind line");
            s.binds.push_back(b);
            continue;
        }
        int c = 0;
        std::uint32_t bits = 0;
        const long tick = std::stol(first);
        if (!(ls >> c >> std::hex >> bits) || c < 0 || c >= kMaxControllers || tick < 0)
            throw std::runtime_error(path + ":" + std::to_string(lineNo) + ": bad pad line");
        s.pads.emplace(tick, std::pair{c, bits});
    }
    return s;
}

std::string jsonString(std::string_view s) {
    std::string o = "\"";
    for (const char ch : s) {
        if (ch == '"' || ch == '\\') o += '\\';
        if (static_cast<unsigned char>(ch) < 0x20) continue;
        o += ch;
    }
    return o + '"';
}

} // namespace

int main(int argc, char** argv) {
    try {
        const char* env = std::getenv("F99_GAME_DIR");
        fs::path game = env ? env : "";
        std::size_t home = 0, away = 1;
        std::uint32_t seed = 1;
        long maxTicks = 30L * 60 * 60 * 6; // safety cap: 6 h of game ticks
        long traceEvery = 0;
        bool quiet = false;
        int drill[6] = {}; // type, n0, n1, k0, k1, set
        std::string jsonOut, hashOut, scriptPath;
        Options opt;
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            auto next = [&] {
                if (i + 1 >= argc) throw std::runtime_error(a + " needs a value");
                return std::string(argv[++i]);
            };
            if (a == "--game") game = next();
            else if (a == "--home") home = std::stoul(next());
            else if (a == "--away") away = std::stoul(next());
            else if (a == "--seed") seed = static_cast<std::uint32_t>(std::stoul(next(), nullptr, 0));
            else if (a == "--half-minutes") {
                const int m = std::stoi(next());
                if (std::find(std::begin(kHalfLengthMinutes), std::end(kHalfLengthMinutes), m) == std::end(kHalfLengthMinutes))
                    throw std::runtime_error("--half-minutes must be 4, 6, 8, 10, 20, 45 or 120");
                opt.halfLengthMinutes = m;
            }
            else if (a == "--speed") opt.gameSpeed = std::stoi(next());
            else if (a == "--pitch") opt.pitchSize = std::stoi(next());
            else if (a == "--mode") opt.gameMode = std::stoi(next());
            else if (a == "--tie-break") opt.tieBreak = std::stoi(next()); // 0x65EEEC: != 0 extra time + shoot-out
            else if (a == "--drill") {
                if (std::sscanf(next().c_str(), "%d,%d,%d,%d,%d", &drill[0], &drill[1], &drill[2], &drill[3], &drill[4]) != 5)
                    throw std::runtime_error("--drill takes TYPE,N0,N1,K0,K1");
                opt.gameMode = 1;
                drill[5] = 1;
            }
            else if (a == "--json") jsonOut = next();
            else if (a == "--hashes") hashOut = next();
            else if (a == "--input") scriptPath = next();
            else if (a == "--max-ticks") maxTicks = std::stol(next());
            else if (a == "--quiet") quiet = true;
            else if (a == "--trace") traceEvery = std::stol(next());
            else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
        }
        if (game.empty()) { std::fprintf(stderr, "set --game or F99_GAME_DIR\n"); return 2; }
        opt.rules |= 0x10; // the match loader sets it (0x41085F): referee walks instead of warping

        const auto db = loadFcdb(game);
        if (home >= db.teams.size() || away >= db.teams.size()) throw std::runtime_error("team index out of range");
        MatchData data;
        data.sheets[0] = makeTeamSheet(db, home);
        data.sheets[1] = makeTeamSheet(db, away);
        if (!loadFormationTables(data, game)) throw std::runtime_error("cannot load GEN4TBLS.T");
        if (!loadMatchAnimData(data, game)) throw std::runtime_error("cannot load AISEQS.TBI / MOAI.VIV");
        const Script script = scriptPath.empty() ? Script{} : loadScript(scriptPath);

        SimRunner run(data, opt, seed, script.binds);
        if (drill[5] && !run.startTrainingDrill(drill[0], drill[1], drill[2], drill[3], drill[4]))
            throw std::runtime_error("--drill values out of range");
        std::ofstream hashes;
        if (!hashOut.empty()) {
            hashes.open(hashOut);
            if (!hashes) throw std::runtime_error("cannot write " + hashOut);
        }
        std::size_t printed = 0;
        long tick = 0;
        auto flush = [&] {
            const auto& ev = run.world().events;
            for (; printed < ev.size(); ++printed) {
                const SimEvent& e = ev[printed];
                if (quiet || e.type == EventType::Possession) continue;
                std::printf("%7u %-13.*s team=%2d player=%3d a=%d b=%d\n", e.frame, static_cast<int>(eventName(e.type).size()),
                            eventName(e.type).data(), e.team, e.player, e.a, e.b);
            }
        };
        while (tick < maxTicks) {
            for (auto [it, end] = script.pads.equal_range(tick); it != end; ++it)
                run.setPadBits(it->second.first, it->second.second);
            const bool more = run.tick();
            ++tick;
            flush();
            if (traceEvery > 0 && tick % traceEvery == 0) {
                const World& tw = run.world();
                const BallState& b = tw.ball;
                std::printf("trace t=%ld f=%d phase=%d status=%x seq=%d/%d sec=%d+%d ball=(%d,%d,%d) poss=%d lt=%d pw=%d/%d st:",
                            tick, tw.time.totalFrames, tw.match.phase, tw.match.status, tw.match.seqId, tw.match.seqStep,
                            tw.match.elapsedSec, tw.match.injurySec, b.posI.x, b.posI.y, b.posI.z,
                            b.possessor, b.lastToucher, tw.teams[0].possWinner, tw.teams[1].possWinner);
                for (int i = 0; i < kPlayers; ++i) std::printf(" %x.%d", tw.players[i].state, tw.players[i].stateSub2);
                std::printf("\n");
            }
            if (hashes) hashes << tick << ' ' << std::hex << stateHash(run.world()) << std::dec << '\n';
            if (!more) break;
        }
        const World& w = run.world();
        std::map<std::string_view, int> counts;
        for (const SimEvent& e : w.events) ++counts[eventName(e.type)];
        std::printf("final %d-%d after %ld ticks (%d periods)%s\n", w.match.score[0], w.match.score[1], tick,
                    run.periodIndex(), run.finished() ? "" : " [not finished]");
        for (const auto& [name, n] : counts) std::printf("  %-13.*s %d\n", static_cast<int>(name.size()), name.data(), n);

        if (!jsonOut.empty()) {
            std::ofstream o(jsonOut);
            if (!o) throw std::runtime_error("cannot write " + jsonOut);
            o << "{\"home\":{\"index\":" << home << ",\"id\":" << data.sheets[0].team.id
              << "},\"away\":{\"index\":" << away << ",\"id\":" << data.sheets[1].team.id
              << "},\"seed\":" << seed << ",\"halfMinutes\":" << opt.halfLengthMinutes << ",\"ticks\":" << tick
              << ",\"finished\":" << (run.finished() ? "true" : "false") << ",\"periods\":" << run.periodIndex()
              << ",\"score\":[" << w.match.score[0] << ',' << w.match.score[1] << "],\"finalHash\":\"" << std::hex
              << stateHash(w) << std::dec << "\",\"counts\":{";
            bool firstCount = true;
            for (const auto& [name, n] : counts) {
                o << (firstCount ? "" : ",") << jsonString(name) << ':' << n;
                firstCount = false;
            }
            o << "},\"events\":[";
            for (std::size_t k = 0; k < w.events.size(); ++k) {
                const SimEvent& e = w.events[k];
                o << (k ? ",\n" : "\n") << "{\"frame\":" << e.frame << ",\"type\":" << jsonString(eventName(e.type))
                  << ",\"team\":" << int(e.team) << ",\"player\":" << int(e.player) << ",\"a\":" << e.a << ",\"b\":" << e.b
                  << '}';
            }
            o << "\n]}\n";
        }
        return run.finished() || drill[5] ? 0 : 1; // training has no full time
    } catch (const std::exception& e) {
        std::fprintf(stderr, "f99-simrun: %s\n", e.what());
        return 1;
    }
}
