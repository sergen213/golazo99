// Playable match glue (app/match_play): World -> MatchSnapshot mapping (render record FUN_004688CC /
// FUN_00504730), render-rate independent sim stepping (TickClock), result -> gameplay::ingestResult.
#include "check.hpp"
#include "match_play.hpp"

#include "f99/gameplay/competition.hpp"
#include "f99/gameplay/game.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace f99;
using namespace f99::app;

namespace {

void mapping() {
    sim::World w;
    sim::MatchData data;
    for (int t = 0; t < 2; ++t) {
        data.sheets[t].team.id = std::uint16_t(500 + t);
        for (int i = 0; i < 11; ++i) {
            formats::FcdbPlayer p;
            p.id = std::uint16_t(1000 + t * 100 + i);
            data.sheets[t].squad.push_back(p);
        }
    }
    w.data = &data;
    for (int t = 0; t < 2; ++t) {
        auto& T = w.teams[std::size_t(t)];
        T.side = t;
        T.playerCount = t == 0 ? 11 : 10; // team 1 has had player 21 sent off
        for (int i = 0; i < 11; ++i) T.players[i] = t * 11 + i;
        for (int i = 0; i < 11; ++i) {
            auto& P = w.players[std::size_t(t * 11 + i)];
            P.team = t, P.index = i, P.slot = i, P.dbPlayer = i;
        }
    }
    auto& p3 = w.players[3];
    p3.pos = {100 << 16, 0, -200 << 16};
    p3.anim.inst = 1;
    auto& a = w.anim.inst[0];
    a.clip = 5, a.time = 0x300, a.flags = 1 | 4, a.angle = 0x523; // angle wraps to 0x123
    w.players[4].pos = {33000 << 16, 0, 0};                     // out of range -> parked at 0x7D10
    w.players[sim::kReferee].pos = {-450 << 16, 0, 180 << 16};
    w.ball.posI = {12, 5, -34};
    w.ball.rollPhase = 6, w.ball.heading = 0x500, w.ball.possessor = 3;
    w.match.score[0] = 2, w.match.score[1] = 1;
    w.match.periodIndex = 1;
    w.controllers[0].player = 4;
    ClipMap clips(10, kNoClip);
    clips[5] = 42;
    presentation::MatchSnapshot base;
    base.hud.teamNames = {"HOME", "AWAY"};
    const sim::HumanBinding humans[1] = {{0, 0, 0}};
    const auto s = snapshotOf(w, clips, base, humans);

    const auto& v = s.players[3];
    CHECK(v.visible && v.pos == glm::vec3(100, 0, -200));
    CHECK(v.clip == 42 && std::abs(v.clipTime - 3.0f) < 1e-6f && v.mirror && v.facing == float(0x123));
    CHECK(v.team == 0 && v.role == presentation::Role::Outfield && s.players[0].role == presentation::Role::Goalkeeper);
    CHECK(s.players[4].pos == glm::vec3(0x7D10, 0, 0x7D10));
    CHECK(!s.players[21].visible && s.players[20].visible && s.players[20].team == 1);
    CHECK(s.players[0].clip == 0 && s.players[0].clipTime == 0); // no instance: zero record block 0x58E960
    CHECK(s.officialCount == 1 && s.officials[0].role == presentation::Role::Referee && s.officials[0].pos == glm::vec3(-450, 0, 180));
    CHECK(s.ball.pos == glm::vec3(12, 5, -34) && s.ball.rollPhase == 2 && s.ball.heading == float(0x100) && s.possessor == 3);
    CHECK(s.attackDir[0] == 1 && s.attackDir[1] == -1);
    CHECK(s.hud.score[0] == 2 && s.hud.score[1] == 1 && s.hud.period == 1 && s.hud.controlled[0] == 3 && s.hud.controlled[1] == -1);
    CHECK(s.hud.teamNames[1] == "AWAY");
    // A clip missing from MOAI.VIV cannot be posed.
    a.clip = 6;
    CHECK(!snapshotOf(w, clips, base, humans).players[3].visible);
    a.clip = 5;
    // Radar_draw 0x417751..0x4177A8 exits.
    CHECK(!snapshotOf(w, clips, base, humans).hud.radarBlocked);
    w.match.status = 8;
    CHECK(snapshotOf(w, clips, base, humans).hud.radarBlocked);
    w.match.status = 0, w.match.phase = 10;
    CHECK(!snapshotOf(w, clips, base, humans).hud.radarBlocked); // phase 10 only with a card shown
    w.match.card = 1;
    CHECK(snapshotOf(w, clips, base, humans).hud.radarBlocked);
    w.match.card = 0, w.match.phase = 0, w.opt.gameMode = 1, w.match.trainDrill = 3;
    CHECK(snapshotOf(w, clips, base, humans).hud.radarBlocked);
    w.match.trainDrill = 2;
    CHECK(!snapshotOf(w, clips, base, humans).hud.radarBlocked);
    w.opt.gameMode = 0, w.match.trainDrill = 0;

    // Setup mapping: stadium records 0x57C688, "ddnn" time of day, Training forces record 0x13.
    CHECK(stadiumDir(1) == "MANC" && stadiumDir(11) == "PARI" && stadiumDir(19) == "PRAC" && stadiumDir(99) == "GEN1");
    gameplay::MatchSetup ms;
    ms.stadium = 3, ms.timeOfDay = 2, ms.options.surfaceColumn = 4, ms.teams = {7, 8};
    auto ps = presentationSetup(ms);
    CHECK(ps.stadium == "MILA" && ps.time == presentation::TimeOfDay::Night && ps.pitch == presentation::Pitch::W && ps.teamIndex[1] == 8);
    ms.timeOfDay = 1, ms.mode = 5;
    ps = presentationSetup(ms);
    CHECK(ps.stadium == "PRAC" && ps.time == presentation::TimeOfDay::Day);

    // Result from the event stream (FCDB ids via dbPlayer -> sheet squad).
    using T = sim::EventType;
    w.emit(T::PeriodStart, 0, -1, 0, 0);
    w.emit(T::Goal, 0, 9, 1234, 0);
    w.emit(T::YellowCard, 1, 15, 0, 0);
    w.emit(T::OwnGoal, 1, 13, 2000, 0);
    w.emit(T::PeriodStart, 1, -1, 2, 2);
    w.emit(T::RedCard, 1, 15, 0, 1);
    const auto r = resultOf(w);
    CHECK(r.goals[0] == 2 && r.goals[1] == 1 && r.extraTime && !r.goldenGoal);
    CHECK(r.scorers.size() == 2 && r.scorers[0].playerId == 1009 && r.scorers[0].gameSeconds == 1234 && !r.scorers[0].ownGoal);
    CHECK(r.scorers[1].ownGoal && r.scorers[1].playerId == 1102 && r.scorers[1].side == 1);
    CHECK(r.cards.size() == 2 && r.cards[0].playerId == 1104 && !r.cards[0].red && r.cards[1].red);

    // TickClock: 30 ticks per second whatever the frame period (100 Hz timer quantisation of 0x41B704).
    for (int ms : {7, 16, 33, 50, 500}) {
        TickClock c;
        int n = 0;
        for (int t = 0; t < 3000; t += ms) n += c.advance(std::uint64_t(ms));
        const int elapsed = (3000 / ms + (3000 % ms ? 1 : 0)) * ms;
        CHECK(n == elapsed / 10 * 30 / 100);
    }
    {
        TickClock c; // 0x41B764 runs the whole backlog after a stall: 10 s = 300 ticks at once
        CHECK(c.advance(10'000) == 300 && c.advance(33) == 0 && c.advance(6) == 0 && c.advance(1) == 1);
    }
}

// Ingestion: a competition human match receives the score and the scorer's stats.
void ingestion(const std::filesystem::path& root) {
    gameplay::Game g = gameplay::Game::load(root);
    std::uint16_t human[1] = {79};
    g.competition.create(g, gameplay::CompetitionSetup::make(19, human, {1, 2, 3, 4, 5, 6}));
    g.competition.advance(g);
    const gameplay::CompetitionMatch* cm = g.competition.currentMatch();
    CHECK(cm && cm->user && !cm->played);
    const auto idx = cm->index;
    gameplay::MatchSetup s;
    s.teams = {std::int32_t(g.data.teamIndex(cm->home)), std::int32_t(g.data.teamIndex(cm->away))};
    s.competitionFixture = idx;
    const auto& roster = g.data.db.teams[std::size_t(s.teams[0])].roster;
    CHECK(!roster.empty());
    gameplay::MatchResult r;
    r.goals = {3, 1};
    r.scorers.push_back({0, std::int32_t(roster[0]), 600, false, false});
    g.competition.beforeUserMatch(g);
    gameplay::ingestResult(g, s, r);
    const auto m = g.competition.match(idx);
    CHECK(m.played && m.homeGoals == 3 && m.awayGoals == 1);
    CHECK(g.competition.playerStats(roster[0]).goals >= 1);
}

// Render-rate independence: the same pad script fed per tick gives the same sim state whatever the
// frame period driving the TickClock.
void determinism(const std::filesystem::path& root) {
    gameplay::Game g = gameplay::Game::load(root);
    g.mode = gameplay::GameMode::Friendly;
    g.selection.sides[0].team = 110, g.selection.sides[1].team = 69;
    g.selection.controllers.place(0, 0, 1, 0);
    g.seed = 0x1234;
    const auto setup = gameplay::makeMatchSetup(g);
    constexpr long kTicks = 1800; // 60 s of game time
    auto pad = [](long t) -> std::uint32_t { // run up-right, tap pass / shoot now and then
        std::uint32_t b = (t / 90) % 2 ? 1 | 4 : 1 | 8;
        if (t % 120 < 3) b |= 0x20;
        if (t % 400 < 2) b |= 0x40;
        return b;
    };
    std::vector<std::uint64_t> hashes;
    for (int ms : {7, 16, 33, 50}) {
        MatchPlay m(root, setup, {{0, 0, 0}});
        audio::match::SessionStatics session; // equal runs need equal process statics (0x582E44..)
        m.setAudioSession(session);
        const sim::Vec3 ball0 = m.world().ball.posI;
        TickClock c;
        while (m.ticks() < kTicks && !m.finished())
            for (int n = c.advance(std::uint64_t(ms)); n > 0 && m.ticks() < kTicks; --n) {
                m.setPad(0, pad(m.ticks()));
                m.tick();
            }
        hashes.push_back(sim::stateHash(m.world()));
        std::printf("frame %2d ms: %ld ticks, hash %016llx, %zu events, ball %d,%d\n", ms, m.ticks(), static_cast<unsigned long long>(hashes.back()),
                    m.world().events.size(), m.world().ball.posI.x, m.world().ball.posI.z);
        // a goal puts the ball back on the centre spot for the kick-off, so "moved" also holds after one
        const sim::World& w = m.world();
        CHECK(m.ticks() == kTicks && (!(w.ball.posI == ball0) || w.match.score[0] + w.match.score[1] > 0) && !w.events.empty());
    }
    for (auto h : hashes) CHECK(h == hashes[0]);
}

// A real 4-minute-half match with a bound human runs to full time; its result (score, FCDB scorer
// ids) is folded into a competition fixture by gameplay::ingestResult.
void fullMatch(const std::filesystem::path& root) {
    gameplay::Game g = gameplay::Game::load(root);
    std::uint16_t human[1] = {79};
    g.competition.create(g, gameplay::CompetitionSetup::make(19, human, {1, 2, 3, 4, 5, 6}));
    g.competition.advance(g);
    const gameplay::CompetitionMatch* cm = g.competition.currentMatch();
    CHECK(cm && cm->user);
    const auto idx = cm->index;
    g.mode = gameplay::GameMode::Friendly;
    g.selection.sides[0].team = std::int32_t(g.data.teamIndex(cm->home));
    g.selection.sides[1].team = std::int32_t(g.data.teamIndex(cm->away));
    g.selection.controllers.place(0, 0, 1, 0);
    g.seed = 0x1234;
    auto setup = gameplay::makeMatchSetup(g);
    setup.competitionFixture = idx;
    MatchPlay m(root, setup, {{0, 0, 0}});
    audio::match::SessionStatics session;
    m.setAudioSession(session);
    while (!m.finished() && m.ticks() < 60 * 30 * 60) {
        m.setPad(0, (m.ticks() / 90) % 2 ? 1 | 4 : 2 | 8);
        m.tick();
    }
    CHECK(m.finished());
    const auto r = m.result();
    std::printf("full match: %ld ticks, %d-%d, %zu scorers\n", m.ticks(), r.goals[0], r.goals[1], r.scorers.size());
    // Period-end commentary reaches the cue timeline: the half-time line 0x46C704 (table 0x46AEF0 groups 0x183..0x198)
    // and the full-time summary 0x46CAA0 (tables 0x46AF80 / 0x46AFC8: 0x1AD..0x1C2), parked by the 0x667368 deferral
    // and spoken when the AI-script runner flushes it (0x504348).
    int half = 0, full = 0;
    for (const auto& e : m.director()->timeline()) {
        if (e.cue != audio::match::Cue::Speech || e.frag.src != audio::match::Src::Phrase) continue;
        const int gr = e.frag.group;
        if (gr >= 0x183 && gr <= 0x198) ++half;
        if (gr >= 0x1AD && gr <= 0x1C2) ++full;
        if ((gr >= 0x183 && gr <= 0x198) || (gr >= 0xCC && gr <= 0xE1) || (gr >= 0x1AD && gr <= 0x1C2) || (gr >= 0xA0 && gr <= 0xB5))
            std::printf("  period-end line %#x at frame %u\n", gr, e.frame);
    }
    CHECK(half > 0 && full > 0);
    CHECK(int(r.scorers.size()) == r.goals[0] + r.goals[1]);
    for (const auto& e : r.scorers) CHECK(e.playerId > 0 && g.data.playerIndex(std::uint16_t(e.playerId)) != std::size_t(-1));
    g.competition.beforeUserMatch(g);
    gameplay::ingestResult(g, setup, r);
    const auto cmatch = g.competition.match(idx);
    CHECK(cmatch.played && cmatch.homeGoals == r.goals[0] && cmatch.awayGoals == r.goals[1]);
}

// Trophy presentation end to end: a finished league with a human champion -> 0x4AF7C0 / 0x4AAAA8 (type 0x17) ->
// the load screen's setup (trophy team on both sides, presentation 1 / result 2, no fixture) runs in MatchPlay.
void trophyMatch(const std::filesystem::path& root) {
    for (std::uint32_t seed = 1; seed <= 40; ++seed) {
        gameplay::Game g = gameplay::Game::load(root);
        std::uint16_t human[3] = {79, 100, 148};
        g.competition.create(g, gameplay::CompetitionSetup::make(19, human, {seed, 2, 3, 4, 5, 6}));
        g.competition.advance(g);
        for (int i = 0; i < 5000 && !g.competition.finished(); ++i) {
            if (g.competition.waitingForTable()) g.competition.continueAfterTable(g);
            else g.competition.simulateUserMatch(g), g.competition.advance(g);
        }
        g.mode = gameplay::GameMode(11), g.trophyState = 1;
        if (!g.competition.trophyCheck(g)) continue;
        CHECK(g.competition.type() == 0x17 && g.trophyState == 2);
        const auto t = std::int32_t(g.data.teamIndex(g.trophyTeam));
        g.selection.sides[0].matchTeam = g.selection.sides[1].matchTeam = t; // SFLOAD 0x52DC2F
        g.selection.controllers.place(0, 0, 1, 0);
        g.seed = 0x1234;
        const auto setup = gameplay::makeMatchSetup(g);
        CHECK(setup.options.presentationMode == 1 && setup.options.presentationResult == 2 && setup.competitionFixture < 0);
        MatchPlay m(root, setup, {{0, 0, 0}});
        while (!m.finished() && m.ticks() < 60 * 30 * 20) m.tick();
        std::printf("trophy match (seed %u, team %u): %ld ticks, finished %d\n", seed, g.trophyTeam, m.ticks(), int(m.finished()));
        CHECK(m.ticks() > 0);
        return;
    }
    std::printf("trophy match: no human champion in 40 seeds\n");
}

// The audio Director is the sim's commentary sink (its rand2 draws decide sim state), so the state must not depend
// on the output: samples loaded (attachAudio) vs none (--no-audio), and an install without any sample data
// (decision files only: SPEECH.INF / *.OFF / .STR headers, CRWD.BIG / COMO.BIG, chant names), give one hash. An
// install without DATA/AUDIO at all still plays (empty tables; commentary-driven state may differ, as in the exe).
void audioIndependence(const std::filesystem::path& root) {
    namespace fs = std::filesystem;
    gameplay::Game g = gameplay::Game::load(root);
    g.mode = gameplay::GameMode::Friendly;
    g.selection.sides[0].team = 110, g.selection.sides[1].team = 69;
    g.selection.controllers.place(0, 0, 1, 0);
    g.seed = 0x1234;
    const auto setup = gameplay::makeMatchSetup(g);
    auto run = [&](const fs::path& dir, bool attach) {
        MatchPlay m(dir, setup, {{0, 0, 0}});
        audio::match::SessionStatics session;
        m.setAudioSession(session);
        if (attach) m.attachAudio(nullptr);
        while (m.ticks() < 3600 && !m.finished()) {
            m.setPad(0, (m.ticks() / 90) % 2 ? 1 | 4 : 2 | 8);
            m.tick();
        }
        return std::pair{sim::stateHash(m.world()), m.director()->timeline().size()};
    };
    // Overlay installs in a temp dir: everything linked except DATA/AUDIO.
    auto overlay = [&](const char* name, bool decisionData) {
        const fs::path o = fs::temp_directory_path() / name;
        fs::remove_all(o);
        fs::create_directories(o / "DATA");
        for (const auto& e : fs::directory_iterator(root))
            if (e.path().filename() != "DATA") fs::create_symlink(e.path(), o / e.path().filename());
        for (const auto& e : fs::directory_iterator(root / "DATA"))
            if (e.path().filename() != "AUDIO") fs::create_symlink(e.path(), o / "DATA" / e.path().filename());
        if (decisionData) {
            const fs::path a = root / "DATA" / "AUDIO", b = o / "DATA" / "AUDIO";
            fs::create_directories(b / "SPEECH"), fs::create_directories(b / "CRWD"), fs::create_directories(b / "CHANTS");
            for (const char* f : {"SPEECH.INF", "PLAYERS.OFF", "TEAMS.OFF", "STITCHED.OFF", "SPEECH.STR", "PLAYERS.STR", "TEAMS.STR", "STITCHED.STR"})
                fs::create_symlink(a / "SPEECH" / f, b / "SPEECH" / f);
            for (const char* f : {"CRWD.BIG", "COMO.BIG"}) fs::create_symlink(a / "CRWD" / f, b / "CRWD" / f);
            for (const auto& e : fs::directory_iterator(a / "CHANTS")) std::ofstream(b / "CHANTS" / e.path().filename()); // names only
        }
        return o;
    };
    const auto withAudio = run(root, true), noAudio = run(root, false);
    const auto noSamples = run(overlay("f99_test_nosamples", true), true);
    const auto noData = run(overlay("f99_test_noaudio", false), true);
    std::printf("audio independence: with %016llx (%zu cues), --no-audio %016llx, no samples %016llx, no DATA/AUDIO %016llx (%zu cues)\n",
                static_cast<unsigned long long>(withAudio.first), withAudio.second, static_cast<unsigned long long>(noAudio.first),
                static_cast<unsigned long long>(noSamples.first), static_cast<unsigned long long>(noData.first), noData.second);
    CHECK(withAudio == noAudio && withAudio == noSamples);
    fs::remove_all(fs::temp_directory_path() / "f99_test_nosamples");
    fs::remove_all(fs::temp_directory_path() / "f99_test_noaudio");
}

} // namespace

int main() {
    mapping();
    const auto root = gameDirOrSkip();
    ingestion(root);
    determinism(root);
    audioIndependence(root);
    fullMatch(root);
    trophyMatch(root);
    return 0;
}
