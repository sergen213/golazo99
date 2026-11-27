// AISCRIPT cut-scene engine (simulation/src/aiscript.cpp): every shipped script parses with the
// layout Script_register 0x4625E0 assumes, every clip name resolves in MOAI.VIV (0x45F53C), and a
// match with Cinemas on plays scenes deterministically.
#include "check.hpp"
#include "f99/sim/sim.hpp"

#include <cstdio>
#include <cstring>

using namespace f99::sim;

namespace {

int i16at(const std::vector<std::uint8_t>& b, std::size_t o) { return static_cast<std::int16_t>(b[o] | b[o + 1] << 8); }

struct RunResult {
    std::uint64_t hash = 0;
    int scenes = 0;
    int sounds = 0;
    int moved = 0;
};

RunResult runMatch(const MatchData& data) {
    Options opt;
    opt.rules = 0x40 | 0x10 | 3; // Cinemas + walking referee + bookings/offside
    opt.halfLengthMinutes = 4;
    SimRunner run(data, opt, 7);
    RunResult r;
    std::uint32_t lastScript = 0;
    std::size_t seen = 0;
    Vec3 before{};
    int focus = -1;
    for (long t = 0; t < 30L * 60 * 30 && run.tick(); ++t) {
        World& w = run.world();
        const std::uint32_t cur = Script_current(w);
        if (cur && cur != lastScript && (w.match.scriptState & 8)) {
            ++r.scenes;
            focus = 0;
            before = w.players[0].posI;
            std::fprintf(stderr, "scene %s at frame %u\n", Script_currentName(w).c_str(), w.time.totalFrames);
        }
        if (focus == 0 && !(w.match.scriptState & 8)) {
            const Vec3 a = w.players[0].posI;
            if (a.x != before.x || a.z != before.z) ++r.moved;
            focus = -1;
        }
        lastScript = (w.match.scriptState & 8) ? cur : 0;
        for (; seen < w.events.size(); ++seen)
            if (w.events[seen].type == EventType::ScriptSound) ++r.sounds;
        if (run.periodIndex() > 1 && r.scenes >= 3) break;
    }
    r.hash = stateHash(run.world()) ^ Script_hash(run.world());
    return r;
}

} // namespace

int main() {
    const auto game = gameDirOrSkip();
    MatchData data;
    const auto db = loadFcdb(game);
    data.sheets[0] = makeTeamSheet(db, 0);
    data.sheets[1] = makeTeamSheet(db, 1);
    CHECK(loadFormationTables(data, game));
    CHECK(loadMatchAnimData(data, game));
    const ScriptData& sd = data.script;
    CHECK(sd.table.size() == 139);

    int scripts = 0;
    for (const ScriptRecord& rec : sd.table) {
        const ScriptFile* f = sd.find(rec.sci);
        CHECK(f);
        const auto& b = f->bytes;
        CHECK(b.size() >= 0x38);
        CHECK((b[0xc] | b[0xd] << 8) == 0x44); // version accepted by 0x4625E0
        const int sounds = i16at(b, 0x10), events = i16at(b, 0x12), actors = i16at(b, 0x14), cams = i16at(b, 0x16),
                  groups = i16at(b, 0x18), names = i16at(b, 0x1a);
        CHECK(cams >= 1 && groups >= 1 && groups <= 2);
        std::size_t o = 0x38;
        for (int i = 0; i < names; ++i, o += 0x14) {
            char n[11] = {};
            std::memcpy(n, &b[o + 8], 10);
            bool found = false;
            for (const AnimClip& c : data.anim.clips)
                if (c.loaded && strncasecmp(c.name.c_str(), n, 10) == 0) found = true;
            if (!found) std::fprintf(stderr, "%s: clip %s missing\n", rec.sci.c_str(), n);
            CHECK(found);
        }
        o += static_cast<std::size_t>(events) * 16;
        int counted = sounds;
        for (int i = 0; i < cams; ++i, o += 12) counted += i16at(b, o);
        int actorRows = 0;
        for (int i = 0; i < actors; ++i, o += 12) counted += i16at(b, o);
        for (int i = 0; i < groups; ++i, o += 8) actorRows += b[o + 1];
        CHECK(actorRows == actors);
        for (int i = 0; i < 2; ++i, o += 12) counted += std::max(0, i16at(b, o));
        CHECK(o == b.size());
        CHECK(counted == events);
        ++scripts;
    }
    CHECK(scripts == 139);

    const RunResult a = runMatch(data), b = runMatch(data);
    std::fprintf(stderr, "scenes %d sounds %d moved %d hash %016llx\n", a.scenes, a.sounds, a.moved,
                 static_cast<unsigned long long>(a.hash));
    CHECK(a.scenes >= 2);
    CHECK(a.hash == b.hash && a.scenes == b.scenes && a.sounds == b.sounds);
    return 0;
}
