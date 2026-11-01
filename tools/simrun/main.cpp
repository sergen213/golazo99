// f99-simrun: runs a full headless match of the reconstructed FIFA 99 simulation between two
// original database teams, printing events and (optionally) a state hash per tick.
//   f99-simrun [--game DIR] [--home N] [--away N] [--seed N] [--half IDX] [--speed N]
//              [--pitch N] [--mode N] [--hash] [--json out.json] [--inputs script.txt] [--max-ticks N]
// DIR defaults to $F99_GAME_DIR. Teams are FCDB team indices (see f99-dbexplorer --teams).
// Script lines: "<tick> <controller> <team> <pad-bits hex>" (pad bits as Input_readPadBits 0x4664F8).
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>

#include "f99/sim/sim.hpp"

namespace fs = std::filesystem;
using namespace f99::sim;

namespace {

struct ScriptEntry {
    int controller, team;
    std::uint32_t bits;
};

std::multimap<long, ScriptEntry> loadScript(const std::string& path) {
    std::multimap<long, ScriptEntry> m;
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open " + path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ls(line);
        long tick;
        ScriptEntry e{};
        ls >> tick >> e.controller >> e.team >> std::hex >> e.bits;
        if (ls) m.emplace(tick, e);
    }
    return m;
}

} // namespace

int main(int argc, char** argv) {
    try {
        const char* env = std::getenv("F99_GAME_DIR");
        fs::path game = env ? env : "";
        std::size_t home = 0, away = 1;
        std::uint32_t seed = 1;
        long maxTicks = 30 * 60 * 60 * 6; // safety cap: 6 h of game ticks
        bool hash = false;
        std::string jsonOut, script;
        Options opt;
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            auto next = [&] { if (i + 1 >= argc) throw std::runtime_error(a + " needs a value"); return std::string(argv[++i]); };
            if (a == "--game") game = next();
            else if (a == "--home") home = std::stoul(next());
            else if (a == "--away") away = std::stoul(next());
            else if (a == "--seed") seed = static_cast<std::uint32_t>(std::stoul(next(), nullptr, 0));
            else if (a == "--half") opt.halfLengthMinutes = kHalfLengthMinutes[std::stoi(next()) % 7];
            else if (a == "--speed") opt.gameSpeed = std::stoi(next());
            else if (a == "--pitch") opt.pitchSize = std::stoi(next());
            else if (a == "--mode") opt.gameMode = std::stoi(next());
            else if (a == "--hash") hash = true;
            else if (a == "--json") jsonOut = next();
            else if (a == "--inputs") script = next();
            else if (a == "--max-ticks") maxTicks = std::stol(next());
            else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
        }
        if (game.empty()) { std::fprintf(stderr, "set --game or F99_GAME_DIR\n"); return 2; }
        const auto db = loadFcdb(game);
        MatchData data;
        data.sheets[0] = makeTeamSheet(db, home);
        data.sheets[1] = makeTeamSheet(db, away);
        loadMatchTables(data, game);
        const auto inputs = script.empty() ? std::multimap<long, ScriptEntry>{} : loadScript(script);

        SimRunner run(data, opt, seed);
        std::size_t printed = 0;
        long tick = 0;
        auto flush = [&] {
            const auto& ev = run.world().events;
            for (; printed < ev.size(); ++printed) {
                const SimEvent& e = ev[printed];
                std::printf("%7u %-14.*s team=%2d player=%3d a=%d b=%d\n", e.frame, static_cast<int>(eventName(e.type).size()),
                            eventName(e.type).data(), e.team, e.player, e.a, e.b);
            }
        };
        while (tick < maxTicks) {
            for (auto [it, end] = inputs.equal_range(tick); it != end; ++it)
                setPadBits(run.world(), it->second.controller, it->second.team, it->second.bits);
            const bool more = run.tick();
            ++tick;
            flush();
            if (hash) std::printf("hash %ld %016llx\n", tick, static_cast<unsigned long long>(stateHash(run.world())));
            if (!more) break;
        }
        const MatchResult r = matchResult(run.world());
        std::printf("final %d-%d after %ld ticks (%d periods)%s\n", r.goals[0], r.goals[1], tick, run.periodIndex(),
                    run.finished() ? "" : " [not finished]");
        if (!jsonOut.empty()) {
            std::ofstream o(jsonOut);
            o << "{\"home\":" << home << ",\"away\":" << away << ",\"seed\":" << seed << ",\"ticks\":" << tick
              << ",\"score\":[" << r.goals[0] << ',' << r.goals[1] << "],\"finalHash\":\"" << std::hex
              << stateHash(run.world()) << std::dec << "\",\"events\":[";
            const auto& ev = run.world().events;
            for (std::size_t k = 0; k < ev.size(); ++k)
                o << (k ? ",\n" : "\n") << "{\"frame\":" << ev[k].frame << ",\"type\":\"" << eventName(ev[k].type)
                  << "\",\"team\":" << int(ev[k].team) << ",\"player\":" << int(ev[k].player) << ",\"a\":" << ev[k].a
                  << ",\"b\":" << ev[k].b << '}';
            o << "\n]}\n";
        }
        return run.finished() ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "f99-simrun: %s\n", e.what());
        return 1;
    }
}
