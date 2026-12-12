#include "match_play.hpp"
#include "frontend_art.hpp"
#include "graphics.hpp"

#include "f99/net/p2p.hpp"
#include "replay_record.hpp"
#include "input_map.hpp"
#include "menu_cursor.hpp"
#include "f99/sim/ball.hpp"

#include "f99/audio/mixer.hpp"
#include "f99/file.hpp"
#include "f99/formats/png.hpp"
#include "f99/gameplay/game.hpp"
#include "f99/gameplay/options.hpp"
#include "f99/gameplay/save.hpp"
#include "f99/input/input.hpp"
#include "f99/log.hpp"
#include "f99/perf/perf.hpp"
#include "f99/platform/window.hpp"
#include "f99/presentation/kits.hpp"
#include "f99/presentation/model.hpp"
#include "f99/ui/frontend.hpp"
#include "f99/ui/pause.hpp"
#include "f99/ui/hires.hpp"
#include "f99/ui/ui.hpp"

#include <AL/alc.h>
#include <AL/alext.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_vulkan.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <thread>
#include <format>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>

namespace f99::app {

namespace pr = presentation;

// ------------------------------------------------------------------------------------ setup mapping

std::string stadiumDir(int code) {
    // Name pointers of the 20 stadium records at 0x57C688 (stride 0x30), strings at 0x56CABC..0x56CB0C.
    static constexpr const char* kDirs[20] = {"GEN1", "MANC", "GEN6", "MILA", "GEN5", "GEN3", "MUNI", "GEN1", "GEN1", "GEN5",
                                              "GEN4", "PARI", "GEN3", "GEN4", "GEN1", "GEN2", "GEN3", "GEN2", "GEN2", "PRAC"};
    return kDirs[code >= 0 && code < 20 ? code : 0];
}

pr::MatchSetup presentationSetup(const gameplay::MatchSetup& s) {
    pr::MatchSetup p;
    // 0x41C3C8: Training (mode 1 in 0x65EEC8) forces record 0x13; FE mode 5 is Training.
    p.stadium = stadiumDir(s.mode == 5 ? 0x13 : s.stadium);
    p.time = (s.timeOfDay & 3) >= 2 ? pr::TimeOfDay::Night : pr::TimeOfDay::Day; // "ddnn"[0x65EF10]
    p.pitch = pr::Pitch(std::clamp(s.options.surfaceColumn, 0, 4));             // "chrsw"[0x65EED4]
    p.pitchSize = std::uint8_t(s.options.pitchSize);
    p.teamIndex = {s.teams[0], s.teams[1]};
    return p;
}

ClipMap makeClipMap(const sim::AnimData& anim, const pr::MatchScene& scene) {
    ClipMap m(anim.clips.size(), kNoClip);
    for (std::size_t i = 0; i < anim.clips.size(); ++i) {
        if (!anim.clips[i].loaded) continue;
        std::string name = anim.clips[i].name;
        for (auto& c : name) c = char(std::toupper(static_cast<unsigned char>(c)));
        try {
            m[i] = scene.clipIndex(name);
        } catch (const std::exception&) {
        }
    }
    return m;
}

// --------------------------------------------------------------------------------- World -> snapshot

namespace {

// FUN_004688CC: positions are pos (+0xBC, 16.16) >> 16; out-of-range objects are parked at 0x7D10.
glm::vec3 recordPos(const sim::Vec3& p) {
    int x = p.x >> 16, y = p.y >> 16, z = p.z >> 16;
    if (x > 32000 || x < -32000 || z > 32000 || z < -32000) x = z = 0x7D10;
    return {float(x), float(y), float(z)};
}

// FUN_00504730: the newest engine instance of the controller (head of ctl+0x10) gives the clip
// (name record +0x0A), mirror (+0x20 bit 0), time (+0x28) and base yaw (+0x50). The drawn pose is the
// exe's own (0x468220 -> sim::Anim_renderPose: cross-fades, head look, body scale).
void animOf(const sim::World& w, int pid, const ClipMap& clips, pr::PlayerView& v) {
    const sim::AnimCtl& ctl = w.players[std::size_t(pid)].anim;
    v.bodyScale = pid == sim::kReferee || !ctl.f50 ? 0x10000 : ctl.rateScale;
    sim::AnimPose pose;
    for (int k = 0; k < 2; ++k) {
        v.handFlags = sim::Anim_renderPose(w, pid, k == 1, pose);
        v.pose[std::size_t(k)] = pr::toExePose(pose);
    }
    v.hasPose = true;
    v.clip = 0, v.clipTime = 0, v.mirror = false; // no instance: the record is the zero block 0x58E960
    if (ctl.inst <= 0 || ctl.inst > sim::kAnimInstances) return;
    const sim::AnimInstance& a = w.anim.inst[std::size_t(ctl.inst - 1)];
    if (a.clip >= 0 && std::size_t(a.clip) < clips.size() && clips[std::size_t(a.clip)] != kNoClip) v.clip = clips[std::size_t(a.clip)];
    else v.visible = false; // clip not in MOAI.VIV: nothing the renderer could pose
    v.clipTime = float(a.time) / 256.0f; // 8.8 sim frames (60 Hz)
    v.mirror = (a.flags & 1) != 0;
    v.facing = float(a.angle & 0x3FF);
}

} // namespace

namespace {

glm::ivec3 iv(const sim::Vec3& v) { return {v.x, v.y, v.z}; }

} // namespace

// Camera director inputs (0x467A44 / 0x4679CC) from the simulation state.
pr::DirectorView directorViewOf(const sim::World& w) {
    pr::DirectorView d;
    d.valid = true;
    d.phase = w.match.phase, d.phaseTeam = w.match.phaseTeam, d.restartType = w.match.restartType;
    d.gameMode = w.opt.gameMode;
    d.phaseTeamHumans = w.teams[std::size_t(w.match.phaseTeam & 1)].humans;
    d.f258 = w.match.f258;
    d.ball = iv(w.ball.posI), d.restartPos = iv(w.ball.restartPos), d.setPieceAim = iv(w.match.setPieceAim);
    // DAT_0065F2B4: -1 ball, 0..21 player posI, -2 restart spot, -3 penalty spot (0, 0, +penSpotZ)
    const int f = w.time.focus;
    d.focus = f >= 0 && f < sim::kPlayers ? iv(w.players[std::size_t(f)].posI)
              : f == -2                   ? d.restartPos
              : f == -3                   ? glm::ivec3(0, 0, w.pitch.penSpot[1])
                                          : d.ball;
    if (const int p = w.ball.possessor; p >= 0 && p < sim::kPlayers) {
        d.possessorValid = true;
        d.possessorPos = iv(w.players[std::size_t(p)].posI), d.possessorFacing = w.players[std::size_t(p)].facing;
        d.possessorSide = w.teams[std::size_t(w.players[std::size_t(p)].team & 1)].side;
    }
    if (const int p = w.ball.lastToucher; p >= 0 && p < sim::kPlayers) // 0x467A44: DAT_0066846C
        d.lastToucherValid = true, d.lastToucherSide = w.teams[std::size_t(w.players[std::size_t(p)].team & 1)].side;
    d.teamSide[0] = w.teams[0].side, d.teamSide[1] = w.teams[1].side;
    d.goalState = (w.match.status & 0x18) && (w.match.flags278 & 0x800);
    if (const int p = w.match.setPiecePartner; p >= 0 && p < sim::kPlayers) d.partner = p + 1, d.partnerPos = iv(w.players[std::size_t(p)].posI);
    if (const int p = w.match.setPieceTaker; p >= 0 && p < sim::kPlayers) {
        const sim::PlayerState& P = w.players[std::size_t(p)];
        d.takerValid = true;
        d.takerPos = iv(P.posI), d.takerFacing = P.facing, d.takerSlot = P.curSlot;
        d.takerSide = w.teams[std::size_t(P.team & 1)].side;
    }
    d.halfLength = w.pitch.halfLength, d.halfWidth = w.pitch.halfWidth;
    d.penSpot[0] = {0, 0, w.pitch.penSpot[0]}, d.penSpot[1] = {0, 0, w.pitch.penSpot[1]};
    d.frames = w.time.simFrames, d.frameCounter = w.time.totalFrames;
    return d;
}

namespace {
// A substitute is drawn in his slot with his own shirt number and skin tone (snapshotOf): the lit pages and bodies
// of every squad member in every slot of his team now, so that a substitution builds nothing during play.
void prewarmSquads(pr::MatchScene& scene, const sim::World& w, pr::MatchSnapshot s) {
    scene.prewarm(s); // textures and meshes now, not as a hitch after kick-off (docs/PERFORMANCE.md)
    if (!w.data) return;
    for (std::size_t member = 0;; ++member) {
        bool any = false;
        for (pr::PlayerView& v : s.players) {
            const auto& squad = w.data->sheets[v.team & 1].squad;
            if (!v.visible || member >= squad.size()) continue;
            const pr::Look look = pr::lookOf(squad[member]);
            v.shirtNumber = std::uint8_t(look.number), v.skinTone = std::int8_t(look.skin), any = true;
        }
        if (!any) break;
        scene.prewarm(s, true);
    }
}
} // namespace

pr::MatchSnapshot snapshotOf(const sim::World& w, const ClipMap& clips, const pr::MatchSnapshot& base, std::span<const sim::HumanBinding> humans) {
    pr::MatchSnapshot s = base;
    s.effectsSeconds = double(w.time.totalFrames) / 60.0; // totalSimFrames 0x65F1D4, also replay record +0x2EC
    for (auto& p : s.players) p.visible = false;
    for (int t = 0; t < 2; ++t) {
        const sim::TeamState& T = w.teams[std::size_t(t)];
        // Record player lists 0x65A454 / 0x65A81C: playerCount (& 0xF) entries of the team list.
        for (int k = 0; k < (T.playerCount & 0xF) && k < sim::kPlayersPerTeam; ++k) {
            const int pid = T.players[k];
            if (pid < 0 || pid >= sim::kPlayers) continue;
            const sim::PlayerState& P = w.players[std::size_t(pid)];
            pr::PlayerView& v = s.players[std::size_t(pid)];
            v.visible = true;
            v.pos = recordPos(P.pos);
            v.team = std::uint8_t(t);
            v.role = P.slot == 0 ? pr::Role::Goalkeeper : pr::Role::Outfield;
            animOf(w, pid, clips, v);
            // Indicator_drawGroundMarker 0x4130CF..0x4131A4: 100 - 0x478FF8(attr), at least 25; 25 when injured.
            if (P.attr >= 0 && std::size_t(P.attr) < w.attrs.size()) {
                const sim::PlayerAttr& A = w.attrs[std::size_t(P.attr)];
                const int fatigue = A.at(0x3D) ? A.at(0x3E) * 100 / A.at(0x3D) : 0;
                v.markerShade = std::uint8_t(100 - fatigue < 25 || (A.at(0x40) & 1) ? 25 : 100 - fatigue);
            }
            v.ring = (P.flags22c >> 21) & 1; // 0x412D73: player +0x22C << 10 < 0
            if (w.data && P.dbPlayer >= 0 && std::size_t(P.dbPlayer) < w.data->sheets[t].squad.size()) {
                const pr::Look look = pr::lookOf(w.data->sheets[t].squad[std::size_t(P.dbPlayer)]);
                v.shirtNumber = std::uint8_t(look.number);
                v.skinTone = std::int8_t(look.skin);
            }
        }
        s.attackDir[std::size_t(t)] = T.side == 0 ? 1 : -1; // side 0 defends goalLineZ[0] = -halfLength
    }
    // Referee: M 0x66764C (pos 0x667650, recorded at +0x2D8) and controller 0x6675F8.
    pr::PlayerView& ref = s.officials[0];
    const sim::PlayerState& R = w.players[sim::kReferee];
    ref.visible = true;
    ref.role = pr::Role::Referee;
    ref.pos = recordPos(R.pos);
    animOf(w, sim::kReferee, clips, ref);
    s.officialCount = 1;
    // Ball: posI 0x669148, roll phase 0x6691DC, heading 0x6691E0 (record +0x2E0..+0x2E8).
    s.ball.pos = {float(w.ball.posI.x), float(w.ball.posI.y), float(w.ball.posI.z)};
    s.ball.rollPhase = w.ball.rollPhase & 3;
    s.ball.heading = float(w.ball.heading & 0x3FF);
    s.possessor = w.ball.possessor; // 0x669254 (Cam_getPossessor 0x4C2E50)
    // Keeper's hands: State201 (0x539280, carrying it to the box edge and distributing) or a catch still in progress
    // with the ball off the ground; a back pass at his feet keeps rolling.
    if (const int k = w.ball.possessor; k >= 0 && k < sim::kPlayers && w.players[std::size_t(k)].slot == 0)
        s.ball.held = w.players[std::size_t(k)].state == 0x201 || w.ball.posI.y > 12;
    // BallState::omega: radians per 60 Hz simulation frame, 16.16.
    if (w.opt.ballPhysics == sim::BallPhysics::Jolt)
        s.ball.spun = true, s.ball.spin = glm::vec3(w.ball.omega.x, w.ball.omega.y, w.ball.omega.z) * (60.0f / 65536.0f);
    s.phase = w.match.phase;        // DAT_0065F22C (camera kick-off lead gate)
    s.card = w.match.card;          // DAT_0065E01C (referee card colour)
    s.dir = directorViewOf(w);
    // HUD (HUD_drawScoreClock 0x4379FC): score 0x65E050, game time 0x437BF8, half 0x65F224.
    s.hud.score = {w.match.score[0], w.match.score[1]};
    {
        // 0x437BF8 writes the added-time global 0x57EC24; evaluate on a copy so the sim state stays
        // independent of the HUD.
        sim::World tmp;
        tmp.match = w.match;
        s.hud.clockSeconds = float(sim::MatchClock_toGameSeconds(tmp, w.match.elapsedSec));
    }
    s.hud.period = w.match.periodIndex;
    s.hud.controlled = {-1, -1};
    for (std::size_t k = 0; k < humans.size() && k < 2; ++k) {
        const int c = humans[k].controller;
        if (c >= 0 && c < sim::kMaxControllers) s.hud.controlled[k] = w.controllers[std::size_t(c)].player - 1;
    }
    // 0x412D86..0x412DC9: team 0's +0x1B8 player if set (only when human controlled, +0x34), else team 1's.
    {
        const int p0 = w.teams[0].f1b8, p = p0 >= 0 ? p0 : w.teams[1].f1b8;
        if (p >= 0 && p < sim::kPlayers && w.players[std::size_t(p)].ctrl) s.hud.keyPlayer = p;
    }
    s.hud.highlight = w.match.offBallControl; // DAT_0065F29C (0x412DD2)
    { // Radar_draw 0x417751..0x4177A8: no radar in phase 10 with a card shown (0x65E01C), once the period / match is
      // over (status byte 0x65F228 & 8 / 0x10), in game modes 2 and 3 (0x65EEC8), period type 3 (0x65F220), phases 6
      // and 4, or in training (mode 1) with drill type 3 (0x62BA78, the front end's drill block = trainDrill).
        const sim::MatchState& m = w.match;
        const int mode = w.opt.gameMode;
        s.hud.radarBlocked = (m.phase == 10 && m.card != 0) || (m.status & 0x18) || mode == 2 || mode == 3 || m.periodType == 3 ||
                             m.phase == 6 || m.phase == 4 || (mode == 1 && m.trainDrill == 3);
    }
    // Set-piece aim block 0x632F20.. (0x4021E8) and the aim-point crosshair (0x411FFB..0x41207F, 0x4133D4).
    const sim::SetPieceAim& sp = w.pl.sp;
    s.aim.on = sp.f20 != 0;
    s.aim.angle = sp.arg, s.aim.spin = sp.spin, s.aim.loft = sp.loft, s.aim.power = sp.power;
    s.aim.target = w.match.setPieceMode == 3;
    s.aim.targetPos = iv(w.match.setPieceAim);
    for (std::size_t k = 0; k < 2; ++k)
        if (s.possessor >= 0 && s.hud.controlled[k] == s.possessor) s.aim.targetSprite = int(k);
    return s;
}

// --------------------------------------------------------------------------------- result / audio

namespace {

std::int32_t fcdbId(const sim::World& w, int pid) {
    if (!w.data || pid < 0 || pid >= sim::kPlayers) return -1;
    const sim::PlayerState& P = w.players[std::size_t(pid)];
    const auto& squad = w.data->sheets[P.team & 1].squad;
    return P.dbPlayer >= 0 && std::size_t(P.dbPlayer) < squad.size() ? squad[std::size_t(P.dbPlayer)].id : -1;
}

} // namespace

gameplay::MatchResult resultOf(const sim::World& w) {
    using T = sim::EventType;
    gameplay::MatchResult r;
    r.goals = {w.match.score[0], w.match.score[1]};
    int periodType = 0;
    const sim::SimEvent* last = nullptr;
    for (const sim::SimEvent& e : w.events) {
        switch (e.type) {
        case T::PeriodStart:
            periodType = e.b;
            if (e.b == 2) r.extraTime = true; // period type 2 = extra time (MatchClock_toGameSeconds 0x437BF8: 15 min scale)
            break;
        case T::Goal:
        case T::OwnGoal:
            r.scorers.push_back({e.team, fcdbId(w, e.player), e.a, e.type == T::OwnGoal, e.b != 0});
            break;
        case T::YellowCard:
        case T::RedCard:
            r.cards.push_back({e.team, fcdbId(w, e.player), 0, e.type == T::RedCard});
            break;
        case T::Injury: r.injuries.push_back({e.team, fcdbId(w, e.player), 0}); break;
        case T::ShootoutGoal:
        case T::ShootoutMiss: r.penalties = {e.a, e.b}; break;
        case T::MatchEnd:
            // Decided by a goal in extra time (sudden death 0x470EFC ends the period at the goal).
            r.goldenGoal = periodType == 2 && last && (last->type == T::Goal || last->type == T::OwnGoal) && last->frame == e.frame;
            break;
        default: break;
        }
        if (e.type != T::PeriodEnd && e.type != T::MatchEnd) last = &e;
    }
    return r;
}

// ------------------------------------------------------------------------------------------ MatchPlay

// Pure forwarder: the same calls in the same order, only timed while profiling.
struct MatchPlay::TimedSink final : sim::CommentarySink {
    TimedSink(audio::match::DirectorSink& s, perf::Report* const& p) : s_(s), p_(p) {}
    void attach(sim::World& w) override { perf::Scope t(p_, perf::M::Commentary); s_.attach(w); }
    void clear() override { perf::Scope t(p_, perf::M::Commentary); s_.clear(); }
    void candidate(int g, int f, int pl) override { perf::Scope t(p_, perf::M::Commentary); s_.candidate(g, f, pl); }
    void pick() override { perf::Scope t(p_, perf::M::Commentary); s_.pick(); }
    void say(int g, int pl) override { perf::Scope t(p_, perf::M::Commentary); s_.say(g, pl); }
    void crowdEvent(int e) override { perf::Scope t(p_, perf::M::Commentary); s_.crowdEvent(e); }
    void nameCarrier(int pl) override { perf::Scope t(p_, perf::M::Commentary); s_.nameCarrier(pl); }
    int lastGroup() override { perf::Scope t(p_, perf::M::Commentary); return s_.lastGroup(); }
    int candidateCount() override { perf::Scope t(p_, perf::M::Commentary); return s_.candidateCount(); }
    void frame() override { perf::Scope t(p_, perf::M::Commentary); s_.frame(); }
    int call(std::uint32_t fn, int pl) override { perf::Scope t(p_, perf::M::Commentary); return s_.call(fn, pl); }

private:
    audio::match::DirectorSink& s_;
    perf::Report* const& p_;
};

MatchPlay::MatchPlay(const std::filesystem::path& gameDir, const gameplay::MatchSetup& setup, std::vector<sim::HumanBinding> humans,
                     std::optional<audio::Rand49715c::State> rand)
    : gameDir_(gameDir), setup_(setup), humans_(std::move(humans)) {
    data_ = std::make_unique<sim::MatchData>(gameplay::makeMatchData(setup_, gameDir_));
    // 0x41C6EC: the selected stadium, not the game mode, determines the entrance.
    data_->stadiumEntry = presentationSetup(setup_).sideTunnel() ? sim::Vec3{2364, 0, 0} : sim::Vec3{2103, 0, -3169};
    if (!sim::loadMatchAnimData(*data_, gameDir_)) throw std::runtime_error("AISEQS.TBI / MOAI.VIV not found under " + gameDir_.string());
    sim::Options opt = setup_.options;
    opt.rules |= 0x10; // match loader 0x41085F
    // Audio loader 0x40A5D4 (Match_run 0x40A3B6, before Match_init). rand 0x49715C: the front end's stream when
    // given, else seeded like 0x466FA0 (seed << 25) without history. 0x433D0C: GAME00 for pitch surface 0x65EED4
    // 0/1 (else GAME01), then one draw: even -> PLRS01.
    audio::Rand49715c rng = rand ? audio::Rand49715c(*rand) : audio::Rand49715c(setup_.seed << 25);
    const int gameSet = opt.surfaceColumn > 1 ? 1 : 0, plrsSet = (rng.next() & 1) ? 0 : 1;
    // Decision data only (never throws; missing files leave empty tables): samples load with attachAudio.
    audioData_ = std::make_unique<audio::match::AudioData>(audio::match::AudioData::load(gameDir_, gameSet, plrsSet, false));
    audio::match::Teams teams;
    for (int t = 0; t < 2; ++t) teams.team[std::size_t(t)] = data_->sheets[t].team.id;
    // Chant league patterns (0x431F78): the league each team was picked from (0x48D610, team select 0x4AE2E4).
    // Setups without one (-1: scripted / demo matches) fall back to the first FCDB league listing the team.
    std::optional<formats::FcdbDatabase> db;
    for (int t = 0; t < 2; ++t) {
        if (setup_.leagues[std::size_t(t)] >= 0) { teams.league[std::size_t(t)] = std::uint32_t(setup_.leagues[std::size_t(t)]); continue; }
        if (!db) db = formats::FcdbDatabase::parse(readFile(gameDir_ / "DATA" / "CMN" / "FE" / "FCDB.DBI"));
        for (const auto& l : db->leagues)
            if (std::ranges::contains(l.teamIds, teams.team[std::size_t(t)])) { teams.league[std::size_t(t)] = l.id; break; }
    }
    audio::match::Options o;
    o.seed = setup_.seed;
    o.rand = rng.state();
    o.chants = opt.gameMode != 1; // 0x40A600: training skips the speech and chant init
    o.gameMode = opt.gameMode;
    o.intro.presentationMode = opt.presentationMode, o.intro.competitionKind = opt.competitionKind; // 0x46B0BC inputs
    o.intro.leagueResult = opt.leagueResult, o.intro.stage = opt.competitionStage;
    o.intro.ef2c = setup_.introEf2c, o.intro.ef38 = setup_.introEf38, o.intro.ef3c = setup_.introEf3c, o.intro.ef48 = setup_.introEf48; // 0x52D530
    o.intro.ef10 = setup_.timeOfDay, o.intro.ef4c = setup_.introEf4c; // 0x65EF10 / 0x65EF4C
    o.setupFlags = setup_.setupFlags, o.setupC0 = setup_.setupC0;     // team setup +0x118 / +0xC0
    o.sfxVolume = setup_.sfxVolume, o.speechVolume = setup_.speechVolume; // options +0x1E / +0x1C
    director_ = std::make_unique<audio::match::Director>(*audioData_, teams, o);
    // The sim runs the commentary detectors and calls the Director in exe order on one rand stream (w.rand2).
    sink_ = std::make_unique<audio::match::DirectorSink>(*director_);
    sim::Rand49715c rand2;
    rand2.s = director_->randState();
    timedSink_ = std::make_unique<TimedSink>(*sink_, perf);
    runner_ = std::make_unique<sim::SimRunner>(*data_, opt, setup_.seed, humans_, timedSink_.get(), rand2);
    sim::Script_setIntroSlot(world(), setup_.previousIntro);
    for (int pid = 0; pid < sim::kPlayers; ++pid) teams.player[std::size_t(pid)] = std::uint32_t(std::max(0, fcdbId(world(), pid)));
    director_->setTeams(teams);
    director_->setSession(audioSession());
    director_->intro();    // Match_run 0x40A4AB, after Match_init and the second 0x46A4F4
    director_->preMatch(); // 0x40A4B0
    sink_->drain();
    // Presentation triggers reach the camera director 0x467268 the moment SeqTrigger_fire runs them.
    runner_->world().triggerUser = this;
    runner_->world().triggerHook = [](void* u, const sim::World& w, int id) {
        auto* m = static_cast<MatchPlay*>(u);
        if (m->scene_) m->camera.onTrigger(id, directorViewOf(w));
    };
}

MatchPlay::~MatchPlay() = default;

void MatchPlay::rebindControllers(std::vector<sim::HumanBinding> humans) {
    // Input_rebuildControllerMap (0x466600): unbind all 20 slots before choosing any new players.
    for (int c = 0; c < sim::kMaxControllers; ++c) {
        sim::Input_assignController(world(), c, 2, 0);
        setPad(c, 0);
    }
    humans_ = std::move(humans);
    for (const auto& h : humans_) sim::Input_assignController(world(), h.controller, h.team, h.devType);
    if (scene_) cur_ = prev_ = snapshotOf(world(), clips_, base_, humans_);
}

void MatchPlay::loadScene(const pr::MatchSetup& ps) {
    scene_ = std::make_unique<pr::MatchScene>(*renderer_, *gameData_, ps);
    clips_ = makeClipMap(data_->anim, *scene_);
    if (setup_.friendlyTitle.empty() || world().opt.gameMode != 0 || steps_ >= 170) return;

    // Compose the original layout once. All dynamic strings come from the match's language.
    ui::Resources res(gameDir_, ui::Language::English);
    auto panel = ui::Screen::load(res, {"PUTEAMS", ui::ScreenKind::Popup, findCaseInsensitive(gameDir_, "DATA/POPUPS")});
    panel.setText("TTL1", setup_.friendlyTitle);
    panel.show("SUB1", false);
    panel.show("SUB2", false);
    const auto font = res.font(ui::ScreenKind::Popup, 1);
    for (std::size_t t = 0; t < 2; ++t) {
        const auto& n = setup_.popupNames[t];
        const auto fits = [&](const std::string& text) { return font && ui::textWidth(*font, text) <= 86; }; // 0x426A0C
        panel.setText(t ? "TMAW" : "TMHM", fits(n.fullName) ? n.fullName : fits(n.shortName) ? n.shortName : n.abbreviation);
        const auto& sw = setup_.popupFlags[t];
        const char* flag = t ? "FLGA" : "FLGH";
        panel.setShapeFile(flag, "../BE/SMALFLAG.FSH", std::format("{:04}", sw.club ? t : sw.teamId));
        if (sw.club)
            for (int i = 0; i < 3; ++i) panel.setPaletteEntry(flag, i, sw.palette[i]);
    }
    if (renderer_->settings().mode == render::PresentMode::Enhanced) {
        ui::HiResCompositor compositor;
        scene_->setFriendlyPanel({330 * 4, 92 * 4, *compositor.compose(panel.draw(), 4, true, 330, 92)});
    } else {
        scene_->setFriendlyPanel({330, 92, ui::composite(panel.draw(), 330, 92, true)});
    }
}

void MatchPlay::attachRenderer(render::Renderer& r, pr::CameraMode mode, bool radar, bool numbers, bool indicators) {
    renderer_ = &r;
    gameData_ = std::make_unique<pr::GameData>(gameDir_);
    pr::MatchSetup ps = presentationSetup(setup_);
    ps.refereeModel = refereeModel;
    loadScene(ps);
    base_ = {};
    base_.time = ps.time;
    base_.pitch = ps.pitch;
    base_.pitchSize = ps.pitchSize;
    base_.hud.teamNames = scene_->teamNames();
    base_.hud.radar = radar;     // options +0x2A
    base_.hud.indicators = indicators; // options +0x29
    base_.hud.numbers = numbers; // options +0x2B
    base_.camera.mode = mode;
    camera.setMode(mode);
    cur_ = prev_ = snapshotOf(world(), clips_, base_, humans_);
    camera.tick(cur_, 0); // kick-off snap before the first tick (reset flags of Cam_applyPendingMode 0x45A578)
    prevCam_ = viewCamera();
    prewarmSquads(*scene_, world(), cur_);
}

void MatchPlay::setSurface(int column) {
    column = std::clamp(column, 0, 4);
    if (column == setup_.options.surfaceColumn) return;
    setup_.options.surfaceColumn = world().opt.surfaceColumn = column;
    sim::Ball_setSurface(world(), column); // restitution, roll, flight set (as Ball_init does at kick-off)
    if (!scene_) return;
    pr::MatchSetup ps = presentationSetup(setup_);
    ps.refereeModel = refereeModel;
    scene_.reset(); // its textures and meshes go before the replacement loads
    loadScene(ps);
    base_.pitch = cur_.pitch = prev_.pitch = ps.pitch;
    prewarmSquads(*scene_, world(), cur_);
    log::info("match: weather changed to surface {} at tick {}", column, ticks_);
}

audio::match::SessionStatics& MatchPlay::audioSession() {
    static audio::match::SessionStatics s; // the app run = the exe process
    return s;
}

void MatchPlay::attachAudio(audio::Mixer* mixer) {
    // Sample data for the Player / offline render; the Director's decisions never read it.
    audioData_->loadSamples();
    if (mixer) audioPlayer_ = std::make_unique<audio::match::Player>(*mixer, *audioData_);
}

// One 30 Hz game tick of the wall clock (MatchLoop_tickTimerCallback 0x41B704 queues one per 1/30 s). The
// 13 presents of 0x4051B4 are flips (0x6300B0) at the display rate, not ticks: at 60 Hz two per tick, so a
// fade lasts 6.5 ticks. They block the loop while the timer keeps queueing ticks, which run afterwards in
// one MatchLoop_runPendingTicks 0x41B764 pass (owed_); the fade-cut's hidden ticks 0x41BCB4 consume that
// queue, so they run under its fade-out. Then the state 3 fade-in check of the render (0x404135).
bool MatchPlay::tick() {
    if (runner_->finished()) return false;
    ++ticks_;
    if (wipe_ > 0) {
        if (2 * ++wipeTicks_ >= 13) { // present 13 falls in this tick: the fade is over
            wipe_ = 0;
            if (wipeIn_) black_ = false;
        } else if (cutHidden_ == 0) {
            ++owed_;
            return true;
        }
    }
    bool more = true;
    for (int n = 1 + std::exchange(owed_, 0); n > 0 && more; --n) {
        more = step();
        if (wipe_ > 0 && cutHidden_ == 0) { // a blocking fade started: the rest stays queued
            owed_ = n - 1;
            break;
        }
    }
    if (wipe_ == 0 && fadeInAt_ >= 0 && steps_ >= fadeInAt_) startWipe(true); // state 3: 0x404135 -> 0x404550(7)
    return more;
}

// One pending tick of MatchLoop_runPendingTicks: the fade-cut's hidden ticks, the tick mode 5 dead ticks,
// or one MatchLoop_stepTick 0x41B8AC followed by 0x41BC5C.
bool MatchPlay::step() {
    bool more = true;
    if (cutHidden_ > 0) {
        // 0x41BCB4: MatchLoop_stepTick until 0x42E658 passes start + 30 (0x42E618 adds 3 per tick) =
        // 10 ticks, nothing drawn. An auto replay switched in here leaves its transition (state 1,
        // 0x40422C) for the next render, so tick mode 3 waits (0x41BB83, 0x57C630 = 0) for the rest.
        if (!cutReplay_) more = stepTick(true).more;
        if (--cutHidden_ == 0) finishCut();
    } else if (deadTicks_ > 0) {
        // Tick mode 5 (0x41BC04: back to the saved mode once 0x5B3738 == 0x5B373C): two ticks of 0x41B943,
        // then the 5 -> 0 change tick (0x41B95D), which does not count.
        if (--deadTicks_ > 0) ++steps_, cutFlag_ = false;
    } else {
        const Step s = stepTick(false);
        more = s.more;
        // 0x41B80D..0x41B822 after a tick that returned 1 -> 0x41BC5C: cut when flagged, not already busy
        // (0x57C650) and in tick mode 0; otherwise the flag is dropped.
        if (s.ran) {
            if (cutFlag_ && replay_.mode() == pr::ReplayDirector::Mode::Play && !replay_.holding()) {
                startWipe(false); // 0x404588(0) after drawing the frame ([0x5B372C])
                cutHidden_ = 10;
            } else cutFlag_ = false;
        }
    }
    return more;
}

// 0x41BCE3 after the hidden ticks: a pending auto replay starts at once (0x41B9CC, tick mode 3; or, if
// the hidden ticks already switched to mode 3, its transition runs at the next render); otherwise
// 0x404274(1, 7) (fade-in after the next counted tick) and 0x41B628(0, 2) (tick mode 5 for 2 ticks).
// The flag is cleared, so triggers fired during the hidden ticks are lost (0x41BD2F).
void MatchPlay::finishCut() {
    cutFlag_ = false;
    if (std::exchange(cutReplay_, false)) {
        enterReplay();
    } else if (replay_.type() == 1 && replay_.mode() == pr::ReplayDirector::Mode::Play) {
        // 0x41BCFB: 0x41B9CC at once and tick mode 3, so only the 3 -> 2 change tick follows — what the
        // director's mode switch amounts to when made at the end of this tick.
        replay_.selectMode(false);
        enterReplay(false);
    } else {
        fadeInAt_ = steps_ + 1;
        deadTicks_ = 3;
    }
}

// MatchLoop_stepTick 0x41B8AC: MatchLoop_selectMode 0x41BA40, then the mode's step. `hidden` = inside the
// fade-cut loop, where a replay transition cannot run (no render).
MatchPlay::Step MatchPlay::stepTick(bool hidden) {
    if (replayEnabled_) {
        // MatchLoop_selectMode 0x41BA40: an auto replay request switches to tick mode 2; the clip's end or
        // the pause event (0x460E44(0xD) == 1, 0x41BB49) returns to play.
        const bool skip = std::exchange(skipRequest_, false);
        const bool wasHighlight = replay_.type() == 3;
        const auto mode = replay_.selectMode(skip);
        if (mode == pr::ReplayDirector::Mode::Play && wasHighlight) {
            // LOADHIGH ends on the last recorded picture, never a tick of the new match.
            prev_ = cur_, prevCam_ = viewCamera();
            return {false, false};
        }
        if (replay_.startedAuto) {
            if (hidden) {
                cutReplay_ = true;
                return {};
            }
            enterReplay();
        }
        if (replay_.stoppedAuto) leaveReplay();
        if (mode != pr::ReplayDirector::Mode::Play) {
            const bool ran = !replay_.holding();
            {
                perf::Scope t(perf, perf::M::ReplayStep);
                replayTick();
            }
            if (ran) ++steps_;
            return {true, ran};
        }
        if (replay_.holding()) return {}; // the tick-mode switch back to play runs nothing (0x41B95D, mode 3)
    }
    bool more;
    // Ball-sound listener for the sim's audio calls: the camera as last presented ([0x5A3E4C] eye +0x9C, yaw +0x94).
    sink_->setListener(camera.eye().x, camera.eye().z, camera.yaw());
    {
        perf::Scope t(perf, perf::M::Sim);
        more = runner_->tick();
    }
    if (perf) perf->add(perf::M::Ticks, 1);
    ++steps_;
    const sim::World& w = world();
    {
        perf::Scope t(perf, perf::M::Audio);
        sink_->drain(); // events after the tick's last sink call
        director_->update(std::uint32_t(w.time.totalFrames), sink_->live());
        if (audioPlayer_) {
            perf::Scope tp(perf, perf::M::AudioPlayer);
            audioPlayer_->advance(director_->timeline(), std::uint32_t(w.time.totalFrames));
        }
    }
    if (replayEnabled_) {
        perf::Scope t(perf, perf::M::ReplayRecord);
        // Presentation triggers fired in this tick (PTR 0x581BB0) -> recorder / auto replay, the ticked
        // handlers' busy polls, then the tick's record (MatchLoop_stepTick 0x41B904 -> 0x44DD44).
        for (; triggersSeen_ < w.events.size(); ++triggersSeen_) {
            const sim::SimEvent& e = w.events[triggersSeen_];
            if (e.type != sim::EventType::Trigger) continue;
            replay_.onTrigger(e.a, std::int32_t(e.frame), (w.opt.rules & 0x20) != 0, w.opt.gameMode, w.match.restartType);
            // Immediate handler 0x41BC50 (registered by 0x41BD54). Lockstep play (replay off) keeps the cut out:
            // its presents would cost lockstep frames.
            if (e.a == 0xc || e.a == 0x21 || e.a == 0x24 || e.a == 0x30) cutFlag_ = true;
        }
        replay_.pollTicked(pollingTrigger(w), w.time.totalFrames, w.match.restartType, w.opt.gameMode);
        recordOf(w, replay_.buffer.beginRecord());
        replay_.buffer.commitRecord();
    } else triggersSeen_ = w.events.size();
    if (scene_) {
        perf::Scope t(perf, perf::M::Snapshot);
        prev_ = cur_, prevCam_ = viewCamera();
        base_.camera.mode = camera.mode();
        cur_ = snapshotOf(w, clips_, base_, humans_);
        if (steps_ <= 169 && w.match.periodIndex == 0) cur_.hud.openingTick = int(steps_ - 1);
        liveHud_ = cur_.hud;
        if (replayEnabled_) identity_ = recordIdentity(w, cur_);
        const int before = camera.exeMode();
        camera.tick(cur_, std::max(0, w.time.simFrames)); // 60 Hz frames of this tick (DAT_0065F1E0)
        if (camera.exeMode() != before) log::info("camera: mode {} -> {} at tick {}", before, camera.exeMode(), ticks_);
    }
    scriptCamTick();
    if (scene_) cameraTicked();
    return {more, true};
}

// Camera director 0x467268: trigger 0x2D -> camera mode 0x19 (0x45A4C4; init 0x4E7E94 saves the FOV),
// 0x2E -> 0x4E8860 restores it and the gameplay camera snaps (0x589C52 |= 0x40), 0x25 while in mode
// 0x19 -> back to the user's camera (0x467859). Then the tick's camera events (0x46312C) and
// ScriptCam_update 0x4E821C with the engine clock 0x663308.
void MatchPlay::scriptCamTick() {
    const sim::World& w = world();
    for (; scriptTrigSeen_ < w.events.size(); ++scriptTrigSeen_) {
        const sim::SimEvent& e = w.events[scriptTrigSeen_];
        if (e.type != sim::EventType::Trigger) continue;
        if (e.a == 0x2d) scriptCam_.begin(camera.yaw(), camera.pitch(), camera.eye(), camera.fovHalf16());
        else if (e.a == 0x2e && scriptCam_.active()) camera.restoreFov(scriptCam_.savedFov()); // 0x4E8860
        if (e.a == 0x2d) cutScene_ = true;             // 0x4172CD
        else if (e.a == 0x2e) cutScene_ = false, ++cutEnds_; // 0x4172D8: DAT_005B3400 = 2, DAT_005B3404 = 0
    }
    if (scriptCam_.active() && camera.exeMode() != 0x19) scriptCam_.end(); // director left mode 25 (0x25 -> 19)
    for (; scriptCamSeen_ < w.scriptCam.size(); ++scriptCamSeen_) {
        const sim::ScriptCamEvent& s = w.scriptCam[scriptCamSeen_];
        if (!scriptCam_.active()) continue;
        pr::ScriptCamEvent e{};
        std::copy(std::begin(s.raw), std::end(s.raw), e.raw);
        std::copy(std::begin(s.anchor), std::end(s.anchor), e.anchor);
        e.mirX = s.mirX, e.mirZ = s.mirZ, e.track = s.track, e.trackFallback = s.trackFallback;
        scriptCam_.apply(e);
    }
    if (!scriptCam_.active()) return;
    std::array<glm::ivec3, 23> pos;
    for (int i = 0; i < 23; ++i) pos[i] = {w.players[i].posI.x, w.players[i].posI.y, w.players[i].posI.z};
    scriptCam_.update(sim::Script_clock(w), pos);
}

render::Camera MatchPlay::viewCamera() const { return shotCamera(scriptView()); }

render::Camera MatchPlay::shotCamera(bool script) const {
    if (!script) return camera.camera();
    render::Camera c = camera.camera(); // same projection setup as MatchCamera::camera()
    c.eye = glm::vec3(scriptCam_.eye());
    c.target = c.eye + pr::cameraForward(scriptCam_.yaw(), scriptCam_.pitch()) * 1000.0f;
    c.verticalFovDeg = pr::verticalFovDeg4x3(scriptCam_.fovHalf16());
    return c;
}

std::uint32_t MatchPlay::padOrientation() const {
    // In mode 0x19 the exe camera object shows the script shot; the port keeps that shot in scriptCam_.
    const int yaw = scriptView() ? scriptCam_.yaw() : camera.yaw();
    return std::uint32_t(pr::padOrientation(camera.exeMode(), yaw)) << 14;
}

// 0x41B9CC: save the gameplay camera and restore the replay camera (0x436D00), camera mode 0
// (0x436B38(0) -> Cam_queueMode; a mode change snaps). `wipe` = reached through the transition (state 1
// fade-out first); the fade-cut calls it directly on a black screen. Tick mode 3 then sets 0x404274(5, 7)
// (0x41BB9D): the fade-in follows 5 counted ticks later.
void MatchPlay::enterReplay(bool wipe) {
    // 0x41B9CC (directly, or as the 0x40422C transition callback before the next sim tick): replay line 0x4809D0.
    if (director_) director_->line4809D0();
    if (wipe) startWipe(false);
    // The fade-out freezes the picture last shown: the cut-scene's script shot (the replay mode is already set).
    if (wipe && scriptCam_.active()) wipeCam_ = shotCamera(true), wipeYaw_ = scriptCam_.yaw();
    fadeInAt_ = steps_ + 5;
    gameCamera_ = camera;
    if (replayCameraSaved_) camera = replayCamera_;
    replayCameraSaved_ = true;
    camera.setMode(pr::CameraMode::Tele);
    camera.reset(); // 0x44DAB0: 0x589C50 |= 0x400040
    prev_ = cur_, prevCam_ = viewCamera();
    log::info("replay: auto replay of {} records at tick {}", replay_.buffer.frames(), ticks_);
}

// 0x41BA00 / 0x436698: replay camera kept for the next replay, gameplay camera back with a snap
// (0x44DBC8: 0x589C50 |= 0x400002). Fade-in 5 counted (sim) ticks later, as for enterReplay.
void MatchPlay::leaveReplay() {
    startWipe(false);
    wipeCam_ = camera.camera(), wipeYaw_ = camera.yaw(); // the fade-out freezes the last replay picture, not a script shot
    fadeInAt_ = steps_ + 5;
    replayCamera_ = camera;
    camera = gameCamera_;
    camera.reset();
    if (scene_) {
        cur_ = snapshotOf(world(), clips_, base_, humans_);
        camera.tick(cur_, 0);
    }
    prev_ = cur_, prevCam_ = viewCamera();
}

void MatchPlay::setReplayCamera(int cam) { // Replay_setCamera 0x42A1C0
    replayCam_ = cam;
    camera.setMode(pr::CameraMode(cam > 7 ? 8 : cam)); // 0x45A4C4: a mode change snaps
}

void MatchPlay::startUserReplay() { // pmreplay entry 0x42A403
    if (!replayEnabled_ || replaying()) return;
    replay_.startUser(); // 0x4365F8 (type 0)
    if (!replaying()) return;
    gameCamera_ = camera;
    setReplayCamera(int(camera.mode())); // 0x57B8E8: the match camera
    prev_ = cur_, prevCam_ = viewCamera();
}

void MatchPlay::stopUserReplay() { // BUT1 / Esc 0x42A8A0
    if (replay_.mode() != pr::ReplayDirector::Mode::User) return;
    replay_.stopUser(); // 0x436698
    camera = gameCamera_;
    camera.reset();
    if (scene_) {
        cur_ = snapshotOf(world(), clips_, base_, humans_);
        camera.tick(cur_, 0);
    }
    prev_ = cur_, prevCam_ = viewCamera();
}

std::filesystem::path MatchPlay::highlightPath(int slot) { // "%sreplay%02.2d.sav" 0x56DD3C
    return gameplay::dataDir() / "user" / std::format("replay{:02}.sav", slot);
}

bool MatchPlay::saveHighlight(int slot, pr::highlight::Header header) const { // 0x43B9D4 -> 0x4369EC
    const int frames = replay_.buffer.frames(); // 0x44D73C
    if (frames <= 0) return false;
    header[7] = pr::highlight::kMagic; // 0x43BA1C
    header[6] = std::uint32_t(data_->sheets[0].team.id & 0xFFFF) | std::uint32_t(data_->sheets[1].team.id & 0xFFFF) << 16; // team record +0x32
    const auto bytes = pr::highlight::encode(header, replay_.buffer.exportBlock(frames, pr::highlight::kData), highlightMatchBlock(world()));
    const auto p = highlightPath(slot);
    std::filesystem::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    return bool(f.flush()); // 0x42EDD4 failure -> -1
}

std::optional<pr::highlight::File> MatchPlay::loadHighlight(int slot) { // 0x436788
    const auto p = highlightPath(slot);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(p, ec)) return std::nullopt;
    return pr::highlight::decode(readFile(p));
}

bool MatchPlay::playHighlight(const pr::highlight::File& f) { // type 3, played in tick mode 1
    if (!replayEnabled_ || replaying()) return false;
    if (!replay_.startLoaded(f.block)) return false;
    // No live tick precedes LOADHIGH. A previous reel's snapshot is not a line-up either.
    if (!scene_ || cur_.hud.replay) cur_ = snapshotOf(world(), clips_, base_, humans_);
    identity_ = recordIdentity(world(), cur_);
    liveHud_ = cur_.hud;
    applyHighlightMatchBlock(world(), f.extra, identity_, liveHud_);
    gameCamera_ = camera;
    setReplayCamera(int(camera.mode()));
    camera.reset();
    replaySnapshot();
    prev_ = cur_, prevCam_ = viewCamera();
    return true;
}

// MatchLoop_stepTick modes 1/2: 0x436578(step), then the camera with the replay frame delta.
void MatchPlay::replayTick() {
    replay_.stepReplay();
    if (!scene_ && replay_.type() != 3) return;
    prev_ = cur_, prevCam_ = viewCamera();
    replaySnapshot();
}

void MatchPlay::replaySnapshot() {
    const pr::ReplayBuffer& b = replay_.buffer;
    base_.camera.mode = camera.mode();
    cur_ = pr::snapshotOfRecord(b.current(), b.next(), b.alpha16(), true, identity_, clips_, base_, &data_->anim);
    // Replay_readInterpolatedFrame 0x468DB0: negative frames mark recording breaks, not negative time.
    const double from = std::abs(double(b.current().frame())), to = std::abs(double(b.next().frame()));
    cur_.effectsSeconds = std::lerp(from, to, double(b.alpha16()) / 65536.0) / 60.0;
    cur_.hud = liveHud_;
    cur_.hud.controlled = {-1, -1};
    cur_.hud.markers = false, cur_.hud.replay = true, cur_.hud.keyPlayer = cur_.hud.highlight = -1; // 0x44D734: DAT_0057BA64 = 0 (0x412B1D)
    cur_.possessor = -1;  // Cam_getPossessor 0x4C2E50: 0 while replaying
    cur_.phase = 9;
    if (!scene_ || replay_.holding()) return; // switch ticks: no camera update (0x41B943 with ECX = 0)
    if (b.jumped()) camera.reset(); // FollowCam_update 0x4C37B2: 0x57F5E8 & 2 -> 0x400040
    camera.tick(cur_, replay_.cameraFrames() >> 16);
    cameraTicked();
}

// Native: the exe draws one picture per tick, the port interpolates the players per frame (pr::interpolate),
// so the render camera is interpolated too; a camera stepped at 30 Hz under them shifts every moving player
// back on screen at each tick (the "stutter"). Not across a snap (reset / mode change) or a cut-scene shot
// change (a script event setting the view without a glide).
void MatchPlay::cameraTicked() {
    const bool snap = camera.takeCut();
    const bool scriptCut = scriptCam_.takeCut();
    if (snap || (scriptView() && scriptCut)) {
        if (scene_) scene_->markCut(); // includes zero-glide FOV changes (Script_execCameraEvent 0x46321C)
        prevCam_ = viewCamera();
    }
}

// Transition 0x4051B4 (13 presents): the frame just drawn is captured (0x404C00, 128-pixel tiles) and
// redrawn (0x404F70) modulated by grey g = k * 0xFF / 9 for k = 0..9 — 0xFF - g for the fade-out types,
// g for the fade-in types 6/7/8 (0x404D48) — then three presents black (fade-out) or at full brightness
// (fade-in, 0x40530E). Drawn as a black overlay of alpha 0xFF - grey over the frozen frame. Each step is
// one flip (0x6300B0) with no timer wait, so present k shows 1/60 s * k after the start at 60 Hz: two per
// tick, k = 2 * wipeTicks_ at alpha < 0.5 (headless runs read that one). tick() holds the sim and the replay
// meanwhile and runs the queued ticks after it. Between a fade-out and its fade-in nothing is flipped
// (0x403E0A: state 3 -> 0x41A968), so the screen stays black.
void MatchPlay::startWipe(bool fadeIn) {
    wipe_ = 1;
    wipeTicks_ = 0;
    wipeIn_ = fadeIn;
    fadeInAt_ = -1;
    if (!fadeIn) black_ = true;
    if (!scene_) return;
    wipeSnap_ = cur_;
    wipeCam_ = viewCamera();
    wipeYaw_ = scriptView() ? scriptCam_.yaw() : camera.yaw();
}

const render::Frame& MatchPlay::overlaid(const pr::MatchSnapshot& s, const render::Camera& cam, int yaw, bool enhanced, std::uint8_t alpha, bool redraw) {
    wipeFrame_ = scene_->build(s, cam, enhanced, yaw, redraw);
    wipeUi_ = wipeFrame_.ui ? *wipeFrame_.ui : render::SpriteBatch{};
    wipeUi_.setAnchor(render::SpriteBatch::Anchor::Stretch); // enhanced widescreen: the fade covers the whole screen
    wipeUi_.draw(0, {0, 0, render::SpriteBatch::kWidth, render::SpriteBatch::kHeight}, {0, 0, 1, 1}, render::packRgba(0, 0, 0, alpha));
    wipeFrame_.ui = &wipeUi_;
    return wipeFrame_;
}

int MatchPlay::screenGrey() const {
    if (wipe_ > 0) {
        const int k = std::min(12, 2 * wipeTicks_ + (presentAlpha_ >= 0.5f)); // present k of 0..12
        const int g = k < 10 ? (k * 0xFF / 9) & 0xFF : 0xFF;
        return wipeIn_ ? g : 0xFF - g;
    }
    return black_ ? 0 : 0xFF;
}

const render::Frame& MatchPlay::frame(float alpha, bool enhanced) {
    if (!scene_) throw std::logic_error("MatchPlay::frame without attachRenderer");
    const double t0 = perf ? perf::nowMs() : 0;
    perf::AllocScope a(perf, perf::M::SceneAllocs);
    // Frame milliseconds 0x57D4E0 (MatchLoop 0x41B791..0x41B854): the interval since the previous frame when
    // below 200 ms (game time here: ticks + alpha at 30 Hz); on the instant replay screen speed >> 11, 0 at a
    // clip end it would run past.
    presentAlpha_ = std::clamp(alpha, 0.0f, 1.0f);
    const double t = (double(ticks_) + presentAlpha_) * 1000.0 / 30.0;
    int ms = int(t - lastFrameT_);
    lastFrameT_ = t;
    if (replay_.mode() == pr::ReplayDirector::Mode::User) {
        ms = replay_.speed() >> 11;
        const int pos = replay_.progressPercent();
        if ((pos == 0 && ms < 0) || (pos == 100 && ms > 0)) ms = 0;
        scene_->setFrameMs(ms);
    } else if (ms < 200) scene_->setFrameMs(ms);
    if (wipe_ > 0) return overlaid(wipeSnap_, wipeCam_, wipeYaw_, enhanced, std::uint8_t(0xFF - screenGrey()), true);
    // Black while a fade-in is pending: the scene is still drawn (not flipped, 0x403E0A); not at all in the
    // fade-cut's hidden ticks.
    if (black_) return overlaid(cur_, viewCamera(), scriptView() ? scriptCam_.yaw() : camera.yaw(), enhanced, 0xFF, cutHidden_ > 0);
    // Entering a replay or crossing a recording break must not sweep the Enhanced limbs
    // and ball through the pitch between two unrelated snapshots.
    const bool seek = enhanced && cur_.hud.replay && (!prev_.hud.replay || replay_.buffer.jumped() || replay_.speed() == 0);
    const float u = seek ? 1.0f : presentAlpha_;
    pr::MatchSnapshot s = pr::interpolate(prev_, cur_, u);
    s.hud.timer100 = std::uint32_t(t / 10.0); // markerTimer100 0x65FAA4, independent of replay speed
    s.hud.cutScene = cutScene_, s.hud.cutEnds = cutEnds_;
    if (menuOpen) s.hud.markers = false; // 0x43D608
    scene_->setViewAspect(viewAspect);
    const render::Camera cur = viewCamera();
    render::Camera cam = cur;
    cam.eye = glm::mix(prevCam_.eye, cur.eye, u), cam.target = glm::mix(prevCam_.target, cur.target, u);
    cam.verticalFovDeg = glm::mix(prevCam_.verticalFovDeg, cur.verticalFovDeg, u);
    double physicsMs = -1;
    const render::Frame& f = scene_->build(s, cam, enhanced, scriptView() ? scriptCam_.yaw() : camera.yaw(), false, perf ? &physicsMs : nullptr);
    if (perf) {
        if (physicsMs >= 0) perf->add(perf::M::ScenePhysics, physicsMs);
        const double ms = perf::nowMs() - t0;
        perf->add(perf::M::Scene, ms);
        if (ms > 20) log::warn("perf: scene build hitch {:.1f} ms at frame {} (tick {})", ms, perf->frames(), ticks_);
    }
    return f;
}

// ------------------------------------------------------------------------------------- bindings

// Device registry key (0x4813D0 order: keyboard 0, mouse 1, joysticks 2..) -> Input::devices() index (keyboard 0,
// gamepads 1..); -1 for the mouse or a key without a device.
static int deviceOfKey(const input::Input& in, int key) {
    const int i = key == 0 ? 0 : key - 1;
    return key == 1 || key < 0 || i >= int(in.devices().size()) ? -1 : i;
}

// Controller +0xC for the sim: the keyboard keeps the exe's type 1 (button-mask / context rows 1 = rows 0, and
// 0x4E0E24 reads the keyboard-only keys Z X C V F R only for it); a gamepad's bindings already report in the
// keyboard layout, so it uses row 0 instead of its device row (6 swaps the 0x80 / 0x100 gesture buttons).
static int simDevType(const gameplay::ControllerRef& c) { return c.devType == 1 ? 1 : 0; }

std::vector<sim::HumanBinding> bindHumans(input::Input& in, std::span<const gameplay::ControllerRef> controllers, std::vector<std::uint32_t>& deviceIds) {
    const auto& devs = in.devices();
    for (const input::Device& d : devs) in.assign(d.id, input::Side::None);
    std::vector<sim::HumanBinding> out;
    deviceIds.clear();
    for (const gameplay::ControllerRef& c : controllers) {
        if (int(out.size()) >= sim::kMaxControllers) break;
        const int di = deviceOfKey(in, c.key);
        if (c.machine != 0 || di < 0) continue; // a disconnected slot stays neutral until the device returns
        in.assign(devs[std::size_t(di)].id, c.side ? input::Side::Away : input::Side::Home);
        out.push_back({int(out.size()), c.side, simDevType(c)});
        deviceIds.push_back(devs[std::size_t(di)].id);
    }
    return out;
}

// ------------------------------------------------------------------------------------- network match
std::vector<sim::HumanBinding> netBindings(std::span<const gameplay::ControllerRef> controllers) {
    std::vector<sim::HumanBinding> out;
    for (const gameplay::ControllerRef& c : controllers) {
        if (int(out.size()) >= sim::kMaxControllers) break; // 20 controller slots, as the exe's 0x664C5C
        out.push_back({int(out.size()), c.side, simDevType(c)});
    }
    return out;
}

std::vector<gameplay::ControllerRef> rosterControllers(const std::vector<net::RosterEntry>& roster) {
    std::vector<gameplay::ControllerRef> out;
    for (const net::PadRef& p : net::controllerMap(roster)) // device order -> registry key (0 keyboard, 2.. pads)
        out.push_back({p.machine, p.slot, p.slot ? p.slot + 1 : 0, p.side, std::uint8_t(p.slot ? 6 : 1)});
    return out;
}

static bool waitBarrier(net::Session& s, std::uint64_t fingerprint) {
    if (s.state() != net::State::Running) return false;
    s.enterBarrier(fingerprint);
    while (!s.barrierPassed()) {
        if (s.state() == net::State::Ended || s.state() == net::State::Desynced) return false;
        s.poll(net::nowMs());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    s.poll(net::nowMs()); // the host's release goes out now
    return true;
}

bool netBarrier(net::Session& s, const sim::World& world) {
    auto fingerprint = sim::stateHash(world);
    for (auto byte : s.setup()) fingerprint = (fingerprint ^ byte) * 0x100000001b3ull;
    const bool jolt = world.opt.ballPhysics == sim::BallPhysics::Jolt;
    if (jolt) {
        // Compare a real glancing post hit and its forecast on every machine before admitting Jolt.
        // A separate world keeps the live kick counter, random streams and event hooks untouched.
        sim::World probe;
        probe.opt = world.opt;
        probe.pitch = world.pitch;
        sim::Ball_init(probe);
        sim::Ball_buildNetBounds(probe);
        constexpr int unit = 0x10000;
        const auto& pitch = probe.pitch;
        probe.ball.pos = {(pitch.goalHalfWidth + pitch.postThickness / 2 - 3) * unit, 30 * unit,
                          (pitch.halfLength - pitch.postThickness / 2 - 150) * unit};
        sim::Ball_kick(probe, 0, unit / 2, 20 * unit, 0, 60);
        if (probe.ball.stamp[8] < 0) {
            log::error("net: Jolt did not register the test post contact; check the build or explicitly host with original physics");
            s.rejectSetup();
            return false;
        }
        fingerprint = (fingerprint ^ sim::stateHash(probe)) * 0x100000001b3ull;
    }
    if (!waitBarrier(s, fingerprint) || s.state() != net::State::Running) return false;
    log::info("net: physics {}, surface {}, tie-break {}, kickoff fingerprint {:016x}",
              jolt ? "jolt" : "original", world.opt.surfaceColumn, world.opt.tieBreak, fingerprint);
    return true;
}

SessionService::SessionService(net::Session* s) {
    if (!s) return;
    thread_ = std::jthread([s](std::stop_token st) {
        while (!st.stop_requested()) {
            s->poll(net::nowMs());
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });
}
SessionService::~SessionService() = default; // jthread: stop + join

namespace {
void logDesync(const net::DesyncInfo& d) {
    static constexpr const char* groups[] = {"options or pitch", "random stream, time or territory", "ball trajectory or contacts",
        "ball angular velocity (tomega, omegaRing, omega)", "match, teams or formations", "players or controllers",
        "animation, scripts or triggers", "commentary or audio random stream", "script arena or full state"};
    log::error("net: first desync at tick {}: {} (machine {} hash {:016x}, host {:016x}); check builds and data",
               d.tick, groups[d.group], d.machine, d.peerHash, d.hostHash);
}

// --perf-report: wall time each local record was submitted (by tick, ring deeper than the lead).
std::array<std::pair<std::uint32_t, double>, 64> gSubmitAt{};

// Runs the frame of tick s.executed() - 1: `before` (in-match screens) may hold the sim; the hash is reported either
// way.
void runNetFrame(MatchPlay& m, net::Session& s, std::span<const gameplay::ControllerRef> controllers,
                 const net::Frame& f, const std::function<bool(const net::Frame&)>& before,
                 const std::function<void()>& after) {
    const std::uint32_t tick = s.executed() - 1;
    if (m.perf)
        if (const auto& [t, at] = gSubmitAt[tick % gSubmitAt.size()]; t == tick && at > 0)
            m.perf->max(perf::M::NetLatency, perf::nowMs() - at);
    if ((!before || before(f)) && !m.finished()) {
        for (std::size_t c = 0; c < controllers.size() && c < std::size_t(sim::kMaxControllers); ++c) {
            const std::size_t mi = std::size_t(controllers[c].machine),
                              si = std::size_t(net::kPadWord + controllers[c].slot);
            m.setPad(int(c), mi < f.size() && si < f[mi].size() && !net::controllerSelectRecord(f[mi]) ? f[mi][si] : 0);
        }
        m.tick();
        if (after) after();
    }
    sim::StateHashGroups groups;
    const auto hash = sim::stateHash(m.world(), &groups);
    s.reportHash(tick, hash, groups);
    if (m.perf) m.perf->set(perf::M::NetQueue, double(s.submitted() - s.executed()));
}
} // namespace

int netAdvance(MatchPlay& m, net::Session& s, std::span<const gameplay::ControllerRef> controllers, const net::Record* local, std::uint64_t nowMs,
               const std::function<bool(const net::Frame&)>& before, const std::function<void()>& after) {
    s.poll(nowMs);
    if (local && s.canSubmit()) {
        s.submit(*local);
        if (m.perf) gSubmitAt[(s.submitted() - 1) % gSubmitAt.size()] = {s.submitted() - 1, perf::nowMs()};
        s.poll(nowMs); // sends it now
    }
    int n = 0;
    while (before || !m.finished()) { // with `before`, frames keep feeding the in-match screens after full time
        const auto f = s.nextFrame();
        if (!f) break; // FUN_0042E618: no frame -> the pending ticks wait
        ++n;
        runNetFrame(m, s, controllers, *f, before, after);
    }
    return n;
}

std::optional<std::uint64_t> runNetMatchHeadless(net::Session& s, const gameplay::MatchSetup& setup, const std::filesystem::path& gameDir, long maxTicks,
                                                 const std::string& inputScript, perf::Report* perf) {
    auto now = [] { return net::nowMs(); }; // the session clock (the lobby and the front end use it too)
    std::optional<SessionService> loading(std::in_place, &s); // the link stays serviced while the match loads
    audio::match::SessionStatics networkAudio; // a previous local score or shootout cannot affect this match's RNG
    MatchPlay match(gameDir, setup, netBindings(setup.controllers));
    loading.reset();
    match.perf = perf;
    match.setAudioSession(networkAudio);
    if (!netBarrier(s, match.world())) { // Match_run 0x40A75F: every machine has loaded before the first tick
        log::error("net: {} before kick-off", s.endReason());
        return std::nullopt;
    }
    double prevFrameStart = 0, cpu0 = perf::threadCpuMs();
    std::multimap<long, std::pair<std::size_t, std::uint32_t>> script; // "<tick> <slot> <bits hex>"
    if (!inputScript.empty()) {
        std::ifstream f(inputScript);
        if (!f) throw std::runtime_error("cannot open " + inputScript);
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream ls(line);
            long t = 0;
            std::size_t slot = 0;
            std::uint32_t bits = 0;
            ls >> t >> slot >> std::hex >> bits;
            if (ls) script.emplace(t, std::pair{slot, bits});
        }
    }
    net::Record pads(net::kRecordWords);
    // The session may already be running (a front-end network game hands over mid-stream): ticks count from here.
    const std::uint32_t base = s.executed();
    // Batch mode: records are submitted as fast as the lead allows (the sim never sees wall time).
    const auto done = [&] { return match.finished() || (maxTicks > 0 && long(s.executed() - base) >= maxTicks); };
    while (!done()) {
        const long sub = long(s.submitted()) - long(base);
        const bool more = maxTicks <= 0 || sub < maxTicks;
        if (more && s.canSubmit())
            for (auto [it, end] = script.equal_range(sub); it != end; ++it)
                if (it->second.first < std::size_t(net::kRecordWords - net::kPadWord)) pads[net::kPadWord + it->second.first] = it->second.second;
        const int ran = netAdvance(match, s, setup.controllers, more ? &pads : nullptr, now());
        if (perf && ran > 0) { // one report frame per batch of executed ticks; NetStall here = 1 ms idle waits before it
            const double t0 = perf::nowMs(), c = perf::threadCpuMs();
            if (prevFrameStart > 0) perf->set(perf::M::FrameInterval, t0 - prevFrameStart);
            perf->set(perf::M::FrameCpu, c - cpu0), perf->set(perf::M::RssMB, perf::rssMB());
            prevFrameStart = t0, cpu0 = c;
            perf->endFrame();
        }
        if (ran == 0 && !done()) {
            if (s.state() == net::State::Ended || s.state() == net::State::Desynced) break;
            if (perf) perf->add(perf::M::NetStall, 1);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    const std::uint64_t h = sim::stateHash(match.world());
    // Acknowledging the last input isn't proof the peer has executed or checked the last tick.
    if (!done() || !waitBarrier(s, h)) {
        if (const auto& d = s.desync()) logDesync(*d);
        else log::error("net: {} at tick {}", s.endReason(), s.executed());
        return std::nullopt;
    }
    for (const auto end = now() + 3000; !s.settled() && now() < end && s.state() != net::State::Ended;) { // let the peers get our last data
        s.poll(now());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    log::info("net: machine {} ran {} ticks, state hash {:016x}, {} packets sent / {} received", s.machine(), match.ticks(), h, s.packetsSent,
              s.packetsReceived);
    s.hangUp(now());
    return h;
}

// ------------------------------------------------------------------------------------- windowed

namespace {

// OpenAL output latency of the current context's device (ALC_SOFT_device_clock), -1 when unknown.
double openAlLatencyMs() {
    ALCcontext* ctx = alcGetCurrentContext();
    ALCdevice* dev = ctx ? alcGetContextsDevice(ctx) : nullptr;
    if (!dev || !alcIsExtensionPresent(dev, "ALC_SOFT_device_clock")) return -1;
    auto get = reinterpret_cast<LPALCGETINTEGER64VSOFT>(alcGetProcAddress(dev, "alcGetInteger64vSOFT"));
    ALCint64SOFT ns = -1;
    if (get) get(dev, ALC_DEVICE_LATENCY_SOFT, 1, &ns);
    return ns < 0 ? -1 : double(ns) / 1e6;
}

// Frame-level profile values shared by the windowed and offscreen loops.
struct PerfFrame {
    perf::Report* p;
    double startMs = perf::nowMs(), cpu0 = perf::threadCpuMs();
    std::uint64_t allocs0 = perf::threadAllocations(), bytes0 = perf::threadAllocatedBytes();
    void end(const render::Renderer& r, bool rendered) {
        using perf::M;
        p->set(M::FrameCpu, perf::threadCpuMs() - cpu0);
        p->set(M::Allocs, double(perf::threadAllocations() - allocs0));
        p->set(M::AllocKB, double(perf::threadAllocatedBytes() - bytes0) / 1024.0);
        if (rendered) {
            const render::RenderStats s = r.stats();
            p->recordRender(startMs, s.generatedFrame);
            p->set(M::Draws, s.draws), p->set(M::PipelineBinds, s.pipelineBinds), p->set(M::DescriptorBinds, s.descriptorBinds);
            p->set(M::Record, s.recordMs);
            if (s.gpuMs >= 0) p->set(M::Gpu, s.gpuMs);
            if (s.rayTracingMs >= 0) p->set(M::RayTracing, s.rayTracingMs);
            if (s.presented) p->set(M::Presented, s.presented);
            p->set(M::StreamKB, double(s.streamBytes) / 1024.0);
            p->set(M::ImageMB, double(s.imageBytes) / 1048576.0), p->set(M::BufferMB, double(s.bufferBytes) / 1048576.0);
        }
        if (const double l = openAlLatencyMs(); l >= 0) p->set(M::AudioLatency, l);
        p->set(M::RssMB, perf::rssMB());
        p->endFrame();
    }
};

// The in-match screens (DATA/BEART pm*) run on the front-end runtime (ui::FrontEnd in game mode, controllers in
// ui/src/screens/pause.cpp); this is the match side of their handlers (ui::MatchHost). PMREPLAY stays the app's
// ReplayMenu below. Docs: docs/MATCH_PLAY.md "Pause screens".
class PauseHost final : public ui::MatchHost {
public:
    PauseHost(const std::filesystem::path& gameDir, gameplay::Game& game, gameplay::MatchSetup& setup, net::Session* net, input::Input& input)
        : game_(game), setup_(setup), net_(net), input_(input), res_(gameDir, ui::Language::English), fe_(res_, game, nullptr, true) {
        fe_.match = this;
    }
    MatchPlay* m = nullptr;
    bool open = false;          // 0x57EC80 != 0: a pause screen is up and the match loop is held
    bool replayRequest = false; // INST: start the user replay and show PMREPLAY
    bool replayResume = false;  // pmsave back: show PMREPLAY again (replay still running)
    int code = 0;               // 0x57C604
    ui::FrontEnd& fe() { return fe_; }
    std::vector<std::uint32_t> devices;
    std::vector<int> netSlots; // local device index -> record slot
    std::vector<sim::HumanBinding> bindControllers() {
        if (!net_) return bindHumans(input_, setup_.controllers, devices);
        // Every machine simulates all assignments, even when it has no matching physical device.
        devices.clear();
        netSlots.clear();
        const auto& devs = input_.devices();
        for (const input::Device& d : devs) input_.assign(d.id, input::Side::None);
        for (const auto& c : setup_.controllers) {
            if (c.machine != fe_.ownMachine()) continue;
            const int index = deviceOfKey(input_, c.key);
            if (index < 0) continue;
            const auto id = devs[std::size_t(index)].id;
            input_.assign(id, c.side ? input::Side::Away : input::Side::Home);
            devices.push_back(id);
            netSlots.push_back(c.slot);
        }
        return netBindings(setup_.controllers);
    }
    void controllersChanged() override { // Pause_handleControls 0x42BA66: pass Input_assignController (0x4554C0)
        setup_.controllers = game_.selection.controllers.bindings();
        m->rebindControllers(bindControllers());
    }
    // 0x43CB40 / 0x43CC24: open the menu for `reason` (1 pause, 2 / 3 half / full time, 0x18 pmscene, 0x1C pmgold).
    void openMenu(int reason) {
        if (open) return;
        const std::string s = ui::pauseMenuScreen(m->world(), reason, *this);
        if (s.empty()) return;
        input_.handoff(input::Focus::Pause);
        fe_.resetInput();
        direct = false, open = true;
        fe_.gotoScreen(s);
        fe_.tick(0);
    }

    sim::World& world() override { return m->world(); }
    std::array<int, 2> teams() const override { return {setup_.teams[0], setup_.teams[1]}; }
    std::string playerName(int side, int squad) const override {
        const auto& sq = setup_.sheets[std::size_t(side & 1)].squad;
        if (squad < 0 || std::size_t(squad) >= sq.size()) return {};
        const std::size_t i = game_.data.playerIndex(sq[std::size_t(squad)].id);
        return i == std::size_t(-1) ? std::string() : game_.data.playerName(i);
    }
    bool network() const override { return net_ != nullptr; }
    bool server() const override { return !net_ || net_->isHost(); }
    bool hasReplay() const override { return m->replay().buffer.frames() > 0; }
    int humans(int side) const override {
        return int(std::ranges::count_if(m->humans(), [&](const sim::HumanBinding& h) { return h.team == side; }));
    }
    int camera() const override { return int(m->camera.mode()); }
    void setCamera(int mode) override { m->camera.setMode(pr::CameraMode(mode)); }
    void request(int c) override { code = c; }
    void closeMenu() override {
        input_.handoff(input::Focus::Match);
        open = false, direct = false, menuMode = 0;
    }
    void startReplay() override { replayRequest = true; }
    void replayMenu() override { replayResume = true, open = false; }
    void setGoldenGoalTarget(int goals) override { m->world().opt.goldenGoalTarget = goals; }
    // pmoption SM_PURGE (after a commit): port addition, a changed Weather row applies to the running match (the match
    // may have its weather from the stadium screen, so only a change counts). Random (5) keeps the current weather;
    // network games keep theirs (every machine must simulate the same surface).
    void optionsChanged() override {
        const int v = game_.options[gameplay::opt::Weather];
        if (std::exchange(weatherRow_, v) != v && !net_ && v < 5) m->setSurface(v);
    }
    bool startTrainingDrill(const ui::TrainingBlock& b) override {
        if (m->startTrainingDrill(b.type, b.attackers, b.defenders, b.keeper, b.keeper2)) return true;
        log::error("training: drill {} ({} attackers, {} defenders, keepers {} / {}) rejected by the sim", b.type, b.attackers, b.defenders, b.keeper, b.keeper2);
        return false;
    }
    std::string highlightName(int slot) const override {
        const auto h = gameplay::highlightHeader(slot, false);
        if (!h) return {};
        const auto* p = reinterpret_cast<const char*>(h->data() + 1); // header +4, 16 bytes
        return std::string(p, strnlen(p, 16));
    }
    bool saveHighlight(int slot, const std::string& name) override {
        // 0x43B9D4: +4 name, +0x10 mode byte 0x63302B, +0x14/+0x16 side league ids: the team-select league (0x48D610)
        // in modes 2 / 4, else 0x66C64E (0x48D6A8); the team ids and magic follow in MatchPlay::saveHighlight.
        pr::highlight::Header h{};
        std::memcpy(reinterpret_cast<char*>(h.data() + 1), name.data(), std::min<std::size_t>(name.size(), 16));
        h[4] = std::uint32_t(game_.mode);
        const bool picks = game_.mode == gameplay::GameMode::Friendly || game_.mode == gameplay::GameMode::GoldenGoal;
        for (int s = 0; s < 2; ++s) {
            const auto& side = game_.selection.sides[std::size_t(s)];
            if (!picks) h[5] |= std::uint32_t(side.matchLeague & 0xFFFF) << (16 * s);
            else if (side.league >= 0 && std::size_t(side.league) < game_.data.db.leagues.size())
                h[5] |= std::uint32_t(game_.data.db.leagues[std::size_t(side.league)].id & 0xFFFF) << (16 * s);
        }
        return m->saveHighlight(slot, h);
    }

private:
    gameplay::Game& game_;
    gameplay::MatchSetup& setup_;
    net::Session* net_;
    input::Input& input_;
    int weatherRow_ = game_.options[gameplay::opt::Weather]; // the Weather row when the match started / last applied
    ui::Resources res_;
    ui::FrontEnd fe_;
};

// Instant Replay screen (DATA/BEART/PMREPLAY, handler 0x42A240). Button down (event 0x12, 0x42A517):
// BUT3 fast forward 0x30000, BUT4 slow forward 0x8000, BUT5 play/pause, BUT6 slow rewind -0x8000, BUT7
// fast rewind -0x30000, LAR1 / RAR1 previous / next camera (mod 9); button up (ECX = 1) stops any speed
// but play. BUT1 exits (0x42A8A0), BUT2 saves (pmsave). Keys (event 0x11, table 0x42A218): Esc exits,
// 1..9 select cameras 0..8. Not reproduced: the gauge / play-pause / camera-name widget updates
// (0x42A456), the orbit camera's mouse steering (0x42A6A0) and the gate 0x5B3758 on cameras 1, 3, 5.
class ReplayMenu {
public:
    explicit ReplayMenu(const std::filesystem::path& gameDir) : res_(gameDir, ui::Language::English) {
        for (const auto& ref : ui::listScreens(gameDir))
            if (ref.name == "PMREPLAY") screen_ = std::make_unique<ui::Screen>(ui::Screen::load(res_, ref));
        if (!screen_) throw std::runtime_error("PMREPLAY layout not found");
    }
    void reset() { screen_->setFocus(screen_->find("BUT5")); }
    void navigate(std::string_view fej) { ui::navigateReplay(*screen_, fej); }
    [[nodiscard]] std::string focusName() const { return screen_->focus() >= 0 ? screen_->name(screen_->focus()) : std::string(); }
    std::string hit(int x, int y) {
        const int o = screen_->hitTest(x, y);
        if (o >= 0) screen_->setFocus(o);
        return o >= 0 ? screen_->name(o) : std::string();
    }
    std::vector<ui::DrawCommand> draw() { return screen_->draw(); }

private:
    ui::Resources res_;
    std::unique_ptr<ui::Screen> screen_;
};

enum class ReplayAction { None, Exit, Save };
ReplayAction replayButton(MatchPlay& m, std::string_view n, bool released) { // 0x42A517 / 0x42A2D2
    if (released) { // ECX == 1
        if (m.replay().speed() != 0x10000) m.setReplaySpeed(0);
        return ReplayAction::None;
    }
    if (n == "BUT1") return ReplayAction::Exit;
    if (n == "BUT2") return ReplayAction::Save;
    if (n == "BUT3") m.setReplaySpeed(0x30000);
    else if (n == "BUT4") m.setReplaySpeed(0x8000);
    else if (n == "BUT5") m.setReplaySpeed(m.replay().speed() == 0x10000 ? 0 : 0x10000);
    else if (n == "BUT6") m.setReplaySpeed(-0x8000);
    else if (n == "BUT7") m.setReplaySpeed(-0x30000);
    else if (n == "LAR1") m.setReplayCamera(m.replayCamera() - 1 < 0 ? 8 : m.replayCamera() - 1);
    else if (n == "RAR1") m.setReplayCamera((m.replayCamera() + 1) % 9);
    return ReplayAction::None;
}


} // namespace

render::Image renderStill(render::Renderer& r, const render::Frame& src, std::uint32_t width, std::uint32_t height) {
    if (!src.lighting.enabled) return r.renderOffscreen(src, width, height);
    render::Frame f = src;
    std::vector<render::DrawItem> draws(src.draws.begin(), src.draws.end());
    for (render::DrawItem& d : draws) d.prevModel = d.model;
    f.draws = draws;
    f.prevJoints = {}; // empty = same as joints
    render::Image img;
    for (int i = 0; i < 8; ++i) {
        f.cameraCut = i == 0;
        img = r.renderOffscreen(f, width, height);
    }
    return img;
}

// Saved highlight reel (LOADHIGH 0x4FE648 -> MatchSetup::highlightSlot): replay type 3 until it ends or
// ESC; no sim result. Returns false when the reel cannot be loaded or played.
static bool playHighlightReel(render::Renderer& r, platform::Window& window, const std::filesystem::path& gameDir,
                              const gameplay::MatchSetup& setup, const MatchPlayOptions& opt) {
    const auto f = MatchPlay::loadHighlight(setup.highlightSlot);
    if (!f) {
        log::warn("highlight: slot {} not loadable ({})", setup.highlightSlot, MatchPlay::highlightPath(setup.highlightSlot).string());
        return false;
    }
    MatchPlay match(gameDir, setup, {});
    match.setReplayEnabled(true);
    match.refereeModel = opt.refereeModel;
    match.attachRenderer(r, opt.camera, opt.radar, opt.numbers, opt.indicators);
    if (!match.playHighlight(*f)) return false;
    TickClock clock;
    std::uint64_t last = SDL_GetTicks();
    while (match.replaying()) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) return true;
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_ESCAPE) return true;
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key >= SDLK_F1 && e.key.key <= SDLK_F8)
                match.setReplayCamera(int(e.key.key - SDLK_F1));
        }
        const std::uint64_t now = SDL_GetTicks();
        for (int n = clock.advance(now - last); n > 0 && match.replaying(); --n) match.tick();
        last = now;
        if (window.minimized() || !r.present(match.frame(clock.alpha(), opt.enhanced))) SDL_Delay(16);
    }
    return true;
}

// Local preference is sampled once. Network setups already carry the host's validated choice.
static gameplay::MatchSetup withBallPhysics(gameplay::MatchSetup s, bool jolt) {
    s.options.ballPhysics = jolt ? sim::BallPhysics::Jolt : sim::BallPhysics::Original;
    if (jolt) log::info("match: Jolt ball physics (docs/PHYSICS.md)");
    return s;
}

std::optional<gameplay::MatchResult> playMatch(render::Renderer& r, platform::Window& window, input::Input& in,
                                               const std::filesystem::path& gameDir, const gameplay::MatchSetup& setupIn,
                                               const MatchPlayOptions& opt) {
    gameplay::MatchSetup setup = opt.net ? setupIn : withBallPhysics(setupIn, opt.joltBall);
    if (setup.highlightSlot >= 0) { // highlight reel: nothing to ingest (the FE calls matchFinished(false))
        playHighlightReel(r, window, gameDir, setup, opt);
        return std::nullopt;
    }
    const int localMachine = opt.net ? opt.net->machine() : 0;
    std::optional<SessionService> loading(std::in_place, opt.net); // serviced until the barrier (nothing below touches it)
    std::unique_ptr<gameplay::Game> ownGame;
    gameplay::Game* game = opt.game;
    if (!game) {
        ownGame = std::make_unique<gameplay::Game>(gameplay::Game::load(gameDir));
        game = ownGame.get();
    }
    // Standalone games skip Controller Select; MATCHSEL can also reset the table before the match starts.
    game->selection.controllers.restore(setup.controllers);
    std::unique_ptr<audio::Mixer> mixer; // declared first: the match's audio Player must be destroyed before it
    audio::match::SessionStatics networkAudio;
    std::unique_ptr<MatchPlay> match;
    in.handoff(input::Focus::Match);
    PauseHost pause(gameDir, *game, setup, opt.net, in);
    if (opt.net) pause.fe().setFrameDriven(true, localMachine);
    const auto& devices = pause.devices;
    GraphicsApply graphics(r, window); // PMOPTION's graphics pages; settings are per machine, so none in network play
    if (!opt.net) pause.fe().graphics = &graphics;
    std::uint32_t netKey = 0; // this machine's in-match key word (record +0 in input mode 2, 0x48135C)
    int pauseOwner = 0;       // 0x6605EA while an in-match screen is up
    MenuCursor cursor(gameDir, true); // the in-match screens' pointer (mouse.fsh)
    auto keepRand = [&] { // the match's 0x49715C state back into the front end's stream
        if (opt.audioRand && match && match->director()) *opt.audioRand = match->director()->randState();
    };
    auto start = [&] { // kick-off; again on Restart (0x57C604 = 7, MatchLoop re-entered)
        keepRand();
        const int surface = match ? match->surface() : setup.options.surfaceColumn; // a weather set from the menu stays
        match.reset();
        match = std::make_unique<MatchPlay>(gameDir, setup, pause.bindControllers(), opt.audioRand ? std::optional(*opt.audioRand) : std::nullopt);
        match->setSurface(surface); // before attachRenderer: the scene is built with it
        if (opt.net) match->setAudioSession(networkAudio);
        match->setReplayEnabled(!opt.net); // replay ticks do not step the sim: lockstep play keeps it off
        match->refereeModel = opt.refereeModel;
        match->attachRenderer(r, opt.camera, opt.radar, opt.numbers, opt.indicators);
        if (opt.audio) {
            try {
                if (!mixer) mixer = std::make_unique<audio::Mixer>();
                match->attachAudio(mixer.get());
            } catch (const std::exception& e) {
                log::warn("match audio disabled: {}", e.what());
            }
        }
        match->perf = opt.perf;
        pause.m = match.get();
    };
    start();
    ReplayMenu replayMenu(gameDir);
    bool inReplay = false; // screen pmreplay (MatchLoop 0x41B764 plays the user replay)
    std::uint32_t replayPad = 0;
    auto replayHandoff = [&] {
        in.handoff(input::Focus::ReplayMenu);
        pause.fe().resetInput();
        replayPad = 0;
    };
    auto replayAct = [&](ReplayAction a) {
        if (a != ReplayAction::None) replayHandoff();
        if (a == ReplayAction::Exit) { // 0x42A8A0 -> previous screen (the pause menu)
            match->stopUserReplay();
            inReplay = false, pause.open = true;
        } else if (a == ReplayAction::Save) { // BUT2 -> pmsave (0x42A2E5)
            inReplay = false, pause.open = true, pause.menuMode = 3;
            pause.fe().gotoScreen("PMSAVE");
        }
    };
    render::TextureId pauseTex = 0;
    ScenePhoto pausePhoto;
    std::optional<ui::HiResCompositor> pauseUi;
    render::SpriteBatch overlay;
    // Match_run 0x40A75F: net barrier 0x459B84(0x14) once the match is loaded, then the 30 Hz tick timer starts
    // (0x41AED0 installs 0x41B704; its counters start at 0): every machine's clock starts together, so no machine
    // carries the others' load time as a backlog of due ticks.
    loading.reset();
    if (opt.net && !netBarrier(*opt.net, match->world())) {
        log::error("net: {}", opt.net->endReason());
        keepRand();
        return std::nullopt;
    }
    TickClock clock;
    std::uint64_t last = net::nowMs(); // the session clock: a network game's session was polled with it already
    bool periodMenuShown = false; // status 8 / 0x10 with the end-of-period sequence done (0x20): menu opened once
    bool audioHeld = false;       // the match's voices paused while an in-match menu is up
    log::info("match: kick-off, {} human controller(s)", match->humans().size());
    net::Pacer pacer; // network game: ticks on this clock, a few records of input delay, the picture held while late
    auto toVirtualXY = [&](float x, float y) {
        const auto [w, h] = window.pixelSize();
        const float scale = SDL_GetWindowPixelDensity(window.sdl());
        return toVirtual(int(x * scale), int(y * scale), w, h);
    };
    auto leave = [&](std::optional<gameplay::MatchResult> res) {
        keepRand();
        pausePhoto.reset(r);
        if (pauseTex) r.destroyTexture(pauseTex);
        cursor.release();
        if (opt.perf) opt.perf->notes += perf::threadCpuTable(); // while the match's Mixer threads are alive
        return res;
    };
    while (opt.maxTicks <= 0 || match->ticks() < opt.maxTicks) {
        std::optional<PerfFrame> pf;
        if (opt.perf) pf.emplace(PerfFrame{opt.perf});
        SDL_Event e;
        auto [w, h] = window.pixelSize();
        const float scale = SDL_GetWindowPixelDensity(window.sdl());
        bool quit = false;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) quit = true;
            // A menu can consume an event, but the physical device must still see releases and hot-plugs.
            const bool menuInput = pause.open || inReplay;
            if (menuInput) in.handle(e);
            if (inReplay && e.type == SDL_EVENT_KEY_UP && (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER || e.key.key == SDLK_SPACE)) {
                replayAct(replayButton(*match, replayMenu.focusName(), true));
                continue;
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                const SDL_Keycode k = e.key.key;
                if (inReplay && k != SDLK_F11) { // event 0x11 (table 0x42A218) and focus navigation
                    if (k == SDLK_ESCAPE) replayAct(ReplayAction::Exit);
                    else if (k >= SDLK_1 && k <= SDLK_9) match->setReplayCamera(int(k - SDLK_1));
                    else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) replayAct(replayButton(*match, replayMenu.focusName(), false));
                    else if (k == SDLK_UP || k == SDLK_DOWN || k == SDLK_LEFT || k == SDLK_RIGHT)
                        replayMenu.navigate(k == SDLK_UP ? "FEJ_UP" : k == SDLK_DOWN ? "FEJ_DOWN" : k == SDLK_LEFT ? "FEJ_LEFT" : "FEJ_RIGHT");
                    continue;
                }
                if (k == SDLK_F11 || (k == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT))) {
                    window.toggleFullscreen();
                    continue;
                }
                if (pause.open) { // the pause screens read the keyboard like the front end (0x42E2D0 -> 0x45C09F)
                    if (int sc = pcScanCode(int(e.key.scancode)))
                        pause.fe().keyboardKey(sc, e.key.mod & SDL_KMOD_SHIFT, e.key.mod & SDL_KMOD_CAPS, e.key.mod & SDL_KMOD_CTRL, e.key.mod & SDL_KMOD_ALT);
                    continue;
                }
                if (k == SDLK_ESCAPE && match->replaying()) { // auto replay: the pause event skips (0x41BB49)
                    match->skipReplay();
                    continue;
                }
                if (k == SDLK_ESCAPE && opt.net) { // into the record: the merged key word opens it everywhere
                    netKey = 1; // hotkey index of Esc (table 0x57E030)
                    continue;
                }
                if (k == SDLK_ESCAPE) { // Match_handleKeys 0x41AF54 -> 0x43CB40(1): pause
                    pause.openMenu(1);
                    continue;
                }
                // 0x41AF54 (camera keys) is not called while an auto replay is requested (0x41BA6C)
                if (!match->replaying() && k >= SDLK_F1 && k <= SDLK_F8) match->camera.setMode(pr::CameraMode(k - SDLK_F1)); // camera ids 0..7
            }
            if (inReplay && (e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP)) {
                const float mx = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.x : e.button.x, my = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.y : e.button.y;
                render::Rect rr = render::fit4x3(w, h);
                if (rr.w && rr.h) {
                    const int vx = int((mx * scale - float(rr.x)) * 640 / float(rr.w)), vy = int((my * scale - float(rr.y)) * 480 / float(rr.h));
                    const std::string n = replayMenu.hit(vx, vy);
                    if (e.type != SDL_EVENT_MOUSE_MOTION && e.button.button == SDL_BUTTON_LEFT)
                        replayAct(replayButton(*match, n, e.type == SDL_EVENT_MOUSE_BUTTON_UP));
                }
                continue;
            }
            if (pause.open) {
                if (e.type == SDL_EVENT_MOUSE_MOTION) { auto [x, y] = toVirtualXY(e.motion.x, e.motion.y); pause.fe().pointerMove(x, y); }
                else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) { auto [x, y] = toVirtualXY(e.button.x, e.button.y); pause.fe().pointerDown(x, y); }
                else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT) { auto [x, y] = toVirtualXY(e.button.x, e.button.y); pause.fe().pointerUp(x, y); }
                continue;
            }
            if (!menuInput) in.handle(e);
        }
        if (quit) {
            if (opt.net) opt.net->hangUp(net::nowMs());
            log::info("match: quit at tick {}", match->ticks());
            return leave(std::nullopt);
        }
        const std::uint64_t now = net::nowMs();
        const std::uint64_t dt = now - last;
        last = now;
        if (inReplay) {
            std::uint32_t levels = 0;
            for (auto pad : in.sampleGamepads()) levels |= pad.value_or(0);
            const auto previous = std::exchange(replayPad, levels);
            const auto pressed = levels & ~previous;
            if (pressed & (input::kPause | 0x1000)) replayAct(ReplayAction::Exit);
            else {
                if (pressed & input::kUp) replayMenu.navigate("FEJ_UP");
                else if (pressed & input::kDown) replayMenu.navigate("FEJ_DOWN");
                else if (pressed & input::kLeft) replayMenu.navigate("FEJ_LEFT");
                else if (pressed & input::kRight) replayMenu.navigate("FEJ_RIGHT");
                const bool confirm = (levels & 0x70) != 0; // lob/pass/shoot buttons
                if (confirm != ((previous & 0x70) != 0))
                    replayAct(replayButton(*match, replayMenu.focusName(), !confirm));
            }
        }
        if (pause.open && !opt.net) {
            pause.fe().setGamepadPads(in.sampleGamepads());
            if (pause.open) pause.fe().tick(std::uint32_t(dt));
        }
        if (std::exchange(pause.replayRequest, false)) { // INST: 0x43D5F8(3), pmreplay
            match->startUserReplay();
            if (match->replaying()) inReplay = true, pause.open = false, replayMenu.reset(), replayHandoff();
        }
        if (std::exchange(pause.replayResume, false)) inReplay = true, replayHandoff();
        // MatchLoop result 0x57C604 (0x41B480): 2 leave, 3 quit match, 4 exit to Windows, 7 restart.
        if (const int c = std::exchange(pause.code, 0); c != 0) {
            if (c == 7) {
                setup.restart(match->world());
                log::info("match: restart, seed {:#x}", setup.seed);
                start(), pause.drillStarted = 0, pause.closeMenu(), inReplay = false, periodMenuShown = false;
                continue;
            }
            if (opt.net) opt.net->hangUp(net::nowMs());
            if (c == 4 && opt.exitRequested) *opt.exitRequested = true;
            log::info("match: left from the pause menu (0x57C604 = {}) at tick {}", c, match->ticks());
            return leave(c == 2 && match->finished() ? std::optional(match->result()) : std::nullopt);
        }
        if (opt.net) {
            // One sample per 30 Hz tick (tick timer callback 0x41B704 -> command 0x18); every complete frame runs.
            // The merged key word (0x460D58: first non-zero, its machine) Esc opens the pause on every machine
            // (0x41AF54 -> 0x43CB40(1)) driven by that machine (0x41B3E1: 0x6605EA = 0x6605EB); while an in-match
            // screen is up the sim holds and each frame is one screen frame (records from the screen's input, mode 0);
            // half / full time open on the same tick everywhere, driven by machine 0. Closing resets the owner
            // (0x460E44(9)).
            auto before = [&](const net::Frame& f) {
                if (pause.open) {
                    pause.fe().runFrame(f, pauseOwner);
                    if (!pause.open) pauseOwner = 0;
                    return false;
                }
                for (std::size_t mi = 0; mi < f.size(); ++mi)
                    if (f[mi].size() >= std::size_t(net::kRecordWords) && !net::controllerSelectRecord(f[mi]) && f[mi][3]) {
                        if (f[mi][3] == 1) {
                            pause.openMenu(1);
                            if (pause.open) pauseOwner = int(mi);
                        }
                        break;
                    }
                return !pause.open;
            };
            auto after = [&] {
                const std::uint32_t st = match->world().match.status; // 0x43CAE8 / 0x43D184 as below
                if ((st & 0x20) && (st & 0x18) && !periodMenuShown) periodMenuShown = true, pause.openMenu((st & 0x10) ? 3 : 2), pauseOwner = 0;
                if (!(st & 0x18)) periodMenuShown = false;
            };
            auto sample = [&] {
                if (pause.open) pause.fe().setGamepadPads(in.sampleGamepads());
                net::Record rec = pause.open ? pause.fe().frameRecord() : net::Record(net::kRecordWords);
                if (!pause.open) {
                    for (std::size_t c = 0; c < devices.size(); ++c) {
                        std::uint32_t pressed;
                        const auto bits = in.sample(devices[c], &pressed);
                        if (pressed & input::kPause) netKey = 1; // same merged hotkey and pause owner as Esc
                        rec[std::size_t(net::kPadWord + pause.netSlots[c])] = bits | match->padOrientation();
                    }
                    rec[3] = netKey;
                }
                netKey = 0;
                if (opt.perf)
                    gSubmitAt[opt.net->submitted() % gSubmitAt.size()] = {opt.net->submitted(), perf::nowMs()};
                return rec;
            };
            pacer.step(*opt.net, clock.advance(dt), now, sample, [&](const net::Frame& fr) {
                runNetFrame(*match, *opt.net, setup.controllers, fr, before, after);
            });
            if (pacer.resync()) clock = TickClock{}; // the waited-for tick ran: its interpolation starts now
            if (opt.perf) opt.perf->set(perf::M::NetStall, pacer.late() ? 1 : 0);
            for (const net::ChatLine& l : opt.net->takeChat())
                log::info("chat [{}]: {}", std::size_t(l.machine) < opt.net->roster().size() ? opt.net->roster()[std::size_t(l.machine)].name : "?", l.text);
            if (opt.net->state() == net::State::Ended || opt.net->state() == net::State::Desynced) {
                if (const auto& d = opt.net->desync()) logDesync(*d);
                else log::error("net: {}", opt.net->endReason());
                return leave(std::nullopt);
            }
            if (match->finished() && !pause.open) break;
        } else if (!pause.open) {
            for (int n = clock.advance(dt); n > 0 && !match->finished(); --n) {
                bool pausePressed = false;
                for (std::size_t c = 0; !inReplay && c < devices.size(); ++c) {
                    std::uint32_t pressed;
                    const auto bits = in.sample(devices[c], &pressed);
                    if (pressed & input::kPause) pausePressed = true;
                    match->setPad(int(c), bits | match->padOrientation());
                }
                if (pausePressed) { // one action even when two players press Start on the same tick
                    if (match->replaying()) match->skipReplay(); // auto replay: skip (0x41BB49)
                    else pause.openMenu(1);
                }
                if (pause.open) break;
                match->tick();
                const std::uint32_t st = match->world().match.status;
                // 0x43CAE8 / 0x43D184: half / full time once the period is over (8) or the match is (0x10) and the
                // end-of-period sequence finished (0x20) -> 0x43CB40(2 / 3).
                if ((st & 0x20) && (st & 0x18) && !periodMenuShown && !inReplay) {
                    periodMenuShown = true;
                    pause.openMenu((st & 0x10) ? 3 : 2);
                    break;
                }
                if (!(st & 0x18)) periodMenuShown = false;
            }
            // 0x41BA87: before the drill / target is chosen (0x62D4D8 == 0) training opens pmscene (0x18) and golden
            // goal pmgold (0x1C, 0x62D4D8 = 1).
            if (!pause.open && !inReplay && pause.drillStarted == 0) {
                const int mode = match->world().opt.gameMode;
                if (mode == 1) pause.openMenu(0x18);
                else if (mode == 6) pause.openMenu(0x1C), pause.drillStarted = 1;
            }
            if (match->finished() && !pause.open) break; // full time: after the pmfull / pmpostg screens
        }
        match->menuOpen = pause.open; // 0x57EC80 != 0 (in-match menu)
        // The menu holds crowd, commentary and sfx; network games play on under it (the other machines keep playing).
        if (mixer && !opt.net && audioHeld != pause.open) mixer->pauseAll(audioHeld = pause.open);
        if (const auto [pw, ph] = window.pixelSize(); ph > 0) match->viewAspect = float(pw) / float(ph);
        // The presentation may change in PMOPTION's graphics pages (the ball physics stays as the match started).
        render::Frame f = match->frame(pause.open || (opt.net && pacer.late()) ? 1.0f : clock.alpha(),
                                       r.settings().mode == render::PresentMode::Enhanced);
        cursor.update(window.sdl(), r.settings().mode == render::PresentMode::Enhanced, pause.open || inReplay);
        if (pause.open || inReplay) {
            const auto [ow, oh] = window.pixelSize();
            auto commands = inReplay ? replayMenu.draw() : pause.fe().draw();
            overlay = f.ui ? *f.ui : render::SpriteBatch{};
            glm::vec4 rect{0, 0, ui::kVirtualWidth, ui::kVirtualHeight};
            if (r.settings().mode == render::PresentMode::Enhanced) {
                pausePhoto.draw(r, overlay, commands, ow, oh);
                rect = ScenePhoto::menuRect(r, ow, oh);
                if (!pauseUi) pauseUi.emplace();
                const int us = render::uiSupersample(r.settings(), ow, oh);
                if (const auto* px = pauseUi->compose(commands, us, true)) {
                    if (pauseTex) r.destroyTexture(pauseTex);
                    pauseTex = r.createTexture({std::uint32_t(ui::kVirtualWidth * us), std::uint32_t(ui::kVirtualHeight * us), *px}, render::Wrap::Clamp);
                }
            } else {
                pauseUi.reset();
                pausePhoto.reset(r);
                if (pauseTex) r.destroyTexture(pauseTex);
                pauseTex = r.createTexture({ui::kVirtualWidth, ui::kVirtualHeight,
                    ui::composite(commands, ui::kVirtualWidth, ui::kVirtualHeight, true)}, render::Wrap::Clamp);
            }
            overlay.draw(pauseTex, rect);
            f.ui = &overlay;
        } else if (pauseTex) {
            pauseUi.reset();
            pausePhoto.reset(r);
            r.destroyTexture(pauseTex);
            pauseTex = 0;
        }
        bool rendered;
        {
            perf::Scope t(opt.perf, perf::M::Present);
            perf::AllocScope a(opt.perf, perf::M::PresentAllocs);
            rendered = !window.minimized() && r.present(f);
            if (!rendered) SDL_Delay(16);
        }
        if (pf) pf->end(r, rendered);
    }
    const auto& score = match->world().match.score;
    log::info("match: {} {}-{} after {} ticks, {} sim events, state hash {:016x}", match->finished() ? "full time" : "stopped (tick limit)", score[0],
              score[1], match->ticks(), match->world().events.size(), sim::stateHash(match->world()));
    return leave(match->finished() ? std::optional(match->result()) : std::nullopt);
}

// ------------------------------------------------------------------------------------- offscreen

std::optional<gameplay::MatchResult> runMatchOffscreen(render::Renderer& r, const gameplay::MatchSetup& setupIn, const MatchOffscreen& o) {
    const gameplay::MatchSetup setup = withBallPhysics(setupIn, o.joltBall);
    // Script: "<tick> <controller> <bits hex>" sets the pad word from that tick on.
    std::multimap<long, std::pair<int, std::uint32_t>> script;
    if (!o.inputScript.empty()) {
        std::ifstream f(o.inputScript);
        if (!f) throw std::runtime_error("cannot open " + o.inputScript);
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream ls(line);
            long t = 0;
            int c = 0;
            std::uint32_t bits = 0;
            ls >> t >> c >> std::hex >> bits;
            if (ls) script.emplace(t, std::pair{c, bits});
        }
    }
    std::vector<sim::HumanBinding> humans;
    for (const gameplay::ControllerRef& c : setup.controllers) // offscreen: every controller reads the script
        if (humans.size() < std::size_t(sim::kMaxControllers)) humans.push_back({int(humans.size()), c.side, 0});
    if (setup.highlightSlot >= 0) { // highlight reel: play it to the end (or maxTicks), shots as usual, empty result
        const auto f = MatchPlay::loadHighlight(setup.highlightSlot);
        if (!f) throw std::runtime_error("highlight slot " + std::to_string(setup.highlightSlot) + " not loadable");
        MatchPlay hm(o.gameDir, setup, {});
        hm.setReplayEnabled(true);
        hm.refereeModel = o.refereeModel;
        hm.attachRenderer(r, o.camera, o.radar, o.numbers, o.indicators);
        if (!hm.playHighlight(*f)) throw std::runtime_error("highlight slot " + std::to_string(setup.highlightSlot) + " cannot be played");
        std::vector<long> hs = o.shotTicks;
        std::sort(hs.begin(), hs.end());
        std::size_t next = 0;
        for (long t = 0; hm.replaying() && (o.maxTicks <= 0 || t < o.maxTicks);) {
            hm.tick();
            ++t;
            for (; next < hs.size() && hs[next] <= t; ++next) {
                const std::string path = std::format("{}_t{:06d}.png", o.shotStem, t);
                render::Image img = renderStill(r, hm.frame(1.0f, o.enhanced), o.width, o.height);
                writeFile(path, formats::encodePng(img.width, img.height, img.rgba));
                log::info("wrote {} (highlight tick {})", path, t);
            }
        }
        return {};
    }
    MatchPlay match(o.gameDir, setup, humans);
    match.setReplayEnabled(true);
    match.refereeModel = o.refereeModel;
    match.attachRenderer(r, o.camera, o.radar, o.numbers, o.indicators);
    match.viewAspect = float(o.width) / float(std::max(1, int(o.height)));
    if (!o.audioWav.empty()) match.attachAudio(nullptr); // samples for the offline render only
    match.perf = o.perf;
    std::vector<long> shots = o.shotTicks;
    std::sort(shots.begin(), shots.end());
    auto shoot = [&](long t) {
        const std::string path = std::format("{}_t{:06d}.png", o.shotStem, t);
        // In the per-tick perf loop the history is valid (consecutive frames): one render, like the frames around it.
        const render::Frame& f = match.frame(1.0f, o.enhanced);
        render::Image img = o.perf ? r.renderOffscreen(f, o.width, o.height) : renderStill(r, f, o.width, o.height);
        writeFile(path, formats::encodePng(img.width, img.height, img.rgba));
        const auto& s = match.snapshot();
        log::info("wrote {} (tick {}, clock {:.0f}s, score {}-{}, ball {:.0f},{:.0f},{:.0f}, possessor {})", path, t, s.hud.clockSeconds, s.hud.score[0],
                  s.hud.score[1], s.ball.pos.x, s.ball.pos.y, s.ball.pos.z, s.possessor);
    };
    std::size_t nextShot = 0;
    while (nextShot < shots.size() && shots[nextShot] <= 0) shoot(0), ++nextShot;
    while (!match.finished() && (o.maxTicks <= 0 || match.ticks() < o.maxTicks)) {
        std::optional<PerfFrame> pf;
        if (o.perf) pf.emplace(PerfFrame{o.perf});
        for (auto [it, end] = script.equal_range(match.ticks()); it != end; ++it) match.setPad(it->second.first, it->second.second);
        match.tick();
        if (pf) { // one rendered frame per tick, read back like a screenshot
            const render::Frame& f = match.frame(1.0f, o.enhanced);
            perf::Scope t(o.perf, perf::M::Present);
            perf::AllocScope a(o.perf, perf::M::PresentAllocs);
            (void)r.renderOffscreen(f, o.width, o.height);
        }
        if (pf) pf->end(r, true);
        while (nextShot < shots.size() && shots[nextShot] <= match.ticks()) shoot(match.ticks()), ++nextShot;
    }
    if (match.finished() && nextShot < shots.size()) shoot(match.ticks()); // shots past full time: one final frame
    const auto& score = match.world().match.score;
    log::info("match: stopped at tick {} ({}), score {}-{}, {} sim events, {} audio cues, state hash {:016x}", match.ticks(),
              match.finished() ? "full time" : "tick limit", score[0], score[1], match.world().events.size(),
              match.director() ? match.director()->timeline().size() : 0, sim::stateHash(match.world()));
    if (match.director())
        for (const auto& e : match.director()->timeline())
            if (e.cue == audio::match::Cue::ChantStart) log::info("audio: chant {} at frame {}", e.name, e.frame);
    if (!o.audioWav.empty() && match.director()) {
        const auto pcm = audio::match::renderOffline(*match.audioData(), match.director()->timeline(),
                                                     std::uint32_t(match.world().time.totalFrames));
        writeFile(o.audioWav, formats::toWav(pcm));
        log::info("wrote {} ({} s of match audio)", o.audioWav, pcm.frames() / std::max(1u, pcm.sampleRate));
    }
    return match.finished() ? std::optional(match.result()) : std::nullopt;
}

namespace {

// --perf-report: configuration line, notes gathered during the run (thread table), the metric summary.
void writePerfReport(perf::Report& rep, const std::string& path, const std::string& config, bool threads) {
    rep.notes = config + "\n\n" + rep.notes + (threads ? perf::threadCpuTable() : "");
    const std::string md = rep.markdown();
    writeFile(path, std::vector<std::uint8_t>(md.begin(), md.end()));
    log::info("perf report written to {}:\n{}", path, md);
}

net::Sides parseSides(const std::string& text, bool host) {
    net::Sides out;
    for (char c : text.empty() ? std::string(host ? "h" : "a") : text) {
        if (c == 'h' || c == 'H') out.push_back(0);
        else if (c == 'a' || c == 'A') out.push_back(1);
        else if (c != ',') throw std::invalid_argument("--net-sides: h (home) / a (away) per local device, e.g. h,a");
    }
    if (out.empty() || out.size() > std::size_t(net::kMaxPads)) throw std::invalid_argument("--net-sides: 1..4 devices");
    return out;
}

// Lobby until the match starts; `pump` keeps a window alive (false = user quit). The host starts once
// `netMachines` machines are in and sends the recipe of the --scene match friendly.
bool netLobby(net::Session& s, const MatchSceneRun& run, const std::function<bool()>& pump) {
    // SDL_GetTicks is the session clock everywhere (lobby, headless and windowed match).
    std::size_t shown = 0;
    while (s.state() == net::State::Joining || s.state() == net::State::Lobby) {
        if (pump && !pump()) {
            s.hangUp(net::nowMs());
            return false;
        }
        s.poll(net::nowMs());
        if (s.roster().size() != shown && s.state() == net::State::Lobby) {
            shown = s.roster().size();
            for (std::size_t m = 0; m < shown; ++m)
                log::info("net: machine {} '{}' with {} device(s)", m, s.roster()[m].name, s.roster()[m].sides.size());
        }
        if (s.isHost() && int(s.roster().size()) >= run.netMachines) {
            gameplay::NetRecipe r;
            r.home = run.home, r.away = run.away, r.halfIndex = run.halfIndex;
            r.ballPhysics = run.joltBall ? sim::BallPhysics::Jolt : sim::BallPhysics::Original;
            r.surface = run.surface, r.tieBreak = run.tieBreak;
            r.seed = run.seed ? run.seed : std::uint32_t(SDL_GetTicksNS());
            if (auto o = gameplay::loadOptions()) r.options.assign(o->raw.begin(), o->raw.end());
            s.start(gameplay::encodeNetRecipe(r));
        }
        SDL_Delay(2);
    }
    if (s.state() != net::State::Running) {
        log::error("net: {}", s.endReason());
        return false;
    }
    log::info("net: match starts as machine {} of {}", s.machine(), s.roster().size());
    return true;
}

gameplay::MatchSetup netSceneSetup(net::Session& s, const std::filesystem::path& gameDir) {
    std::string reason;
    const auto recipe = gameplay::decodeNetRecipe(s.setup(), &reason);
    if (!recipe || !recipe->userTables.empty()) {
        s.rejectSetup();
        throw std::runtime_error("net: " + (recipe ? "Join this host from the multiplayer menu." : reason));
    }
    try {
        SessionService loading(&s);
        return gameplay::netRecipeSetup(gameplay::Game::load(gameDir), *recipe);
    } catch (const std::exception&) {
        s.rejectSetup();
        throw;
    }
}

int runNetMatchScene(const MatchSceneRun& run, render::VulkanConfig cfg, const render::RenderSettings& settings, const config::Settings& config) {
    net::UdpTransport transport(run.netHost ? run.netPort : 0);
    std::optional<net::Addr> hostAddr;
    std::uint64_t key = 0; // the join code's game key (0: a LAN host tells it)
    if (!run.netHost) {
        if (run.netJoin == "lan") {
            const auto games = net::discover(transport, run.netPort, 2000);
            for (const auto& gi : games) log::info("net: found '{}' on {} ({}/{} machines)", gi.offer.gameName, gi.addr.str(), gi.offer.machines, gi.offer.maxMachines);
            if (games.empty()) throw std::runtime_error("net: no game found on the LAN");
            hostAddr = games.front().addr;
        } else if (auto t = net::parseJoinTarget(run.netJoin, run.netPort))
            hostAddr = t->addr, key = t->key;
        else
            throw std::runtime_error("net: cannot resolve " + run.netJoin);
    }
    net::SessionConfig sc;
    sc.machineName = run.machineName;
    sc.maxMachines = run.netMachines;
    sc.dataHash = gameplay::dataIdentity(run.gameDir);
    sc.simVersion = gameplay::kNetSimulationVersion;
    sc.key = key;
    const auto id = std::uint32_t(SDL_GetTicksNS() ^ (std::uint64_t(transport.port()) << 16));
    if (run.netHost) log::info("net: hosting on UDP port {}, waiting for {} machine(s)", transport.port(), run.netMachines - 1);
    else log::info("net: joining {}", hostAddr->str());
    if (!run.windowed) {
        net::Session s(transport, sc, parseSides(run.netSides, run.netHost), hostAddr ? &*hostAddr : nullptr, id);
        if (!netLobby(s, run, {})) return 4;
        auto setup = netSceneSetup(s, run.gameDir);
        setup.controllers = rosterControllers(s.roster());
        std::optional<perf::Report> rep;
        if (!run.perfReport.empty()) rep.emplace(std::format("network headless machine {} (batch lockstep, UDP loopback)", s.machine()));
        const bool ok = runNetMatchHeadless(s, setup, run.gameDir, run.offscreen.maxTicks, run.offscreen.inputScript, rep ? &*rep : nullptr).has_value();
        if (rep) writePerfReport(*rep, run.perfReport, std::format("seed {:#x}, {} ticks", setup.seed, run.offscreen.maxTicks), true);
        return ok ? 0 : 4;
    }
    platform::Window window("FIFA 99", int(run.offscreen.width), int(run.offscreen.height), run.fullscreen);
    cfg.instanceExtensions = platform::Window::vulkanInstanceExtensions();
    cfg.createSurface = [&](VkInstance inst) {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(window.sdl(), inst, nullptr, &surface)) log::error("SDL_Vulkan_CreateSurface: {}", SDL_GetError());
        return surface;
    };
    cfg.drawableSize = [&] { return window.pixelSize(); };
    auto renderer = render::createVulkanRenderer(cfg, settings);
    input::Input in(config);
    auto pump = [&] {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) return false;
            in.handle(e);
        }
        return true;
    };
    pump(); // connected gamepads register now
    const net::Sides wanted = parseSides(run.netSides, run.netHost);
    for (std::size_t i = 0; i < in.devices().size(); ++i) // Controller Select on this machine (device order)
        in.assign(in.devices()[i].id, i < wanted.size() ? (wanted[i] ? input::Side::Away : input::Side::Home) : input::Side::None);
    net::Sides sides;
    for (const input::Device* d : in.humans()) sides.push_back(d->side == input::Side::Away ? 1 : 0);
    net::Session s(transport, sc, sides, hostAddr ? &*hostAddr : nullptr, id);
    if (!netLobby(s, run, pump)) return 4;
    MatchPlayOptions mo;
    mo.camera = run.camera;
    mo.enhanced = settings.mode == render::PresentMode::Enhanced;
    mo.audio = run.audio;
    mo.maxTicks = run.offscreen.maxTicks;
    mo.net = &s;
    mo.refereeModel = run.refereeModel; // presentation only: each machine draws its own choice
    std::optional<perf::Report> rep;
    if (!run.perfReport.empty()) rep.emplace(std::format("network windowed machine {} {}x{}", s.machine(), run.offscreen.width, run.offscreen.height));
    mo.perf = rep ? &*rep : nullptr;
    auto setup = netSceneSetup(s, run.gameDir);
    setup.controllers = rosterControllers(s.roster());
    playMatch(*renderer, window, in, run.gameDir, setup, mo);
    if (rep)
        writePerfReport(*rep, run.perfReport, std::format("device {}, seed {:#x}, {} ticks, SDL video driver {}", renderer->deviceName(), setup.seed,
                                                          run.offscreen.maxTicks, SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?"), false);
    const bool failed = s.desync().has_value() || (s.state() == net::State::Ended && s.lostMachine() < 0 && s.endReason() != "hung up");
    if (s.state() == net::State::Running) s.hangUp(net::nowMs());
    renderer.reset();
    if (failed) return 4;
    return cfg.validationCounter && *cfg.validationCounter ? 3 : 0;
}

} // namespace

// ------------------------------------------------------------------------------------- --scene match

int runMatchScene(const MatchSceneRun& run, render::VulkanConfig cfg, const render::RenderSettings& settings, const config::Settings& config) {
    cfg.profilePasses = !run.perfReport.empty();
    if (run.netHost || !run.netJoin.empty()) return runNetMatchScene(run, cfg, settings, config);
    gameplay::Game g = gameplay::Game::load(run.gameDir);
    if (auto o = gameplay::loadOptions()) g.options = *o;
    if (run.halfIndex >= 0) g.options.raw[gameplay::opt::HalfLength] = std::uint8_t(run.halfIndex);
    g.mode = gameplay::GameMode::Friendly;
    g.selection.sides[0].team = run.home;
    g.selection.sides[1].team = run.away;
    g.selection.sides[1].kit = 1;
    g.selection.controllers.place(0, 0, 1, 0); // keyboard (device 0, type 1) on the home side
    g.seed = run.seed ? run.seed : std::uint32_t(SDL_GetTicksNS());
    gameplay::MatchSetup setup = gameplay::makeMatchSetup(g);
    if (run.tieBreak >= 0) setup.options.tieBreak = run.tieBreak; // 0x65EEEC: != 0 extra time + shoot-out on a draw
    if (run.surface >= 0) setup.options.surfaceColumn = run.surface; // DAT_0065EED4: pitch, weather and ball surface
    log::info("match: {} v {}, seed {:#x}, {} min halves", g.data.teamName(std::size_t(run.home)), g.data.teamName(std::size_t(run.away)), setup.seed,
              setup.options.halfLengthMinutes);
    std::optional<perf::Report> report;
    if (!run.perfReport.empty()) {
        static constexpr const char* kModes[] = {"immediate", "mailbox", "fifo", "fifo-relaxed"};
        report.emplace(std::format("{} {}x{} {}{}", run.windowed ? "windowed" : "offscreen", run.offscreen.width, run.offscreen.height,
                                   settings.mode == render::PresentMode::Enhanced ? "enhanced" : "original",
                                   run.windowed ? std::format(" present={}", unsigned(cfg.presentMode) < 4 ? kModes[cfg.presentMode] : "?") : ""));
    }
    auto writeReport = [&](const render::Renderer& r) {
        if (!report) return;
        writePerfReport(*report, run.perfReport,
                        std::format("device {}, seed {:#x}, {} ticks, {} min halves, tie-break {}, SDL video driver {}", r.deviceName(), setup.seed,
                                    run.offscreen.maxTicks, setup.options.halfLengthMinutes, setup.options.tieBreak,
                                    run.windowed ? (SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?") : "none (offscreen)"),
                        !run.windowed);
    };
    if (!run.windowed) {
        auto renderer = render::createVulkanRenderer(cfg, settings);
        MatchOffscreen o = run.offscreen;
        o.gameDir = run.gameDir;
        o.camera = run.camera;
        o.enhanced = settings.mode == render::PresentMode::Enhanced;
        o.joltBall = run.joltBall;
        o.refereeModel = run.refereeModel;
        o.radar = g.options[gameplay::opt::Radar] != 0, o.numbers = g.options[gameplay::opt::PlayerNumbers] != 0;
        o.indicators = g.options[gameplay::opt::Indicators] != 0;
        o.perf = report ? &*report : nullptr;
        if (o.shotStem.empty()) o.shotStem = "match";
        if (o.shotTicks.empty()) o.shotTicks.push_back(o.maxTicks > 0 ? o.maxTicks : 1L << 30);
        runMatchOffscreen(*renderer, setup, o);
        writeReport(*renderer);
        renderer.reset();
        return cfg.validationCounter && *cfg.validationCounter ? 3 : 0;
    }
    platform::Window window("FIFA 99", int(run.offscreen.width), int(run.offscreen.height), run.fullscreen);
    cfg.instanceExtensions = platform::Window::vulkanInstanceExtensions();
    cfg.createSurface = [&](VkInstance inst) {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(window.sdl(), inst, nullptr, &surface)) log::error("SDL_Vulkan_CreateSurface: {}", SDL_GetError());
        return surface;
    };
    cfg.drawableSize = [&] { return window.pixelSize(); };
    auto renderer = render::createVulkanRenderer(cfg, settings);
    input::Input in(config);
    MatchPlayOptions mo;
    mo.camera = run.camera;
    mo.enhanced = settings.mode == render::PresentMode::Enhanced;
    mo.joltBall = run.joltBall;
    mo.refereeModel = run.refereeModel;
    mo.radar = g.options[gameplay::opt::Radar] != 0, mo.numbers = g.options[gameplay::opt::PlayerNumbers] != 0;
    mo.indicators = g.options[gameplay::opt::Indicators] != 0;
    mo.audio = run.audio;
    if (run.windowed) mo.maxTicks = run.offscreen.maxTicks;
    mo.perf = report ? &*report : nullptr;
    auto res = playMatch(*renderer, window, in, run.gameDir, setup, mo);
    writeReport(*renderer);
    if (res) gameplay::ingestResult(g, setup, *res);
    renderer.reset();
    return cfg.validationCounter && *cfg.validationCounter ? 3 : 0;
}

} // namespace f99::app
