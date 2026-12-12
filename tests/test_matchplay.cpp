// Playable match glue (app/match_play): World -> MatchSnapshot mapping (render record FUN_004688CC /
// FUN_00504730), render-rate independent sim stepping (TickClock), result -> gameplay::ingestResult.
#include "check.hpp"
#include "vk_test.hpp"
#include "match_play.hpp"

#include "f99/gameplay/competition.hpp"
#include "f99/gameplay/game.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/formats/png.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <numbers>

using namespace f99;
using namespace f99::app;

namespace {

// Puts `from` at `to`: a symlink, or on Windows (symlinks need Developer Mode; hard links would share the CD files'
// read-only attribute, so the overlay could not be deleted) a writable copy.
void linkTree(const std::filesystem::path& from, const std::filesystem::path& to) {
    namespace fs = std::filesystem;
#ifdef _WIN32
    if (fs::is_directory(from)) {
        fs::create_directories(to);
        for (const auto& e : fs::directory_iterator(from)) linkTree(e.path(), to / e.path().filename());
        return;
    }
    fs::copy_file(from, to);
    fs::permissions(to, fs::perms::owner_write, fs::perm_options::add);
#else
    fs::create_symlink(from, to);
#endif
}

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
    w.time.totalFrames = 90;
    const auto s = snapshotOf(w, clips, base, humans);
    CHECK(s.effectsSeconds == 1.5);
    {
        // The simulation's ball spin reaches the snapshot with Jolt ball physics only (rad per 60 Hz frame -> rad/s).
        CHECK(!s.ball.spun);
        sim::World j = w;
        j.opt.ballPhysics = sim::BallPhysics::Jolt;
        j.ball.omega = {0x8000, -0x4000, 0x10000};
        const auto js = snapshotOf(j, clips, base, humans);
        CHECK(js.ball.spun && js.ball.spin == glm::vec3(30, -15, 60));
    }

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
    // The first two sub-tick frames at high refresh can share a 100 Hz HUD count.
    // Their effects still move with the player, without sampling the next input tick early.
    for (int hz : {120, 144, 240}) {
        TickClock clock;
        presentation::MatchSnapshot prev = s, cur = s;
        cur.effectsSeconds += 1.0 / 30;
        int ticks = 0, last = 0;
        double displayed = prev.effectsSeconds;
        for (int i = 1; i <= hz; ++i) {
            const int now = i * 1000 / hz;
            const int due = clock.advance(std::uint64_t(now - last));
            if (due) {
                prev = cur;
                cur.effectsSeconds += 1.0 / 30;
                ++ticks;
            }
            CHECK(ticks == now / 10 * 30 / 100);
            const auto sample = presentation::interpolate(prev, cur, std::min(clock.alpha(), 1.0f));
            CHECK(sample.effectsSeconds >= displayed && sample.effectsSeconds <= cur.effectsSeconds);
            if (now < 30) CHECK(sample.effectsSeconds > displayed);
            displayed = sample.effectsSeconds;
            last = now;
        }
        CHECK(std::abs(displayed - 2.5) < 1e-6);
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

void pauseRebind(const std::filesystem::path& root) {
    auto game = gameplay::Game::load(root);
    game.mode = gameplay::GameMode::Friendly;
    game.selection.sides[0].team = 110, game.selection.sides[1].team = 69;
    auto& table = game.selection.controllers;
    table.place(0, 0, 1, 0);
    table.place(1, 0, 1, 0);
    table.place(1, 2, 6, 1);
    table.apply(1, 1 | (4 << 10)); // remove client keyboard, leaving its pad in slot 1
    const auto setup = gameplay::makeMatchSetup(game);
    table.reset();
    table.restore(setup.controllers);
    CHECK(table.total == 2 && table.find(1, 2) == 1 && table.sideCount[0] == 1 && table.sideCount[1] == 1);
    MatchPlay match(root, setup, netBindings(setup.controllers));
    match.tick();
    match.setPad(1, 0x120);
    const auto tick = match.ticks();
    const auto& world = match.world();
    CHECK(world.controllers[0].player > 0 && world.controllers[0].player <= 11);
    CHECK(world.controllers[1].player > 11);

    table.place(0, 0, 1, 1);
    table.place(1, 2, 6, 0);
    match.rebindControllers(netBindings(table.bindings()));
    CHECK(match.ticks() == tick && match.humans().size() == 2);
    CHECK(world.teams[0].humans == 1 && world.teams[1].humans == 1);
    CHECK(world.controllers[0].player > 11 && world.controllers[0].devType == 1);
    CHECK(world.controllers[1].player > 0 && world.controllers[1].player <= 11 && world.controllers[1].devType == 0);
    CHECK(world.controllers[1].padBits == 0);
    for (int c = 0; c < 2; ++c) CHECK(world.players[std::size_t(world.controllers[c].player - 1)].ctrl == c + 1);

    table.reset();
    match.rebindControllers(netBindings(table.bindings()));
    CHECK(match.humans().empty() && world.teams[0].humans == 0 && world.teams[1].humans == 0);
    CHECK(world.controllers[0].player == 0 && world.controllers[1].player == 0);
    for (const auto& player : world.players) CHECK(player.ctrl == 0);
}

// Quick Start uses the default ground; a Friendly at Auxerre uses the midfield tunnel.
void walkouts(const std::filesystem::path& root) {
    auto g = gameplay::Game::load(root);
    g.mode = gameplay::GameMode::Friendly;
    const auto home = g.data.teamIndex(194);
    g.selection.sides[0].team = int(home), g.selection.sides[1].team = int(g.data.teamIndex(203));
    g.seed = 0x4242;
    VkTest t;
    for (bool side : {false, true}) {
        g.selection.stadium = side ? gameplay::homeStadiumCode(g.data, home) : 0;
        gameplay::startOneOffMatch(g);
        auto setup = gameplay::makeMatchSetup(g);
        glm::ivec3 firstEye{};
        bool variedRestart = false, variedStart = false;
        for (int i = 0; i < 7; ++i) {
            if (i >= 4) {
                gameplay::startOneOffMatch(g);
                setup = gameplay::makeMatchSetup(g);
            }
            MatchPlay m(root, setup, {{0, 0, 1}});
            m.attachRenderer(*t.r, presentation::CameraMode::Tele);
            const auto& w = m.world();
            CHECK(sim::Script_introSlot(w) == setup.previousIntro);
            for (const auto& entry : w.pitch.entryPos) {
                CHECK(entry[0] == (side ? 2364 : 2103));
                CHECK(entry[1] == 0 && entry[2] == (side ? 0 : -3169));
            }
            for (int tick = 0; tick < 40; ++tick) m.tick();
            CHECK(m.scriptView());
            const auto name = sim::Script_currentName(w);
            CHECK(name.starts_with(side ? "infrsid" : "infrcrn"));
            const auto eye = m.scriptCam().eye();
            if (i == 0) firstEye = eye;
            else if (i < 4) variedRestart |= eye != firstEye;
            else variedStart |= eye != firstEye;
            std::printf("%s seed %u eye %d %d %d\n", name.c_str(), setup.seed, eye.x, eye.y, eye.z);
            const char* dir = std::getenv("F99_SHOT_DIR");
            const auto shot = t.r->renderOffscreen(m.frame(1.0f, false), 640, 480);
            // PUTEAMS: khaki title bar, Auxerre blue over Arsenal red, both with white outer stripes.
            CHECK(near(pixel(shot, 242, 386), 164, 161, 135, 9));
            CHECK(near(pixel(shot, 64, 423), 37, 36, 110, 9));
            CHECK(near(pixel(shot, 64, 447), 184, 33, 46, 9));
            CHECK(near(pixel(shot, 53, 423), 255, 255, 255, 9));
            if (dir) {
                const auto png = formats::encodePng(shot.width, shot.height, shot.rgba);
                std::ofstream(std::filesystem::path(dir) / ((side ? "side" : "corner") + std::to_string(i) + ".png"), std::ios::binary)
                    .write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
            }
            if (i == 0) {
                while (m.ticks() < 170) m.tick();
                const auto after = t.r->renderOffscreen(m.frame(1.0f, false), 640, 480);
                CHECK(pixel(after, 64, 423) != pixel(shot, 64, 423));
            }
            if (i < 3) {
                const auto seed = setup.seed;
                setup.restart(w);
                CHECK(setup.seed == seed + 12 && setup.previousIntro != 0);
            }
        }
        CHECK(variedRestart && variedStart);
    }
    t.finish();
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

// Arrow keys move the controlled player in screen directions (pad orientation 0x42E660 -> 0x45A448, remap
// 0x580D8E): up = camera forward, right = screen right, for a human on either side. The Tele camera's
// hard-wired orientation 1 agrees with the yaw the port's Tele camera really has.
void screenDirections(const std::filesystem::path& root) {
    gameplay::Game g = gameplay::Game::load(root);
    g.mode = gameplay::GameMode::Friendly;
    g.selection.sides[0].team = 110, g.selection.sides[1].team = 69;
    g.seed = 0x1234;
    const auto setup = gameplay::makeMatchSetup(g);
    constexpr std::uint32_t kArrow[4] = {1, 2, 4, 8}; // up, down, right, left (key table 0x57E188)
    for (int side : {0, 1}) {
        MatchPlay m(root, setup, {{0, side, 1}});
        audio::match::SessionStatics session;
        m.setAudioSession(session);
        presentation::MatchCamera cam;
        cam.setMode(presentation::CameraMode::Tele);
        presentation::MatchSnapshot base;
        const ClipMap clips;
        cam.tick(snapshotOf(m.world(), clips, base, m.humans()), 0);
        auto step = [&](std::uint32_t pad) {
            m.setPad(0, pad);
            m.tick();
            cam.tick(snapshotOf(m.world(), clips, base, m.humans()), 2);
        };
        for (int t = 0; t < 200; ++t) step(0); // kick-off sequence
        CHECK(cam.exeMode() == 0 && presentation::padOrientation(3, cam.yaw()) == presentation::padOrientation(0, cam.yaw()));
        // Every orientation the generic branch yields, every arrow: the sim's direction is the screen direction.
        for (int yaw : {0, 0x3000, 0x4000, 0x7000, 0x8000, 0xC000, 0xF000}) {
            const double a = yaw * std::numbers::pi / 0x8000;
            const double fx = -std::sin(a), fz = std::cos(a); // presentation::cameraForward, pitch 0
            const double ex[4] = {fx, -fx, fz, -fz}, ez[4] = {fz, -fz, -fx, fx};
            for (int i = 0; i < 4; ++i) {
                step(kArrow[i] | std::uint32_t(presentation::padOrientation(3, yaw)) << 14);
                const sim::ControllerState& c = m.world().controllers[0];
                CHECK(c.dirX * ex[i] + c.dirZ * ez[i] > 0.7);
            }
        }
        // In open play (phase 9) of each half, holding "up" with the live orientation moves the controlled
        // player into the screen (the teams change ends, the Tele camera does not).
        for (int half : {0, 1}) {
            for (long t = 0; t < 30 * 60 * 30 && (m.world().match.phase != 9 || m.world().match.periodIndex != half) && !m.finished(); ++t)
                step(t % 60 < 2 ? 0x20 : 0);
            CHECK(m.world().match.phase == 9 && m.world().match.periodIndex == half);
            const double a = cam.yaw() * std::numbers::pi / 0x8000;
            double dx = 0, dz = 0;
            int pid = m.world().controllers[0].player - 1;
            sim::Vec3 last = m.world().players[std::size_t(pid)].posI;
            for (int t = 0; t < 90; ++t) {
                step(1 | m.padOrientation());
                const int now = m.world().controllers[0].player - 1;
                const sim::Vec3 p = m.world().players[std::size_t(now)].posI;
                if (now == pid) dx += p.x - last.x, dz += p.z - last.z;
                pid = now, last = p;
            }
            const double len = std::hypot(dx, dz);
            std::printf("side %d half %d: tele yaw %#x, up moved (%.0f, %.0f)\n", side, half, cam.yaw(), dx, dz);
            CHECK(len > 100 && (-std::sin(a) * dx + std::cos(a) * dz) > 0.7 * len);
        }
    }
}

// Keyboard R / F (pad bits 0x800000 / 0x400000, read by 0x4E0E24 for device type 1 only): on the ball, R starts
// the 1-2 off-ball run (action 0x2B 0x4E2488: control moves to the runner, team +0x1B8 = runner) and F the 1-2
// pass back (action 0x2A 0x4E2684: team +0x1B8 = the passer, pass kick).
void oneTwoKeys(const std::filesystem::path& root) {
    gameplay::Game g = gameplay::Game::load(root);
    g.mode = gameplay::GameMode::Friendly;
    g.selection.sides[0].team = 110, g.selection.sides[1].team = 69;
    g.seed = 0x1234;
    const auto setup = gameplay::makeMatchSetup(g);
    for (std::uint32_t key : {0x800000u, 0x400000u}) {
        MatchPlay m(root, setup, {{0, 0, 1}});
        audio::match::SessionStatics session;
        m.setAudioSession(session);
        const sim::World& w = m.world();
        auto onBall = [&] {
            const int pid = w.ball.possessor;
            // The keeper can win the first possession, but uses distribution controls instead of 1-2.
            return w.match.phase == 9 && pid >= 0 && pid == w.controllers[0].player - 1 && w.players[pid].slot != 0;
        };
        for (long t = 0; t < 30 * 60 * 10 && !onBall(); ++t) m.setPad(0, t % 60 < 2 ? 0x20 : 0), m.tick();
        CHECK(onBall());
        const int pid = w.controllers[0].player - 1;
        // Hold the arrow (orientation 1: up -x, down +x, right +z, left -z) pointing at the nearest team-mate,
        // the direction the receiver search 0x4BD4B8 looks in.
        const sim::Vec3 o = w.players[std::size_t(pid)].posI;
        int best = -1;
        for (int i = 1; i < 11; ++i)
            if (i != pid && (best < 0 || std::hypot(w.players[i].posI.x - o.x, w.players[i].posI.z - o.z) <
                                             std::hypot(w.players[best].posI.x - o.x, w.players[best].posI.z - o.z)))
                best = i;
        const int dx = w.players[std::size_t(best)].posI.x - o.x, dz = w.players[std::size_t(best)].posI.z - o.z;
        const std::uint32_t arrow = std::abs(dx) > std::abs(dz) ? (dx < 0 ? 1 : 2) : (dz > 0 ? 4 : 8);
        m.setPad(0, key | arrow | m.padOrientation());
        for (int t = 0; t < 15 && w.teams[0].f1b8 < 0; ++t) m.tick(), m.setPad(0, arrow | m.padOrientation()); // a busy player queues it (0x4E3288)
        const int now = w.controllers[0].player - 1;
        std::printf("key %#x: player %d -> %d, team +0x1B8 %d\n", key, pid, now, w.teams[0].f1b8);
        if (key == 0x800000u) CHECK(now != pid && w.teams[0].f1b8 == now);
        else CHECK(w.teams[0].f1b8 == pid);
    }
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
            if (e.path().filename() != "DATA") linkTree(e.path(), o / e.path().filename());
        for (const auto& e : fs::directory_iterator(root / "DATA"))
            if (e.path().filename() != "AUDIO") linkTree(e.path(), o / "DATA" / e.path().filename());
        if (decisionData) {
            const fs::path a = root / "DATA" / "AUDIO", b = o / "DATA" / "AUDIO";
            fs::create_directories(b / "SPEECH"), fs::create_directories(b / "CRWD"), fs::create_directories(b / "CHANTS");
            for (const char* f : {"SPEECH.INF", "PLAYERS.OFF", "TEAMS.OFF", "STITCHED.OFF", "SPEECH.STR", "PLAYERS.STR", "TEAMS.STR", "STITCHED.STR"})
                linkTree(a / "SPEECH" / f, b / "SPEECH" / f);
            for (const char* f : {"CRWD.BIG", "COMO.BIG"}) linkTree(a / "CRWD" / f, b / "CRWD" / f);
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

// The pause menu's Weather row mid-match (MatchPlay::setSurface): the sim's surface follows and the rebuilt scene
// looks like a match that had that weather from kick-off (reference built with surface 3 from the start, same seed and
// tick), not like the clear one it replaced; no validation messages. Runs last: no Vulkan device skips (exit 77).
void weatherChange(const std::filesystem::path& root) {
    gameplay::Game g = gameplay::Game::load(root);
    g.mode = gameplay::GameMode::Friendly;
    g.selection.sides[0].team = 110, g.selection.sides[1].team = 69;
    g.seed = 0x77;
    auto setup = gameplay::makeMatchSetup(g);
    VkTest t;
    auto shot = [&](MatchPlay& m) { return t.r->renderOffscreen(m.frame(1.0f, false), 320, 240); };
    auto diff = [](const render::Image& a, const render::Image& b) {
        double d = 0;
        for (std::size_t i = 0; i < a.rgba.size(); ++i) d += std::abs(int(a.rgba[i]) - int(b.rgba[i]));
        return d / double(a.rgba.size());
    };
    setup.options.surfaceColumn = 3; // snow ("chrsw") from kick-off
    render::Image reference;
    {
        MatchPlay ref(root, setup, {});
        ref.attachRenderer(*t.r, presentation::CameraMode::Tele);
        for (int i = 0; i < 62; ++i) ref.tick();
        reference = shot(ref);
    }
    {
        setup.options.surfaceColumn = 0; // clear
        MatchPlay m(root, setup, {});
        m.attachRenderer(*t.r, presentation::CameraMode::Tele);
        for (int i = 0; i < 60; ++i) m.tick();
        const render::Image clear = shot(m);
        m.setSurface(3); // ball tables differ only on surface row 1 (0x581CBC), so the column is what counts
        CHECK(m.world().opt.surfaceColumn == 3 && m.surface() == 3);
        for (int i = 0; i < 2; ++i) m.tick();
        const render::Image snow = shot(m);
        const double toRef = diff(snow, reference), toClear = diff(snow, clear), clearRef = diff(clear, reference);
        std::printf("weather change: changed->reference %.1f, changed->clear %.1f, clear->reference %.1f\n", toRef, toClear, clearRef);
        CHECK(toRef * 2 < toClear && toRef * 2 < clearRef);
    }
    t.finish();
}

} // namespace

int main() {
    mapping();
    const auto root = gameDirOrSkip();
    ingestion(root);
    pauseRebind(root);
    determinism(root);
    screenDirections(root);
    oneTwoKeys(root);
    audioIndependence(root);
    fullMatch(root);
    trophyMatch(root);
    walkouts(root);
    weatherChange(root);
    return 0;
}
