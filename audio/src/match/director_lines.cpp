// Match audio director: score-line, clock, shoot-out and period-end speech (0x4803E0..0x4809D0,
// 0x46C4E4..0x46D2C6) and the say() deferral flush 0x504348. Sink mode only: every function reads the World.
// Addresses refer to FIFA99.EXE v1.1; see docs/MATCH_AUDIO.md.
#include "f99/audio/match_audio.hpp"
#include "f99/sim/aiscript.hpp"
#include "f99/sim/commentary.hpp"
#include "f99/sim/rules.hpp"
#include "f99/sim/world.hpp"
#include <algorithm>
#include <cstdlib>

namespace f99::audio::match {

namespace {
// Score-line groups by (higher, lower) score, u16 table 0x48033A.. (rows of 6 at 0x480346 = (h - 1) * 6 + l, the
// "win by a margin" rows at 0x480370 + 8 * h + 2 * l, shoot-out rows at 0x4803A2 = (h - 1) * 6 + l).
constexpr std::uint16_t kScoreLines[] = {
    0x0000, 0x0000, // 0x48033A (h = 0, l = 0 reads here; a goal always precedes a score line)
    0x0000, 0x0435, 0x0437, 0x0438, // 0x48033E substitution groups (0x480570), adjacent
    0x0407, 0x0408, 0x0000, 0x0000, 0x0000, 0x0000, 0x0409, 0x040A, 0x040B, 0x0000, 0x0000, 0x0000, // 0x480346
    0x040C, 0x040D, 0x040E, 0x040F, 0x0000, 0x0000, 0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0000,
    0x0415, 0x0416, 0x0417, 0x0418, 0x0419, 0x041A, 0x03FA, 0x0000, 0x0000, 0x0000, 0x03FB, 0x03FC,
    0x0000, 0x0000, 0x03FD, 0x03FE, 0x03FF, 0x0000, 0x0400, 0x0401, 0x0402, 0x0403, // .. 0x4803A0
    0x0422, 0x0423, 0x0000, 0x0000, 0x0000, 0x0000, 0x0424, 0x0425, 0x0426, 0x0000, 0x0000, 0x0000, // 0x4803A2
    0x0427, 0x0428, 0x0429, 0x042A, 0x0000, 0x0000, 0x0000, 0x0000, 0x042B, 0x042C, 0x042D, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0000, 0x042E, 0x042F};
std::uint16_t scoreLineAt(std::uint32_t address) { return kScoreLines[(address - 0x48033A) / 2]; }

// Half-time lines 0x46AEF0 [higher][lower] = {score group, follow-up group}.
constexpr std::uint16_t kHalfTime[6][6][2] = {
    {{0x183, 0xCC}, {}, {}, {}, {}, {}},
    {{0x184, 0xCD}, {0x185, 0xCE}, {}, {}, {}, {}},
    {{0x186, 0xCF}, {0x187, 0xD0}, {0x188, 0xD1}, {}, {}, {}},
    {{0x189, 0xD2}, {0x18A, 0xD3}, {0x18B, 0xD4}, {0x18C, 0xD5}, {}, {}},
    {{0x18D, 0xD6}, {0x18E, 0xD7}, {0x18F, 0xD8}, {0x190, 0xD9}, {0x191, 0xDA}, {}},
    {{0x192, 0xDB}, {0x193, 0xDC}, {0x194, 0xDD}, {0x195, 0xDE}, {0x196, 0xDF}, {0x197, 0xE0}}};
// Full-time lines 0x46AF80 / 0x46AFC8 [higher][lower].
constexpr std::uint16_t kFullTime[2][6][6] = {
    {{0x1AD}, {0x1AE, 0x1AF}, {0x1B0, 0x1B1, 0x1B2}, {0x1B3, 0x1B4, 0x1B5, 0x1B6}, {0x1B7, 0x1B8, 0x1B9, 0x1BA, 0x1BB},
     {0x1BC, 0x1BD, 0x1BE, 0x1BF, 0x1C0, 0x1C1}},
    {{0xA0}, {0xA1, 0xA2}, {0xA3, 0xA4, 0xA5}, {0xA6, 0xA7, 0xA8, 0xA9}, {0xAA, 0xAB, 0xAC, 0xAD, 0xAE},
     {0xAF, 0xB0, 0xB1, 0xB2, 0xB3, 0xB4}}};

// Period progress 0..0xA8C (= 2700, a 45-minute scale): elapsed 0x65F1C8 * 0xA8C / duration 0x65F1C0 (unsigned).
std::uint32_t progress(const sim::World& w) {
    const auto d = std::uint32_t(w.match.durationSec);
    return d ? std::uint32_t(w.match.elapsedSec) * 0xA8Cu / d : 0;
}
} // namespace

std::pair<int, int> Director::sortedScore() const {
    const int a = world_->match.score[0], b = world_->match.score[1];
    return a < b ? std::pair{b, a} : std::pair{a, b};
}

int Director::keeperOf(int team) const { return world_->teams[std::size_t(team)].players[0]; }

void Director::goalTime() {
    // 0x48067C: not in a shoot-out (0x65F220 == 3); golden goal (mode 6), the first period, an untimed period or
    // progress <= 0x97E: 0x667308 = 1, earliest line 0x667364 = now + 8 + rand % 3.
    auto& w = *world_;
    if (w.match.periodType == 3) return;
    if (w.opt.gameMode != 6 && w.match.periodIndex != 0 && w.match.durationSec != 0 && progress(w) > 0x97E) return;
    w.commentary.f308 = 1;
    scoreLineAt_ = std::uint32_t(w.time.totalFrames) + 8 + rnd(3);
}

void Director::scoreLine() {
    // 0x4806EC: armed (0x667308), ball zone 0x667024 not 0 / 1, now >= 0x667364 (0x667328 is never set). Late in the
    // period (progress >= 0x960) or one goal from the golden-goal target: disarm. Else (h, l) = sorted score: > 5 ->
    // 0x41B; h >= 2, l >= 1, h - l >= 1 and l not the lower score of the last line (static 0x582E50) -> 0x480370
    // row; else 0x480346 row. Then 0x582E50 = l, 0x667308 = 0.
    auto& w = *world_;
    auto& c = w.commentary;
    if (!c.f308 || c.zone == 0 || c.zone == 1 || std::uint32_t(w.time.totalFrames) < scoreLineAt_) return;
    const std::uint32_t t = progress(w);
    const auto [h, l] = sortedScore();
    const bool late = t >= 0x960 || (w.opt.gameMode == 6 && std::uint32_t(w.opt.goldenGoalTarget - 1) <= std::uint32_t(h));
    if (!late) {
        if (h > 5 || l > 5) say(0x41B);
        else if (h >= 2 && l >= 1 && h - l >= 1 && l != session_->lastLower) say(scoreLineAt(std::uint32_t(0x480370 + 2 * l + 8 * h)));
        else say(scoreLineAt(std::uint32_t(0x480346 + 12 * (h - 1) + 2 * l)));
    }
    session_->lastLower = l;
    c.f308 = 0;
}

void Director::clockLine() {
    // 0x48082C: not golden goal, halves > 2 minutes (0x65EEE0), not armed for a score line, |ball z| <= 0x66702C,
    // timed period, phase 9 (open play). Candidates: period 0 at progress 0xA50..0xA64 -> 0x44B, plus 0x1D7 at 0-0;
    // period 1 in a shoot-out or with unequal score at progress 0x960..0x97E -> 0x449 when rand & 7 > 1. The first
    // candidate's player is the caller's EBX (Sim_frame's), unknown: none here (group 0x44B uses handler 0).
    auto& w = *world_;
    if (w.opt.gameMode == 6 || std::uint32_t(w.opt.halfLengthMinutes) <= 2 || w.commentary.f308) return;
    if (std::abs(w.ball.posI.z) > w.commentary.zoneZ || w.match.durationSec == 0 || w.match.phase != 9) return;
    clearCandidates();
    const std::uint32_t t = progress(w);
    if (w.match.periodIndex == 0) {
        if (t >= 0xA50 && t <= 0xA64) {
            candidate(0x44B, kNoFollow);
            if (w.match.score[0] == 0 && w.match.score[1] == 0) candidate(0x1D7, kNoFollow);
        }
    } else if (w.match.periodIndex == 1 && (w.match.periodType == 3 || w.match.score[0] != w.match.score[1])) {
        if (t >= 0x960 && t <= 0x97E && (draw() & 7) > 1) candidate(0x449, kNoFollow);
    }
    pick();
}

void Director::shootoutKick(int pid) {
    // 0x4803E0 (shoot-out kick, 0x4D4435): kicker set, shoot-out not decided (0x65EE84 & 0x20), 0x667314 clear.
    // 0x667314 = 1; (h, l) = sorted shoot-out goals; statics 0x582E44 / 0x582E48 = (h, l), 0x582E4C = last round.
    auto& w = *world_;
    const auto& so = w.match.so;
    if (pid < 0 || (so.flags & 0x20) || w.commentary.f314) return;
    clearCandidates();
    w.commentary.f314 = 1;
    int h = so.goals[0], l = so.goals[1];
    if (h < l) std::swap(h, l);
    auto& seen = session_->shootout;
    seen[0] = h, seen[1] = l;
    if (so.round != seen[2] && h <= 5 && l <= 5 && h >= 1) candidate(scoreLineAt(std::uint32_t(0x4803A2 + 12 * (h - 1) + 2 * l)), kNoFollow, pid);
    if (l >= 5 && h >= 5 && std::uint32_t(so.round) > 5) candidate(0x41C, kNoFollow, pid);
    if (h == 0 && l == 0 && so.round != 0) candidate(0x41E, kNoFollow, pid);
    else if (so.round != 0 && so.goals[std::size_t(w.players[std::size_t(pid)].team)] == 0) candidate(0x41F, kNoFollow, pid);
    if (so.flags & 2) candidate(0x420, kNoFollow, pid);
    if (so.flags & 4) candidate(0x41D, kNoFollow, pid);
    candidate(0x19A, kNoFollow, pid);
    pick();
    seen[2] = so.round;
}

void Director::line480958() {
    // 0x480958: not armed, |ball z| <= 0x66702C, last group not 0x449, period 1, phase 9, and a shoot-out or an
    // unequal score -> 0x44A.
    const auto& w = *world_;
    if (w.commentary.f308 || std::abs(w.ball.posI.z) > w.commentary.zoneZ || lastGroup() == 0x449) return;
    if (w.match.periodIndex != 1 || w.match.phase != 9) return;
    if (w.match.periodType == 3 || w.match.score[0] != w.match.score[1]) say(0x44A);
}

void Director::line4809D0() { say(0x201); } // 0x4809D0 (then 0x667356 = 0x8000, 0x667328 = 0: no reader / no other writer)

void Director::earlyPeriod() {
    // 0x46C4E4 (kick-off, 0x535E24): within 2 s of the period start (0x65F1C8): period 0 -> 0x1CF; not golden goal:
    // period 1 -> 0x1D3, then 0x6673F4 = now.
    const auto& w = *world_;
    if (std::uint32_t(w.match.elapsedSec) > 2) return;
    if (w.match.periodIndex == 0) say(0x1CF);
    if (w.opt.gameMode == 6) return;
    if (w.match.periodIndex == 1) say(0x1D3);
    lastName_ = std::uint32_t(w.time.totalFrames);
}

int Director::queueCallback(std::uint32_t fn) {
    if (fn == 0x46C544) { // scheduled 0x2D frames into each period by 0x504F54: table 0x46C530 [period]
        const auto& w = *world_;
        if (w.opt.gameMode == 6) return 1;
        constexpr int kGroup[5] = {-1, 0x1DC, 0x1D8, 0x1DA, 0x1DD};
        const auto p = std::uint32_t(w.match.periodIndex);
        if (p <= 4 && kGroup[p] >= 0) say(kGroup[p]);
        return 1;
    }
    if (fn == 0x46C7DC) { // scheduled by the half-time line: generic chant, hold AUDSFX u32 0x18..0x1C (0x4A2374)
        chantType_ = 2;
        chantTrigger(sfxRange(0x18));
        return 1;
    }
    return 1;
}

void Director::flushDeferred() {
    // 0x504348: 0x667324 = 1; nothing parked -> done (slots kept); else say slot 0, slot 1 if used, free both.
    deferOff_ = true;
    if (defer_[0].group == 0xFFFF) return;
    say(defer_[0].group, defer_[0].pid);
    if (defer_[1].group != 0xFFFF) say(defer_[1].group, defer_[1].pid);
    defer_ = {};
}

void Director::periodEnd(std::uint32_t fn) {
    auto& w = *world_;
    const bool few = sim::Team_tooFewPlayers(w, 0) || sim::Team_tooFewPlayers(w, 1); // 0x4D03A4(0) || (1)
    switch (fn) {
    case 0x46C704: { // half-time: score line [higher][lower] or 0x198 / 0xE1, generic chant in 0xF0 frames
        if (w.opt.gameMode == 2) return;
        if (few) return periodFinal();
        const auto [h, l] = sortedScore();
        if (h > 5 || l > 5) say(0x198), say(0xE1);
        else say(kHalfTime[h][l][0]), say(kHalfTime[h][l][1]);
        sim::Commentary_schedule(w, 0x46C7DC, 0xF0);
        return;
    }
    case 0x46C81C: // end of period 1: going to extra time (phase 0xE) in a cup game -> 0x2D4
        if (w.opt.gameMode == 0 || w.opt.gameMode == 6 || few || w.match.phase != 0xE) return periodFinal();
        say(0x2D4);
        return;
    case 0x46C874: // end of extra-time period 2 -> 0x1C6
    case 0x46C8B4: // end of extra-time period 3 -> 0x1CD
        if (w.match.phase != 0xE || few) return periodFinal();
        say(fn == 0x46C874 ? 0x1C6 : 0x1CD);
        return;
    case 0x46C8F4: { // end of period 4 (shoot-out): leader's keeper; 0x667334 = 1
        int t = leader();
        if (t == 2) t = 0;
        const int k = keeperOf(t);
        w.commentary.f334 = 1;
        int g = 0x1C5, follow = 3;
        if (w.match.flags278 & 0x20000) g = 0x1C3, follow = 1; // 0x65F27A & 2
        else if (w.commentary.f32c == 3) g = 0x1C4, follow = 2;
        say(g, k);
        if (!outcomeLine()) say(follow, k);
        return;
    }
    default: return;
    }
}

void Director::periodFinal() {
    // 0x46C9AC: 0x667368 = 0x667334 = 1. Too few players: 0x667368 = 0, outcome line. Golden goal: the target
    // reached (higher score == 0x65EEF0) in a shoot-out or with unequal score -> crowd event 0xA. Extra-time periods
    // 2 / 3: no own goal 0x65F284 -> 0x1AA, outcome line, else 0x43; with one, just the outcome line. Otherwise the
    // outcome line, else the score summary.
    auto& w = *world_;
    auto& c = w.commentary;
    c.f368 = c.f334 = 1;
    if (sim::Team_tooFewPlayers(w, 0) || sim::Team_tooFewPlayers(w, 1)) {
        c.f368 = 0;
        outcomeLine();
        return;
    }
    if (w.opt.gameMode == 6) {
        if (sortedScore().first != w.opt.goldenGoalTarget) return;
        if (w.match.periodType == 3 || w.match.score[0] != w.match.score[1]) crowdEvent(0xA);
        return;
    }
    const int p = w.match.periodIndex;
    if (p == 2 || p == 3) {
        if (w.match.ownGoalPlayer >= 0) { outcomeLine(); return; }
        say(0x1AA);
        if (!outcomeLine()) say(0x43);
        return;
    }
    if (!outcomeLine()) scoreSummary();
}

void Director::scoreSummary() {
    // 0x46CAA0: leader's keeper (level: home); nothing with too few players or in golden goal. Periods 2 / 3: no
    // own goal -> 0x1AA, 0x43. Period 4: 0x1C3 / 1 (0x65F27A & 2), 0x1C4 / 2 (0x66732C == 3), else 0x1C5 / 3.
    // Else the full-time line [higher][lower] (0x46AF80, 0x46AFC8), or 0x1C2, 0xB5 above 5 goals.
    auto& w = *world_;
    int t = leader();
    if (t == 2) t = 0;
    const int k = keeperOf(t);
    if (sim::Team_tooFewPlayers(w, 0) || sim::Team_tooFewPlayers(w, 1) || w.opt.gameMode == 6) return;
    const auto p = std::uint32_t(w.match.periodIndex);
    if (p == 2 || p == 3) {
        if (w.match.ownGoalPlayer >= 0) return;
        say(0x1AA), say(0x43);
        return;
    }
    if (p == 4) {
        if (w.match.flags278 & 0x20000) say(0x1C3, k), say(1, k);
        else if (w.commentary.f32c == 3) say(0x1C4, k), say(2, k);
        else say(0x1C5, k), say(3, k);
        return;
    }
    const auto [h, l] = sortedScore();
    if (h > 5 || l > 5) say(0x1C2, k), say(0xB5, k);
    else say(kFullTime[0][h][l], k), say(kFullTime[1][h][l], k);
}

bool Director::outcomeLine() {
    // 0x46CC44: subject team s (o = the other): the only human team; else in league games (mode 5, competition 0 / 2)
    // the leader (level: away), else the decided winner 0x46FD94 (undecided: the leader, level: away). Speaker =
    // the subject's keeper. Each said line sets 0x667330 = 1.
    auto& w = *world_;
    const auto& opt = w.opt;
    const auto& f = opt_.setupFlags;
    const int h0 = w.teams[0].humans, h1 = w.teams[1].humans; // team block +0x34C
    const bool league = opt.gameMode == 5 && (opt.competitionKind == 0 || opt.competitionKind == 2);
    int s;
    if (h1 && !h0) s = 1;
    else if (!h1 && h0) s = 0;
    else if (league) s = leader() == 2 ? 0 : leader();
    else if (sim::Script_decideMatch(w) == 2) s = leader() == 2 ? 0 : leader();
    else s = sim::Script_decideMatch(w);
    const int o = s == 0 ? 1 : 0;
    const int k = keeperOf(s);
    auto line = [&](int g) { f330_ = 1; say(g, k); };
    // League table lines (setup +0x119 bit 2): 0x2F5 (setup +0xC0 <= 2), then by result and setup flags.
    if (league && (f[std::size_t(s)] & 0x200)) {
        if (opt_.setupC0[std::size_t(s)] <= 2) line(0x2F5);
        const unsigned fl = f[std::size_t(s)];
        int g = 0;
        if (leader() == s) g = fl & 8 ? 0x2F4 : fl & 0x40 ? 0x2F6 : fl & 1 ? 0x2F7 : 0;
        else if (w.match.periodType == 3 || w.match.score[0] != w.match.score[1]) g = fl & 0x10 ? 0x2F4 : fl & 0x80 ? 0x2F6 : fl & 2 ? 0x2F7 : 0;
        else g = fl & 0x20 ? 0x2F4 : fl & 0x100 ? 0x2F6 : fl & 4 ? 0x2F7 : 0;
        if (g) line(g);
        if (!f330_) line(0x2F5);
    }
    // Cup / competition lines (mode 4; mode 5 with competition 1 or 3) by stage 0x65EF34 (8 final, 1 first round)
    // and language 0x65EF08.
    const int lang = int(data_.inf.languageIndex);
    const int stage = opt.competitionStage;
    auto byStage = [&](int finalWon, int finalLost, int roundLost) {
        if (stage == 8) {
            if (sim::Script_decideMatch(w) == s) line(finalWon);
            else if (sim::Script_decideMatch(w) == o) line(finalLost);
        } else if (stage != 1 && sim::Script_decideMatch(w) == o) line(roundLost);
    };
    if (opt.gameMode == 4) byStage(0x2F2, 0x2F1, 0x2F3);
    else if (opt.gameMode == 5 && opt.competitionKind == 1) byStage(0x2EC, 0x2EB, 0x2ED);
    else if (opt.gameMode == 5 && opt.competitionKind == 3) {
        if (opt.leagueResult == 0) byStage(lang == 3 ? 0x2EC : 0x2E6, 0x2E5, lang == 3 ? 0x2ED : 0x2E7);
        else if (opt.leagueResult == 2) byStage(lang == 2 ? 0x2EC : 0x2EF, 0x2EE, lang == 2 ? 0x2ED : 0x2F0);
        else if (opt.leagueResult == 1) {
            const bool alt = lang == 1 || lang == 4;
            byStage(alt ? 0x2EC : 0x2E9, 0x2E8, alt ? 0x2ED : 0x2EA);
        }
    }
    crowdEvent(f330_ ? 0xD : 0xA); // 0x46CDBD / 0x46D2B4
    return f330_ != 0;
}

void Director::preMatch() {
    // 0x46B7F4: 0x667368 = 0; flag = 0x65EF4C bit 1. Nothing with 0 s played (0x65F1C4) and a side short of players,
    // or in a presentation (0x65EF00). Otherwise a pair of 0x50459C phrases by competition (game mode 0x65EEC8,
    // competition 0x65EF28 / result 0x65EF30, stage 0x65EF34, 0x65EF38 / 0x65EF3C / 0x65EF48, language
    // 0x65EF08): the first always, the second unless the flag is set; then 0x11D when it is, the duck 0x4A38F8
    // and callback 0x5872B8 (no-op 0x4A10E8). Unmatched cases skip to that ending.
    if (!world_) return;
    auto& w = *world_;
    w.commentary.f368 = 0;
    bool flag = (opt_.intro.ef4c >> 1) & 1;
    if (w.match.totalSec == 0 && (sim::Team_tooFewPlayers(w, 0) || sim::Team_tooFewPlayers(w, 1))) return;
    const auto& o = w.opt;
    if (o.presentationMode) return;
    const int lang = int(data_.inf.languageIndex), stage = o.competitionStage;
    const int ef38 = opt_.intro.ef38, ef3c = opt_.intro.ef3c, ef48 = opt_.intro.ef48;
    std::optional<std::pair<int, int>> pair; // {first, second}; second alone (first < 0) in golden goal
    auto by38 = [&](int a0, int b0) { return ef38 == 1 ? std::pair{a0 + 1, b0 + 1} : std::pair{a0, b0}; }; // 0 / other vs 1
    auto by3c = [&](std::pair<int, int> p0, std::pair<int, int> p1, std::pair<int, int> p2) -> std::optional<std::pair<int, int>> {
        if (ef3c == 0) return p0;
        if (ef3c == 1) return p1;
        if (ef3c == 2) return p2;
        return std::nullopt;
    };
    if (o.gameMode == 4) { // 0x46B82B
        if (stage == 1) pair = by3c({0x369, 0x146}, {0x36B, 0x148}, {0x36A, 0x147});
        else if (stage == 7) pair = ef38 == 1 ? std::pair{0x36D, 0x14A} : std::pair{0x36C, 0x149};
        else if (stage == 8) pair = std::pair{0x368, 0x145};
    } else if (o.gameMode == 5 && o.competitionKind == 0) { // 0x46B974
        pair = by3c({0x360, 0x13D}, {0x361, 0x13E}, {0x370, 0x13F});
    } else if (o.gameMode == 5 && o.competitionKind == 1) { // 0x46B9F7, stage switch 0x46B778
        if (stage == ef48 && stage != 1 && stage != 8) pair = std::pair{0x361, 0x13E};
        else switch (stage) {
            case 1: pair = by3c({0x360, 0x13D}, {0x361, 0x13E}, {0x362, 0x13F}); break;
            case 2: case 4: pair = by38(0x341, 0x11E); break;
            case 3: case 5: pair = by38(0x343, 0x120); break;
            case 6: pair = by38(0x351, 0x12E); break;
            case 7: pair = ef38 == 1 ? std::pair{lang == 2 ? 0x367 : 0x364, 0x141} : std::pair{0x363, 0x140}; break;
            case 8: pair = std::pair{0x35F, 0x13C}; break;
            default: break;
            }
    } else if (o.gameMode == 5 && o.competitionKind == 2) { // 0x46BC85
        pair = by3c({0x36E, 0x14B}, {0x36F, 0x14C}, {0x370, 0x14D});
    } else if (o.gameMode == 5 && o.competitionKind == 3 && o.leagueResult == 1) { // 0x46BD19, switch 0x46B798
        const bool alt = lang == 1 || lang == 4;
        switch (stage) {
        case 2: case 4: pair = by38(0x341, 0x11E); break;
        case 3: case 5: pair = by38(0x343, 0x120); break;
        case 6: pair = by38(0x351, 0x12E); break;
        case 7: pair = ef38 == 1 ? std::pair{alt ? 0x364 : 0x35E, 0x13B} : std::pair{alt ? 0x363 : 0x35D, 0x13A}; break;
        case 8: pair = std::pair{alt ? 0x35F : 0x35C, 0x139}; break;
        default: break;
        }
    } else if (o.gameMode == 5 && o.competitionKind == 3 && o.leagueResult == 2) { // 0x46BF47, switch 0x46B7B4
        switch (stage) {
        case 2: case 4: pair = by38(0x341, 0x11E); break;
        case 3: case 5: pair = by38(0x343, 0x120); break;
        case 6: pair = by38(0x351, 0x12E); break;
        case 7: pair = ef38 == 1 ? std::pair{0x367, 0x144} : std::pair{lang == 2 ? 0x363 : 0x366, 0x143}; break;
        case 8: pair = std::pair{lang == 2 ? 0x35F : 0x365, 0x142}; break;
        default: break;
        }
    } else if (o.gameMode == 5 && o.competitionKind == 3 && o.leagueResult == 0) { // 0x46C159, switch 0x46B7D0
        const bool l3 = lang == 3;
        if (stage == ef48 && stage != 0) pair = std::pair{l3 ? 0x361 : 0x356, 0x133};
        else switch (stage) {
            case 0: pair = by38(0x34F, 0x12C); break;
            case 1: pair = by3c({l3 ? 0x360 : 0x354, 0x131}, {l3 ? 0x361 : 0x356, 0x133}, {l3 ? 0x362 : 0x355, 0x132}); break;
            case 6: pair = by38(0x351, 0x12E); break;
            case 7: pair = ef38 == 1 ? std::pair{l3 ? 0x364 : 0x358, 0x135} : std::pair{l3 ? 0x363 : 0x357, 0x134}; break;
            case 8: pair = std::pair{l3 ? 0x35F : 0x353, 0x130}; break;
            default: break;
            }
    } else if (o.gameMode == 6) { // 0x46C3FA: golden-goal target line (table 0x46AEDA [1..10], else 0x340)
        if (flag && draw() % 100 <= 0x1E) flag = false;
        constexpr int kTarget[11] = {0, 0x336, 0x338, 0x339, 0x33A, 0x33B, 0x33C, 0x33D, 0x33E, 0x33F, 0x337};
        const auto t = std::uint32_t(o.goldenGoalTarget);
        pair = std::pair{-1, t >= 1 && t <= 10 ? kTarget[t] : 0x340};
    } else { // 0x46C448: pitch-surface lines (0x46AEC8 / 0x46AED2) on 3 of 4 draws, except surfaces 0 / 1
        if (flag && draw() % 100 <= 0x1E) flag = false;
        const bool plain = o.surfaceColumn <= 1 && opt_.intro.ef10 != 1; // 0x65EED4 0 / 1 and 0x65EF10 != 1
        constexpr int kFirst[5] = {0x371, 0x373, 0x374, 0x375, 0x376}, kSecond[5] = {0x14E, 0x150, 0x151, 0x152, 0x153};
        const auto s = std::size_t(std::clamp(o.surfaceColumn, 0, 4));
        pair = (draw() & 3) == 0 || plain ? std::pair{0x359, 0x136} : std::pair{kFirst[s], kSecond[s]};
    }
    if (pair) {
        if (pair->first >= 0) sayFallback(pair->first);
        if (pair->first < 0 || !flag) sayFallback(pair->second);
    }
    if (flag) sayFallback(0x11D);
    duck();
}

} // namespace f99::audio::match
