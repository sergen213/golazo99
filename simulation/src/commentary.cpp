// FIFA99.EXE v1.1 commentary detectors run by the simulation (commentary.hpp). Exact ports; the speech
// engine, crowd and the audio functions are reached through CommentarySink in exe order.
// Exe call sites: 0x46A4F4 Match_run 0x40A4A1 (and 0x40A5CD from the audio loader 0x40A5B8 after it allocates
// the queue pool 0x46A2B0); 0x46A704 Match_init 0x454847; 0x46A760 Match_startPeriod 0x454CC2; 0x46A7D4
// 0x472482; 0x46A7DC Sim_frame 0x4552F8; 0x4D54F8 Kick_execute 0x4D0A17; 0x4D6054 0x53FCA9; 0x4D61BC
// 0x53FF2F; 0x4D4400 0x53694A; 0x4D458C 0x537F8C; 0x4D539C 0x537A45; 0x4D45A0 0x473730; ring writes
// 0x475333 / 0x4752AC (Ball_takePossession), 0x5371EF, 0x538691, 0x53992F, 0x53F29B.
#include <cstdlib>

#include "f99/sim/commentary.hpp"
#include "f99/sim/sim.hpp"

namespace f99::sim {

namespace {

using u32 = std::uint32_t;

PlayerState& P(World& w, int pid) { return w.players[static_cast<std::size_t>(pid)]; }
int sideOf(World& w, int pid) { return w.teams[static_cast<std::size_t>(P(w, pid).team)].side; }
std::int32_t add(std::int32_t a, std::int32_t b) { return static_cast<std::int32_t>(u32(a) + u32(b)); }
// The exe's half test: (posI.z + sign * thirdLineZ[side] >= 0) ? 1 : 0, compared with the side.
int half(World& w, int pid, int sign) {
    const int s = sideOf(w, pid);
    return add(P(w, pid).posI.z, sign * w.pitch.thirdLineZ[s]) >= 0 ? 1 : 0;
}
// 0x46AE30: inside a goal area (|x| <= goalAreaHalfWidth, goalAreaLineZ <= |z| < halfLength).
bool inGoalArea(const World& w, const Vec3& p) {
    const std::int32_t ax = iabs(p.x), az = iabs(p.z);
    return ax <= w.pitch.goalAreaHalfWidth && az < w.pitch.halfLength && az >= w.pitch.goalAreaLineZ;
}

void clear(World& w) { if (auto* s = w.commentarySink) s->clear(); }
void candidate(World& w, int group, int follow, int pid) { if (auto* s = w.commentarySink) s->candidate(group, follow, pid); }
void pick(World& w) { if (auto* s = w.commentarySink) s->pick(); }
void say(World& w, int group, int pid) { if (auto* s = w.commentarySink) s->say(group, pid); }
void crowd(World& w, int e) { if (auto* s = w.commentarySink) s->crowdEvent(e); }
void nameCarrier(World& w, int pid) { if (auto* s = w.commentarySink) s->nameCarrier(pid); }
int lastGroup(World& w) { return w.commentarySink ? w.commentarySink->lastGroup() & 0xffff : 0; }
int audioCall(World& w, u32 fn, int pid = -1) { return w.commentarySink ? w.commentarySink->call(fn, pid) : 1; }

// 0x46AB24 (EAX value, EDX field 0/1, EBX player; null player: nothing).
void stats(World& w, int value, int field, int pid) {
    if (pid < 0) return;
    const PlayerState& p = P(w, pid);
    w.commentary.stats[p.team][w.attrs[static_cast<std::size_t>(p.attr)].squadIndex][field] += value;
}

// 0x46A6B4: clear one team's statistics rows (and its row-22 block).
void clearStats(World& w, int t) {
    for (auto& row : w.commentary.stats[t])
        for (auto& v : row) v = 0;
}

// 0x50510C (AX n 1..5, EDX player or null = any, BX kind): entry n back from the newest.
bool ringHas(World& w, int n, int pid, int kind) {
    const CommentaryState& c = w.commentary;
    const int ri = c.ringIndex;
    const int i = (n - ri < 2) ? ri - n + 1 : 5 - std::abs(ri - n + 1);
    const ActionRingEntry& e = c.ring[static_cast<std::size_t>(i & 0xffff)];
    return e.kind == kind && (pid < 0 || e.player == pid);
}

// ---------------------------------------------------------------- deferred check 0x6672C0
void arm(World& w, u32 fn) { // 0x50503C
    CommentaryState& c = w.commentary;
    c.pending = fn;
    c.pendingStart = w.time.totalFrames;
    c.pendingGap = w.time.simFrames * 2;
}

// 0x4D5D80: the shot went out (ball f04 >= 0xF0 and over a goal line, stamp 5 still in the forecast
// ring, or outside the touchline).
bool shotOut(World& w) {
    const BallState& b = w.ball;
    if (b.f04[0] < 0xf0) return false;
    const std::int32_t st = b.stamp[5];
    if (st != -1 && Ball_ringIndex(w, st - b.consumed) >= 0) return true;
    return u32(iabs(b.posI.x)) > u32(w.pitch.halfWidth + b.radius);
}

// 0x4D5ED8 (EAX aim, EDX kicker): no opponent strictly inside the 144-unit box around the aim point
// (bounds aim -+ 72.0 rounded by 0x44B996; exact for integers).
bool laneClear(World& w, const std::int32_t* aim, int kicker) {
    const std::int32_t x0 = aim[0] - 72, x1 = aim[0] + 72, z1 = aim[2] + 72, z0 = aim[2] - 72;
    const TeamState& t = w.teams[P(w, kicker).team == 0 ? 1 : 0];
    for (int i = 0; i < t.playerCount; ++i) {
        const Vec3& q = P(w, t.players[i]).posI;
        if (q.x > x0 && q.x < x1 && q.z < z1 && q.z > z0) return false;
    }
    return true;
}

// 0x4D5DF0: lane from the ball to where the aim line crosses the touchline (halfWidth + radius on the aim
// side), widened by 0x60 in z.
void shotLane(World& w) {
    CommentaryState& c = w.commentary;
    const std::int32_t bx = w.ball.posI.x, bz = w.ball.posI.z;
    std::int32_t edge = w.pitch.halfWidth + w.ball.radius;
    if (c.aim[0] < 0) edge = -edge;
    const std::int32_t den = c.aim[0] - bx;
    if (den == 0) return; // exe: #DE divide fault (aim beyond the touchline straight above the ball)
    const std::int32_t slope = static_cast<std::int32_t>(u32(c.aim[2] - bz) << 16) / den;
    const std::int64_t prod = std::int64_t(slope) * (edge - bx);
    const std::int32_t dz = static_cast<std::int32_t>(u32(std::uint64_t(prod) >> 16) + ((u32(prod) >> 15) & 1));
    const std::int32_t lz = bz + dz;
    if (edge > bx) c.laneX0 = bx, c.laneX1 = edge;
    else c.laneX0 = edge, c.laneX1 = bx;
    if (lz > bz) c.laneZ1 = lz, c.laneZ0 = bz;
    else c.laneZ1 = bz, c.laneZ0 = lz;
    c.laneZ1 += 0x60;
    c.laneZ0 -= 0x60;
}

int cbShotWide(World& w) { // 0x4D5870
    CommentaryState& c = w.commentary;
    if (w.ball.possessor >= 0 || c.kicker < 0) return 1;
    if (!shotOut(w)) return 0;
    stats(w, 2, 1, c.kicker);
    crowd(w, 7);
    clear(w);
    candidate(w, 0x15e, 0x8000, c.kicker);
    pick(w);
    Commentary_ringWrite(w, c.kicker, 2);
    return 1;
}

int cbShotLong(World& w) { // 0x4D58EC
    CommentaryState& c = w.commentary;
    if (w.ball.possessor >= 0 || c.kicker < 0 || w.match.phase != 9) return 1;
    const Vec3 from{c.kickPos[0], c.kickPos[1], c.kickPos[2]};
    if (octDistance(from, w.ball.posI).dist <= c.reach) return 0;
    if (!laneClear(w, c.aim, c.kicker)) return 1;
    stats(w, 2, 1, c.kicker);
    crowd(w, 7);
    clear(w);
    candidate(w, 0x15e, 0x8000, c.kicker);
    pick(w);
    Commentary_ringWrite(w, c.kicker, 1);
    return 1;
}

int cbShotFar(World& w) { // 0x4D59A8 (its octDistance result is unused)
    CommentaryState& c = w.commentary;
    if (w.ball.possessor >= 0 || c.kicker < 0 || w.match.phase != 9) return 1;
    if (!laneClear(w, c.aim, c.kicker)) return 1;
    stats(w, 1, 0, c.kicker);
    if (half(w, c.kicker, 1) == sideOf(w, c.kicker)) say(w, 0x200, c.kicker);
    return 1;
}

// Tail of 0x4D5A64 / 0x4D5B8C: follow-up candidate 0x163 unless the last group was 0x165 / 0x163.
void passFollowUp(World& w, int ringKind) {
    CommentaryState& c = w.commentary;
    const int lg = lastGroup(w);
    if (lg != 0x165 && lg != 0x163 && half(w, c.kicker, -1) == sideOf(w, c.kicker) &&
        u32(w.time.possessionFrames) < 90u && ringHas(w, 2, -1, 0xa)) // fild qword < 90.0 (0x574990 / 0x574998)
        candidate(w, 0x163, 0x8000, c.kicker);
    pick(w);
    Commentary_ringWrite(w, c.kicker, ringKind);
}

int cbPassOut(World& w) { // 0x4D5A64
    CommentaryState& c = w.commentary;
    if (w.ball.possessor >= 0 || c.kicker < 0 || P(w, c.kicker).slot == 0) return 1;
    if (!shotOut(w)) return 0;
    stats(w, 2, 1, c.kicker);
    crowd(w, 7);
    clear(w);
    candidate(w, 0x162, 0x8000, c.kicker);
    passFollowUp(w, 0xc);
    return 1;
}

int cbLongBall(World& w) { // 0x4D5B8C
    CommentaryState& c = w.commentary;
    if (w.ball.possessor >= 0 || c.kicker < 0 || w.match.phase != 9) return 1;
    const std::int32_t apex = w.ball.apexHeight > w.ball.posI.y ? w.ball.apexHeight : w.ball.posI.y;
    if (apex < 0xa2) return 1;
    const Vec3 from{c.kickPos[0], c.kickPos[1], c.kickPos[2]};
    if (octDistance(from, w.ball.posI).dist <= c.reach) return 0;
    if (P(w, c.kicker).slot == 0) {
        if (!ringHas(w, 1, c.kicker, 0xd) && !ringHas(w, 1, c.kicker, 0xe)) {
            crowd(w, 7);
            say(w, 0x3f3, c.kicker);
        }
        return 1;
    }
    if (!laneClear(w, c.aim, c.kicker)) return 1;
    stats(w, 2, 1, c.kicker);
    crowd(w, 7);
    clear(w);
    candidate(w, 0x161, 0x8000, c.kicker);
    passFollowUp(w, 0xb);
    return 1;
}

int runDeferred(World& w, u32 fn) {
    switch (fn) {
    case 0x4D5870: return cbShotWide(w);
    case 0x4D58EC: return cbShotLong(w);
    case 0x4D59A8: return cbShotFar(w);
    case 0x4D5A64: return cbPassOut(w);
    case 0x4D5B8C: return cbLongBall(w);
    default: return 1; // no other writer of 0x6672C0
    }
}

// 0x504FF0: retry the deferred check every pendingGap frames until it returns nonzero.
void serviceDeferred(World& w) {
    CommentaryState& c = w.commentary;
    if (u32(w.time.totalFrames - c.pendingStart) < u32(c.pendingGap) || c.pending == 0) return;
    if (runDeferred(w, c.pending)) c.pending = 0;
    else c.pendingStart = w.time.totalFrames;
}

// ---------------------------------------------------------------- delayed-callback queue 0x6673E4
void queueInit(World& w) { // 0x46AC08 (next/prev are left as they were)
    CommentaryState& c = w.commentary;
    c.freeStack[0] = -1; // null sentinel
    c.freeSp = 1;
    for (int i = 0; i < 5; ++i) {
        CommentaryNode& n = c.nodes[static_cast<std::size_t>(i)];
        n.gap = 0;
        n.fn = 0;
        n.time = 0;
        c.freeStack[c.freeSp++] = i;
    }
    c.head = -1;
}

void queueRemove(World& w, int i) { // 0x46ACFC
    CommentaryState& c = w.commentary;
    CommentaryNode& n = c.nodes[static_cast<std::size_t>(i)];
    if (i == c.head) c.head = n.next;
    if (n.prev >= 0) c.nodes[static_cast<std::size_t>(n.prev)].next = n.next;
    if (n.next >= 0) c.nodes[static_cast<std::size_t>(n.next)].prev = n.prev;
    c.freeStack[c.freeSp++] = i;
    n.prev = -1;
    n.gap = 0;
    n.fn = 0;
    n.next = n.prev;
    n.time = n.gap;
}

// 0x46C544: period kick-off line, 0x2D frames after Match_startPeriod (table 0x46C530).
int periodLine(World& w) {
    if (w.opt.gameMode == 6) return 1;
    static constexpr int kGroup[5] = {0, 0x1dc, 0x1d8, 0x1da, 0x1dd};
    const u32 i = u32(w.match.periodIndex);
    if (i <= 4 && kGroup[i]) say(w, kGroup[i], -1);
    return 1;
}

// 0x4D5FB0: keeper's long kick that crosses halfway (scheduled by 0x4D54F8 after ring kind 0xD).
int keeperLongKick(World& w) {
    const int pp = w.ball.prevPossessor;
    if (pp < 0) return 1;
    const PlayerState& p = P(w, pp);
    if (p.slot != 0 || p.kick.vec.dist <= 0x3c0) return 1;
    if (!((p.posI.z > 0 && p.kick.vec.dz < 0) || (p.posI.z < 0 && p.kick.vec.dz > 0))) return 1;
    clear(w);
    if (w.pitch.halfLength + 0x60 < p.kick.vec.dz) candidate(w, 0x1e0, 0x8000, pp);
    if (lastGroup(w) != 0x1de) candidate(w, 0x1df, 0x8000, pp);
    pick(w);
    return 1;
}

// 0x4D70C4: delayed foul report, 0xB4 frames after 0x4D6BA0 saw a plain foul (tkCall 1).
int foulReport(World& w) {
    CommentaryState& c = w.commentary;
    const int tk = c.tkPlayer, vc = c.tkVictim;
    clear(w);
    int last = 0x199;
    if (w.match.foulInBox == 0) {
        if (half(w, vc, 1) != sideOf(w, vc) && iabs(w.match.foulSpot.z) > w.pitch.thirdLineZ[1] + 0x80) { // 0x4D718E
            candidate(w, 0x1a7, 0x8000, tk);
            candidate(w, 0x1a8, 0x8000, -1);
        }
        if (c.tkStage >= 2 && c.tkFoul) candidate(w, 0x43c, 0x8000, tk); // 0x4D715B
        last = 0x1a6;
    } else if (c.tkStage >= 2 && c.tkFoul) {
        candidate(w, 0x43d, 0x8000, tk);
    }
    candidate(w, last, 0x8000, tk);
    pick(w);
    c.tkLastSaid = w.time.totalFrames;
    c.tkBusy = 0;
    return 1;
}

// 0x4805B0: delayed substitution line, 0xB4 frames after 0x480570. Dropped while a substitution line
// (0x434..0x438) is being said, leaving subLinePlayer set, so no later substitution is reported.
int subLine(World& w) {
    CommentaryState& c = w.commentary;
    const int p = c.subLinePlayer;
    if (p < 0) return 1;
    const int g = lastGroup(w);
    if (g == 0x435 || g == 0x437 || g == 0x438 || g == 0x434 || g == 0x436) return 1;
    clear(w);
    if (P(w, p).slot == 0) {
        candidate(w, 0x436, 0x8000, p); // the keeper
    } else {
        static constexpr int kNth[4] = {0, 0x435, 0x437, 0x438}; // 0x48033E: first / second / third (last allowed)
        const std::int32_t n = c.stats[P(w, p).team][22][0];
        if (n < 3 || (n == 3 && n == w.opt.maxSubs)) candidate(w, kNth[n], 0x8000, p); // n counts up from 0
    }
    candidate(w, 0x434, 0x8000, p);
    pick(w);
    c.subLinePlayer = -1;
    return 1;
}

int runQueued(World& w, u32 fn) {
    switch (fn) {
    case 0x4D5FB0: return keeperLongKick(w);
    case 0x46C544: return periodLine(w);
    case 0x4D70C4: return foulReport(w);
    case 0x4805B0: return subLine(w);
    default: return audioCall(w, fn); // audio-side callbacks (0x46C7DC, 0x4A27AD, 0x4A30BD)
    }
}

// Queue runner (inline after 0x4A16E0 in 0x46A7DC): due callbacks run; 0 keeps the node with a new start.
void queueRun(World& w) {
    CommentaryState& c = w.commentary;
    for (int i = c.head; i >= 0;) {
        CommentaryNode& n = c.nodes[static_cast<std::size_t>(i)];
        const int next = n.next;
        if (u32(w.time.totalFrames - n.time) >= u32(n.gap) && n.fn) {
            if (runQueued(w, n.fn) == 0) n.time = w.time.totalFrames;
            else queueRemove(w, i);
        }
        i = next;
    }
}

// ---------------------------------------------------------------- kick tree 0x4D54F8
void kickAim(World& w, int pid) { // shared head of 0x4D55A0 / 0x4D5754
    CommentaryState& c = w.commentary;
    const PlayerState& p = P(w, pid);
    c.aim[0] = p.posI.x + p.kick.vec.dx;
    c.aim[2] = p.posI.z + p.kick.vec.dz; // aim[1] = the exe's never-written [esp+4]: left as it was
    c.reach = (p.kick.vec.dist >> 1) + (static_cast<std::int32_t>(w.rand2.next() & 1) - 1) * 0x30;
}

// The aim crosses halfway (or ends within 0x20 of it): sign(posI.z) against sign(aim z).
bool crossesHalfway(std::int32_t z, std::int32_t az) {
    return iabs(az) < 0x20 || (z < 0 && az > 0) || (z > 0 && az < 0);
}

void kickShot(World& w, int pid) { // 0x4D55A0 (kind 4)
    CommentaryState& c = w.commentary;
    kickAim(w, pid);
    const PlayerState& p = P(w, pid);
    const int side = sideOf(w, pid);
    if (half(w, pid, -1) == side) {
        if (u32(iabs(c.aim[0])) > u32(w.pitch.halfWidth + w.ball.radius) && iabs(c.aim[2]) < w.pitch.penAreaLineZ) {
            shotLane(w);
            arm(w, 0x4D5870);
        } else if (crossesHalfway(p.posI.z, c.aim[2])) {
            arm(w, 0x4D58EC);
        }
    } else {
        if (c.prevKicker < 0 || P(w, c.prevKicker).team != p.team) return; // 0x4D56BC / 0x4D56C5: no ring write
        const std::int32_t adz = iabs(p.kick.vec.dz);
        if (adz > iabs(p.kick.vec.dx) && adz > 0xf0 &&
            ((side == 1 && p.kick.vec.dz < 0) || (side == 0 && p.kick.vec.dz > 0)) && p.kick.vec.dist >= 0x60 &&
            !Pitch_inPenaltyArea(w, p.posI))
            arm(w, 0x4D59A8);
    }
    Commentary_ringWrite(w, pid, 4);
}

void kickPass(World& w, int pid) { // 0x4D5754
    CommentaryState& c = w.commentary;
    kickAim(w, pid);
    if (half(w, pid, -1) != sideOf(w, pid)) return;
    if (u32(iabs(c.aim[0])) > u32(w.pitch.halfWidth + w.ball.radius) && iabs(c.aim[2]) < w.pitch.penAreaLineZ) {
        shotLane(w);
        arm(w, 0x4D5A64);
    } else if (crossesHalfway(P(w, pid).posI.z, c.aim[2])) {
        arm(w, 0x4D5B8C);
    }
}

// ---------------------------------------------------------------- touch detectors
// 0x4D9790 (EAX passer = ball.prevPossessor, EDX receiver): a pass from the passer's attacking third, kicked
// from wider than the penalty area, received inside the box and within the goal-area width.
bool crossReceived(World& w, int passer, int recv) {
    if (passer < 0 || recv < 0 || passer != w.ball.prevPossessor) return false;
    if (half(w, passer, 1) == sideOf(w, passer)) return false;
    if (iabs(w.commentary.kickPos[0]) <= w.pitch.penAreaHalfWidth) return false;
    if (half(w, recv, 1) == sideOf(w, recv)) return false;
    const PlayerState& r = P(w, recv);
    return Pitch_inPenaltyArea(w, r.posI) && iabs(r.posI.x) < w.pitch.goalAreaHalfWidth;
}

// 0x4D6364 (EAX passer, EDX receiver, same team): completed pass.
void passCompleted(World& w, int k, int recv) {
    CommentaryState& c = w.commentary;
    const PlayerState& r = P(w, recv);
    const OctDist d = octDistance(Vec3{c.kickPos[0], c.kickPos[1], c.kickPos[2]}, r.posI);
    int ev = -1;
    if (d.dist <= 0x80) {
        Commentary_ringAppend(w, recv);
        return;
    }
    if (k != w.ball.prevPossessor || u32(c.looseFrames) > 60u || c.f27c != 0) return; // 60.0 0x5749B0
    if (ringHas(w, 1, k, 6)) {
        Commentary_ringAppend(w, recv);
        crowd(w, 0);
        stats(w, 1, 0, k);
        return;
    }
    const int pp = w.ball.prevPossessor;
    if (pp >= 0 && P(w, pp).slot == 0) return;
    if (ringHas(w, 1, k, 5)) {
        crowd(w, 0);
        stats(w, 1, 0, k);
        Commentary_ringAppend(w, recv);
        return;
    }
    clear(w);
    if (c.kickKind == 0xe) {
        candidate(w, 0x169, 0x8000, k);
        pick(w);
        Commentary_ringAppend(w, recv);
        crowd(w, 0);
        stats(w, 1, 0, k);
        return;
    }
    if (crossReceived(w, k, recv) && (ringHas(w, 1, k, 0) || ringHas(w, 1, k, 0xa) || ringHas(w, 1, k, 4))) {
        ev = 0;
        if (!inGoalArea(w, r.posI)) {
            candidate(w, 0x3cb, 0x8000, k);
            pick(w);
            crowd(w, 0xf);
            Commentary_ringWrite(w, recv, 0xf);
            return;
        }
        stats(w, 3, 0, k);
        Commentary_ringWrite(w, recv, 0xf);
    }
    if (Pitch_inPenaltyArea(w, r.posI)) {
        pick(w);
        if (ev != -1) {
            stats(w, 1, 0, k);
            crowd(w, ev);
        }
        Commentary_ringAppend(w, recv);
        return;
    }
    if (d.dist <= 0x140) {
        if (ev != -1) {
            stats(w, 1, 0, k);
            crowd(w, ev);
        }
        Commentary_ringAppend(w, recv);
        return;
    }
    const int ks = sideOf(w, k);
    if (half(w, recv, -1) != sideOf(w, recv) && iabs(d.dz) > iabs(d.dx) &&
        ((ks == 1 && d.dz < 0) || (ks == 0 && d.dz > 0))) {
        if (d.dist >= 0x5a0) {
            candidate(w, 0x3cc, 0x8000, k);
            stats(w, 2, 0, k);
            ev = 3;
        } else {
            candidate(w, 0x3ce, 0x8000, k);
            stats(w, 1, 0, k);
            ev = 0;
        }
    }
    if (ev != -1) crowd(w, ev);
    pick(w);
}

// 0x4D68BC (EAX receiver, EDX passer, EBX/ECX = kick-spot->receiver dx/dz): a passer's team-mate was
// within 0x72 of the receiver's direction (seen from the kick spot), so the ball was cut out of a pass to him.
bool passTargetNear(World& w, int recv, int k, std::int32_t dx, std::int32_t dz) {
    const auto wrap = [](std::int32_t a) { a &= 0x3ff; return a > 0x200 ? a - 0x400 : a; };
    const std::int32_t a = wrap(atan2i(dx, dz));
    const PlayerState& r = P(w, recv);
    std::int32_t best = 99999;
    const TeamState& t = w.teams[static_cast<std::size_t>(P(w, k).team)];
    const Vec3 from{w.commentary.kickPos[0], w.commentary.kickPos[1], w.commentary.kickPos[2]};
    for (int i = 0; i < t.playerCount; ++i) {
        const int q = t.players[i];
        const PlayerState& o = P(w, q);
        if (iabs(o.posI.z) - iabs(r.posI.z) < 0x60 || o.slot == 0 || q == k) continue;
        if (half(w, q, 1) == sideOf(w, q)) continue;
        const OctDist d = octDistance(from, o.posI);
        const std::int32_t b = wrap(atan2i(d.dx, d.dz));
        if (d.dist <= 0x60 || d.dist >= 0x960) continue;
        const std::int32_t diff = iabs(a - b);
        if (best >= diff) best = diff;
    }
    return best < 0x72;
}

// 0x4D66BC (EAX passer, EDX receiver of the other team): interception.
void passIntercepted(World& w, int k, int recv) {
    CommentaryState& c = w.commentary;
    const PlayerState& r = P(w, recv);
    const OctDist d = octDistance(Vec3{c.kickPos[0], c.kickPos[1], c.kickPos[2]}, r.posI);
    if (d.dist <= 0xb0) {
        Commentary_ringAppend(w, recv);
        return;
    }
    if (u32(c.looseFrames) > 0x3cu) return;
    const int pp = w.ball.prevPossessor;
    if (pp >= 0 && P(w, pp).slot == 0) return;
    if (pp >= 0 && r.team == P(w, pp).team) return;
    clear(w);
    if (ringHas(w, 1, k, 5)) {
        if (!Pitch_inPenaltyArea(w, r.posI)) {
            candidate(w, 0x158, 0x8000, k);
            stats(w, -1, 0, k);
        }
    } else if (c.f278 == 0) {
        stats(w, 2, 1, recv);
        stats(w, -1, 0, k);
        if (passTargetNear(w, recv, k, d.dx, d.dz)) candidate(w, 0x166, 0x8000, recv);
        else if (!Pitch_inPenaltyArea(w, r.posI)) candidate(w, 0x167, 0x8000, recv);
        if (half(w, k, -1) == sideOf(w, k) && u32(Player_cachedDistance(w, k, recv)) > 0x5a0u &&
            iabs(d.dz) > iabs(d.dx) && !Pitch_inPenaltyArea(w, r.posI))
            candidate(w, 0x3cd, 0x8000, k);
    }
    if (half(w, recv, -1) != sideOf(w, recv)) crowd(w, 0);
    pick(w);
}

// ---------------------------------------------------------------- possession tracker
// 0x4D9C48 (EAX runner): the runner got past the nearest defender ahead of the ball (statics 0x58B670 /
// 0x58B674: defender, stage 0 level / 1 behind / 2 passed by more than 0x30).
bool beatDefender(World& w, int pid) {
    CommentaryState& c = w.commentary;
    const int d = Team_aheadOfBallPick(w, w.teams[static_cast<std::size_t>(P(w, pid).team)].opponent, 0);
    if (d < 0 || P(w, d).distBall > 0x150) return false;
    if (d != c.contestDefender) c.contestDefender = d, c.contestStage = 0;
    const std::int32_t rz = iabs(P(w, pid).posI.z), dz = iabs(P(w, d).posI.z);
    if (c.contestStage >= 1) {
        if (c.contestStage > 1 || rz - dz <= 0x30) return false;
        c.contestStage = 2;
        return true;
    }
    if (rz <= dz) c.contestStage = 1;
    return false;
}

// 0x4D9968 (EAX holder, the same as last frame): forward run with the ball.
void dribbleRun(World& w, int h) {
    CommentaryState& c = w.commentary;
    if (h < 0 || c.f27c != 0) return;
    const PlayerState& p = P(w, h);
    if (Pitch_inPenaltyArea(w, p.posI) || p.slot == 0) return;
    const int side = sideOf(w, h);
    if ((p.posI.z >= 0 ? 1 : 0) == side) return;
    if (iabs(p.m98) > iabs(p.m9c)) return;
    if (p.posI.z > 0 && p.m9c < 0) return;
    if (p.posI.z < 0 && p.m9c > 0) return;
    if (p.speed < 0x28000 || p.distBall > 0x50) return;
    c.runFrames += w.time.simFrames;
    clear(w);
    if (half(w, h, 1) != side && beatDefender(w, h)) {
        crowd(w, 8);
        stats(w, 3, 0, h);
        if (iabs(p.posI.z) < w.pitch.penAreaLineZ - 0xa0) {
            if (h == w.match.skillPlayer) candidate(w, 0x168, 0x8000, w.match.skillPlayer);
            candidate(w, 0x16a, 0x8000, h);
        }
    }
    // fild qword >= 150.0 (0x5749B8) past the third line, else >= 240.0 (0x5749C0) past halfway.
    const bool name = (half(w, h, 1) != side && u32(c.runFrames) >= 150u) ||
                      (half(w, h, -1) != side && u32(c.runFrames) >= 240u);
    if (!name) {
        pick(w);
        return;
    }
    nameCarrier(w, h);
    Commentary_ringWrite(w, h, 0xa);
    if (h != c.lastDribbler) {
        c.lastDribbler = h;
        stats(w, 2, 0, h);
        candidate(w, 0x16b, 0x8000, h);
        if (half(w, h, 1) != side) crowd(w, 8);
    }
    pick(w);
}

// 0x46A9C4 (phase 9 only).
void tracker(World& w) {
    CommentaryState& c = w.commentary;
    if (w.match.phase != 9) return;
    const int h = w.ball.possessor;
    if (h < 0) {
        if (w.ball.posI.y >= 8) c.looseFrames = 0;
        else {
            c.looseFrames += w.time.simFrames;
            if (c.looseFlag == 0) c.looseFlag = 1;
        }
        w.match.skillPlayer = -1;
        return;
    }
    c.heldFrames += w.time.simFrames;
    if (h == c.trackHolder) {
        dribbleRun(w, h);
    } else { // 0x46AA52..0x46AAD7 compute half tests whose results are unused
        c.trackHolder = h;
        w.match.skillPlayer = -1;
        c.runFrames = 0;
        nameCarrier(w, h);
    }
    c.looseFlag = 0;
}

// 0x46A850: period class from the elapsed seconds (u16 thresholds 0x667038..).
void periodClass(World& w) {
    CommentaryState& c = w.commentary;
    if (w.opt.gameMode == 6) return;
    if (w.match.periodType == 3) {
        c.periodClass = 4;
        return;
    }
    const u32 e = u32(w.match.elapsedSec);
    if (e <= c.periodTh[1]) {
        c.periodClass = 0;
        if (e > c.periodTh[0]) c.periodClass = 1;
    } else {
        c.periodClass = 2;
        if (e > c.periodTh[2]) c.periodClass = 3;
    }
}

// 0x46A8D0: ball zone 0x46A914 and the highest ball seen.
void ballZone(World& w) {
    CommentaryState& c = w.commentary;
    const std::int32_t ax = iabs(w.ball.posI.x), az = iabs(w.ball.posI.z);
    const bool wide = ax > c.zoneX;
    if (az > c.zoneZ) c.zone = az > c.zoneZ34 ? (wide ? 1 : 0) : (wide ? 3 : 2);
    else c.zone = az > c.zoneZ4 ? (wide ? 5 : 4) : (wide ? 7 : 6);
    const std::int32_t m = w.ball.apexHeight > w.ball.posI.y ? w.ball.apexHeight : w.ball.posI.y;
    if (u32(m) > u32(c.maxApex)) c.maxApex = m;
}

// 0x46C60C (match over): +5 to every squad member of the winner, clean-sheet bonus to an on-pitch keeper.
void matchOverBonus(World& w) {
    CommentaryState& c = w.commentary;
    const auto winner = [&w]() -> int { // 0x46D2C8: 0 / 1 winner, 2 draw (shoot-out goals in period type 3)
        const u32 a = u32(w.match.periodType == 3 ? w.match.so.goals[0] : w.match.score[0]);
        const u32 b = u32(w.match.periodType == 3 ? w.match.so.goals[1] : w.match.score[1]);
        return a > b ? 0 : a < b ? 1 : 2;
    };
    for (int t = 0; t < 2; ++t) {
        const int n = w.data ? static_cast<int>(w.data->sheets[t].squad.size()) : 0; // 0x65EF60 non-null
        for (int k = 0; k < 22 && k < n; ++k) {
            const int p = Team_playerBySquad(w, t, k);
            if (p >= 0 && P(w, p).slot == 0 && (w.match.periodType == 3 || w.match.score[0] != w.match.score[1]) &&
                w.match.score[t == 0 ? 1 : 0] == 0) {
                const u32 m = u32(w.opt.halfLengthMinutes);
                c.stats[t][k][1] += m <= 6 ? 4 : m <= 10 ? 8 : m <= 20 ? 15 : 30;
            }
            if (t == winner()) c.stats[t][k][0] += 5;
        }
    }
}

} // namespace

// ---------------------------------------------------------------- ring 0x666FE8
void Commentary_ringAppend(World& w, int pid) { // 0x505188
    if (pid < 0) return;
    CommentaryState& c = w.commentary;
    c.ringFresh = 0;
    const bool outfield = P(w, pid).slot != 0;
    if (outfield) c.f27c = c.f39c = 0;
    if (c.f280 == 1 && outfield) c.f280 = 0;
    if (c.f284 == 1) c.f284 = 0;
    if (pid != c.ring[c.ringIndex].player) {
        c.ringIndex = c.ringIndex < 4 ? static_cast<std::uint16_t>(c.ringIndex + 1) : 0;
        c.ring[c.ringIndex].kind = 0;
        c.ring[c.ringIndex].player = pid;
    }
}

void Commentary_ringWrite(World& w, int pid, int kind) { // 0x505084
    if (pid < 0) return;
    CommentaryState& c = w.commentary;
    c.ringFresh = 0;
    if (pid != c.ring[c.ringIndex].player) {
        Commentary_ringAppend(w, pid);
        c.ring[c.ringIndex].kind = static_cast<std::uint16_t>(kind);
        c.ring[c.ringIndex].player = pid;
        return;
    }
    if (c.ring[c.ringIndex].kind != 0xf) c.ring[c.ringIndex].kind = static_cast<std::uint16_t>(kind);
    if (kind == 0) c.f284 = c.f280 = c.f27c = 0;
}

void Commentary_schedule(World& w, std::uint32_t fn, int gap) { // 0x46AC74
    CommentaryState& c = w.commentary;
    if (fn == 0) return;
    // shortcut: the exe pops below its null sentinel (heap word before the stack) with more than 5 pending
    // callbacks; never seen, stop there instead.
    if (c.freeSp <= 0) return;
    const int i = c.freeStack[--c.freeSp];
    if (i < 0) return;
    CommentaryNode& n = c.nodes[static_cast<std::size_t>(i)];
    if (c.head >= 0) {
        n.prev = -1;
        n.next = c.head;
        c.nodes[static_cast<std::size_t>(c.head)].prev = i;
    } else {
        n.next = n.prev = -1;
    }
    c.head = i;
    n.fn = fn;
    n.gap = gap;
    n.time = w.time.totalFrames;
}

// ---------------------------------------------------------------- hooks
void Commentary_matchLoad(World& w) { // 0x46A4F4
    CommentaryState& c = w.commentary;
    queueInit(w);
    // 0x46A534
    c.f014 = 1;
    c.ringFresh = 0;
    c.looseFlag = 1;
    c.f334 = 0;
    c.zone = 6;
    c.maxApex = c.looseFrames = 0;
    c.trackHolder = c.lastDribbler = w.match.skillPlayer = -1;
    c.f27c = c.f280 = c.f284 = c.f278 = 0;
    c.prevKicker = c.kicker = -1;
    c.laneZ0 = c.laneZ1 = c.laneX1 = c.laneX0 = 0;
    c.f308 = c.f30c = c.f310 = c.f314 = 0;
    c.kickKind = 0;
    c.tkBusy = c.tkFoul = c.tkTouch = c.tkInjured = c.tkBooked = 0;
    c.tkPlayer = c.tkVictim = -1;
    c.f318 = c.f320 = 0; // 0x46A613 / 0x46A61F
    c.subLinePlayer = -1; // 0x46A619
    c.tkWin = c.tkCall = c.tkRef = c.tkFouls = c.tkStage = 0;
    c.f32c = 0;
    c.f33c = static_cast<std::int32_t>(w.rand2.next() % 0x169 + 0xf0);
    c.f340 = static_cast<std::int32_t>(w.rand2.next() % 0xb5 + 0xb4);
    clearStats(w, 0);
    clearStats(w, 1);
    Commentary_ringClear(w);
    audioCall(w, 0x46A4F4); // 0x4A1114 / 0x503F2C / 0x4A1418 / 0x505240 and the Director's 0x46A534 globals
}

void Commentary_ringClear(World& w) { // 0x504FBC
    CommentaryState& c = w.commentary;
    for (ActionRingEntry& e : c.ring) e.kind = 0, e.player = -1;
    c.ringIndex = 0;
}

int Commentary_audioCall(World& w, std::uint32_t fn, int pid) { return audioCall(w, fn, pid); }

void Commentary_matchInit(World& w) { // 0x46A704
    CommentaryState& c = w.commentary;
    c.zoneX = w.pitch.halfWidth >> 1; // 0x46A728
    c.zoneZ = w.pitch.halfLength >> 1;
    c.zoneZ4 = w.pitch.halfLength >> 2;
    c.zoneZ34 = c.zoneZ4 + c.zoneZ;
    c.timer58f864 = static_cast<std::uint16_t>(w.rng.next() & 0xf); // 0x58F868 = 0 (no traced reader)
    audioCall(w, 0x46A704); // 0x4A1114
}

void Commentary_periodInit(World& w) { // 0x46A760
    CommentaryState& c = w.commentary;
    const u32 d = u32(w.match.durationSec); // 0x46A790
    c.periodTh[0] = static_cast<std::uint16_t>(d >> 2);
    c.periodTh[1] = static_cast<std::uint16_t>(d >> 1);
    c.periodTh[2] = static_cast<std::uint16_t>((d >> 2) + (d >> 1));
    c.heldFrames = c.runFrames = c.f28c = 0;
    c.f290 = 0;
    audioCall(w, 0x46A760); // 0x4A1498 and the Director's 0x504F54 globals
    Commentary_schedule(w, 0x46C544, 0x2d); // 0x504F54
    c.pendingStart = 0;
    c.f368 = c.f334 = 0;
    c.tkLastSaid = 0; // 0x504F73
    c.pendingGap = 0;
    c.pending = 0;
}

void Commentary_periodEnd(World& w) { // 0x46A7D4 -> 0x46C5B8
    CommentaryState& c = w.commentary;
    if (w.opt.presentationMode != 0) return;
    if (w.match.status & 0x10) matchOverBonus(w);
    c.f368 = 1;
    c.f308 = 0;
    // Period-end speech table 0x46B010 [periodIndex] (golden goal: [1]); periodIndex <= 5 in every period table.
    static constexpr u32 kIntro[6] = {0x46C704, 0x46C81C, 0x46C874, 0x46C8B4, 0x46C8F4, 0x46B2E6};
    const u32 i = w.opt.gameMode == 6 ? 1 : u32(w.match.periodIndex);
    if (i < 6) audioCall(w, kIntro[i]);
}

void Commentary_frame(World& w) { // 0x46A7DC
    periodClass(w);
    ballZone(w);
    tracker(w);
    audioCall(w, 0x4806EC); // 0x504FE4: score-line / clock speech
    audioCall(w, 0x48082C);
    serviceDeferred(w);     // 0x504FF0
    if (auto* s = w.commentarySink) s->frame(); // 0x4A16E0
    queueRun(w);
}

void Commentary_kick(World& w, int pid, int kind) { // 0x4D54F8
    if (pid < 0) return;
    CommentaryState& c = w.commentary;
    c.kickKind = static_cast<std::uint8_t>(kind);
    c.f310 = c.f30c = c.f314 = 0;
    c.pending = 0;
    c.prevKicker = c.kicker;
    c.kicker = pid;
    const Vec3& q = P(w, pid).posI;
    c.kickPos[0] = q.x, c.kickPos[1] = q.y, c.kickPos[2] = q.z;
    if ((kind & 0xff) == 4) kickShot(w, pid);
    else if (ringHas(w, 1, pid, 0xd)) Commentary_schedule(w, 0x4D5FB0, 0x3c);
    else if (!ringHas(w, 1, pid, 6)) kickPass(w, pid);
}

void Commentary_firstTouch(World& w, int pid) { // 0x4D6054
    CommentaryState& c = w.commentary;
    const int k = c.kicker;
    if (k < 0 || pid < 0 || w.match.phase != 9 || k == pid) return;
    if (half(w, pid, -1) == sideOf(w, pid)) return;
    if (ringHas(w, 2, k, 9)) return;
    if (w.ball.f04[0] < 0xa0) return;
    clear(w);
    if (P(w, k).team == P(w, pid).team && crossReceived(w, k, pid) &&
        (ringHas(w, 2, k, 0) || ringHas(w, 2, k, 0xa) || ringHas(w, 2, k, 4))) {
        if (!inGoalArea(w, P(w, pid).posI)) {
            candidate(w, 0x3cb, 0x8000, k);
            crowd(w, 0);
        }
        stats(w, 3, 0, k);
        Commentary_ringWrite(w, pid, 0xf);
        pick(w);
        return;
    }
    if (!Pitch_inPenaltyArea(w, P(w, pid).posI)) candidate(w, 0x1fe, 0x8000, pid);
    pick(w);
}

void Commentary_touch(World& w, int pid) { // 0x4D61BC
    CommentaryState& c = w.commentary;
    const int k = c.kicker;
    c.prevKicker = k;
    c.kicker = -1;
    if (k < 0 || pid < 0) return;
    for (int kind : {0xb, 0xc, 2, 1, 4, 3, 1, 0xd})
        if (ringHas(w, 1, k, kind)) return;
    if (w.match.phase != 9) return;
    if (k == pid) {
        Commentary_ringWrite(w, pid, 0);
        return;
    }
    const PlayerState& kp = P(w, k);
    const PlayerState& r = P(w, pid);
    if (kp.team == r.team && kp.slot == 0 && (r.posI.z >= 0 ? 1 : 0) != sideOf(w, pid)) crowd(w, 0);
    if (kp.slot != 0 && r.slot != 0 && !ringHas(w, 1, k, 9)) {
        if (kp.team == r.team) {
            passCompleted(w, k, pid);
        } else {
            const int pp = w.ball.prevPossessor;
            if (pp >= 0 && P(w, pp).team != r.team) passIntercepted(w, k, pid);
        }
    }
    Commentary_ringAppend(w, pid);
}

void Commentary_4D4400(World& w, int pid) {
    if (pid < 0) return;
    if (w.match.periodType == 3) audioCall(w, 0x4803E0, pid); // shoot-out kick line
    else if (w.match.card != 0) say(w, 0x19a, pid);
    Commentary_ringWrite(w, pid, 7);
}

void Commentary_4D458C(World& w, int pid) { Commentary_ringWrite(w, pid, 6); }
void Commentary_4D539C(World& w, int pid) { Commentary_ringWrite(w, pid, 5); }

void Commentary_foul(World& w, int pid) { // 0x4D45A0
    if (pid < 0) return;
    clear(w);
    const int last = w.teams[static_cast<std::size_t>(w.teams[static_cast<std::size_t>(P(w, pid).team)].opponent)].f1bc;
    if (last >= 0) {
        if (u32(iabs(P(w, pid).posI.z - P(w, last).posI.z)) < 0x40u) candidate(w, 0x3c9, 0x2b, pid);
        else candidate(w, 0x3ca, 0x2a, pid);
    }
    candidate(w, 0x3ca, 0x8000, pid);
    pick(w);
    Commentary_ringWrite(w, pid, 8);
}

// ---------------------------------------------------------------- tackle / foul report chain
void Commentary_4D6A40(World& w, int tackler, int victim) {
    CommentaryState& c = w.commentary;
    if (tackler < 0 || victim < 0 || c.tkBusy != 0) return;
    c.tkPlayer = tackler;
    c.tkVictim = victim;
    c.tkFoul = c.tkTouch = 0;
    c.tkStage = c.tkWin = 0;
    c.tkBooked = 0;
    c.tkInjured = w.attrs[static_cast<std::size_t>(P(w, victim).attr)].at(0x40) & 1;
    c.tkRef = c.tkCall = 0;
}

void Commentary_4D6AAC(World& w, int stage) {
    CommentaryState& c = w.commentary;
    if (c.tkPlayer < 0 || c.tkVictim < 0) return;
    c.tkStage = static_cast<std::uint8_t>(stage);
    if (c.tkStage >= 2) ++c.tkFouls;
}

void Commentary_4D6AD0(World& w) { w.commentary.tkFoul = 1; }
void Commentary_4D6ADC(World& w, int won) { w.commentary.tkWin = static_cast<std::uint8_t>(won); }

void Commentary_4D6AF0(World& w, int verdict) {
    CommentaryState& c = w.commentary;
    if (c.tkRef == 0) c.tkRef = static_cast<std::uint8_t>(verdict);
}

void Commentary_4D6B00(World& w, int call) {
    CommentaryState& c = w.commentary;
    c.tkCall = static_cast<std::uint8_t>(call);
    if (c.tkCall != 0) c.tkBusy = 1;
    const int off = w.match.offender;
    if (off < 0) return;
    const int t = P(w, off).team;
    const int sq = w.attrs[static_cast<std::size_t>(P(w, off).attr)].squadIndex;
    if (c.tkCall == 2) { // 0x4D6B25: yellow for an already booked player
        if (w.attrs[static_cast<std::size_t>(t * kSquadMax + sq)].at(0x40) & 2) {
            c.tkBooked = 1;
            ++c.stats[t][22][2];
        }
    } else if (c.tkCall == 3) {
        ++c.stats[t][22][2];
    }
}

void Commentary_4D6BA0(World& w) {
    CommentaryState& c = w.commentary;
    const int tk = c.tkPlayer, vc = c.tkVictim;
    c.f318 = 0;
    if (tk < 0 || vc < 0 || P(w, tk).slot == 0) return;
    const int pos = w.ball.possessor;
    if (pos >= 0 && P(w, pos).slot == 0 && c.tkCall == 0) return;
    if (tk == vc) {
        c.tkStage = 2;
        c.tkFoul = c.tkTouch = 0;
        c.tkRef = c.tkWin = 0;
    }
    // 0x4D6C1B / 0x4D6F37: discipline points
    int pts = 0;
    if (c.tkCall == 1) pts = w.match.foulInBox ? -25 : -4;
    else if (c.tkBooked) pts = -25;
    else if (c.tkCall == 3) pts = -50;
    else if (c.tkCall == 2) pts = -8;
    if (pts) stats(w, pts, 1, tk);
    // 0x4D6C46: crowd reaction
    int e = -1;
    if (c.tkCall != 0) {
        e = (P(w, vc).slot == 0 || w.rand2.next() % 10 < 4) ? 4 : 0xc;
    } else if (P(w, vc).slot == 0) {
        e = 4;
    } else if (c.tkStage >= 2) {
        e = P(w, tk).team == 1 ? 4 : 1;
    } else if ((c.tkWin == 2 && c.tkStage == 1) || (c.tkTouch != 0 && c.tkWin >= 1)) {
        e = 1;
    }
    if (e >= 0) crowd(w, e);
    clear(w);
    if (c.tkCall != 0 || tk == vc) { // 0x4D7089
        if (c.tkCall == 1) {
            Commentary_schedule(w, 0x4D70C4, 0xb4);
            return;
        }
        if (c.tkCall != 0) {
            c.f318 = 1;
            return;
        }
    } else {
        if (c.f27c != 0 || c.kickKind == 3) return;
        if (c.tkWin == 2) {
            stats(w, 1, 1, vc);
            if (half(w, vc, -1) == sideOf(w, vc)) stats(w, -1, 0, vc);
        }
        if (c.tkStage == 3 && c.tkInjured == 0) { // 0x4D7010
            candidate(w, 0x440, 0x41, tk);
            c.tkBusy = 0;
            c.tkLastSaid = w.time.totalFrames;
            pick(w);
            return;
        }
        if (u32(w.time.totalFrames - c.tkLastSaid) < 0x1a4u) return;
        const bool tkHalf = half(w, tk, -1) == sideOf(w, tk);
        if (c.tkWin >= 1 && c.tkStage == 0 && tkHalf) {
            candidate(w, 0x163, 0x8000, c.kicker);
            candidate(w, 4, 0x8000, c.kicker);
        }
        if (c.tkWin == 2 && c.tkStage == 1) {
            if (tkHalf) {
                candidate(w, 0x165, 0x8000, tk);
            } else if (w.rand2.next() % 10 >= 3) { // 0x4D704B
                candidate(w, 0x441, 0x8000, tk);
                candidate(w, 0x3f, 0x8000, tk);
            }
        }
        if (c.tkWin == 2 && c.tkStage >= 2) candidate(w, 0x43e, 0x8000, tk);
        if (c.tkWin == 1 && c.tkStage >= 2) candidate(w, 0x40, 0x8000, tk);
        if (c.tkWin >= 1 && c.tkStage >= 2) candidate(w, 0x43f, 0x8000, tk);
        if (c.tkWin == 0 && c.tkStage <= 1 && vc == w.ball.possessor) {
            if (c.tkTouch) candidate(w, 0x442, 0x8000, tk);
            if (tkHalf) candidate(w, 5, 0x8000, tk);
        }
        if (c.tkWin == 0 && c.tkStage >= 2) {
            candidate(w, 7, 0x8000, tk);
            candidate(w, 0x19d, 0x8000, tk);
        }
        if (c.tkStage >= 2 && c.tkFouls >= w.rand2.next() % 5 + 10 && w.match.periodIndex >= 1)
            candidate(w, 0x42, 0x8000, tk);
        c.tkBusy = 0;
    }
    if (w.commentarySink && w.commentarySink->candidateCount() != 0) c.tkLastSaid = w.time.totalFrames; // 0x4D6F18
    pick(w);
}

void Commentary_4D9D20(World& w) {
    CommentaryState& c = w.commentary;
    const int tk = c.tkPlayer;
    c.f318 = 0;
    if (tk < 0 || c.tkVictim < 0) return;
    clear(w);
    const int t = P(w, tk).team;
    const auto sentOffLine = [&] { // 0x4D9D6A / 0x4D9EA2: fifth dismissal
        c.f368 = 0;
        c.f334 = 1;
        say(w, 0x3e9, -1);
    };
    if (c.tkBooked) {
        if (c.stats[t][22][2] == 5) sentOffLine();
        else candidate(w, 0x1a2, 0x8000, tk);
    } else if (c.tkCall == 2) {
        candidate(w, 0x19f, c.tkRef >= 2 ? 0x3d : 0x8000, tk);
    } else if (c.tkCall == 3) {
        if (c.stats[t][22][2] == 5) {
            sentOffLine();
        } else {
            if (w.teams[static_cast<std::size_t>(t)].playerCount == 0xb) candidate(w, 0x19c, 0x8000, tk);
            const std::uint32_t pi = static_cast<std::uint32_t>(w.match.periodIndex);
            if (u32(w.match.score[0] - w.match.score[1]) <= 1 && (pi > 1 || (pi == 1 && c.periodClass >= 2)) &&
                w.opt.gameMode != 6)
                candidate(w, 0x19e, 0xa, tk); // 0x4D9EF9
            if (c.tkRef == 3) candidate(w, 0x1a0, 0x8000, tk);
            if (c.tkRef == 2) candidate(w, 0x1a1, 0x8000, tk);
            candidate(w, 0x19e, 0x8000, tk);
        }
    }
    pick(w); // 0x4D9D88
    c.tkLastSaid = w.time.totalFrames;
    c.tkBusy = 0;
}

// ---------------------------------------------------------------- set pieces
void Commentary_4D90D8(World& w, int pid) {
    if (pid < 0) return;
    CommentaryState& c = w.commentary;
    if (c.f278 == 0) { // first flag of the match clears both teams' rows 0..21
        for (auto& team : c.stats)
            for (int i = 0; i < 22; ++i) team[i][2] = 0;
        c.f278 = 1;
    }
    const PlayerState& p = P(w, pid);
    c.stats[p.team][w.attrs[static_cast<std::size_t>(p.attr)].squadIndex][2] = 1;
}

void Commentary_4D444C(World& w, int pid) {
    if (pid < 0 || w.match.foulClass == 3) return;
    if (ringHas(w, 1, w.match.offender, 8)) return;
    clear(w);
    const int t = P(w, pid).team;
    if (half(w, pid, 1) != sideOf(w, pid) && iabs(w.match.foulSpot.z) > w.pitch.thirdLineZ[1] + 0x80) { // 0x4D44B6
        candidate(w, 0xb, 0x8000, pid);
        const std::int32_t own = w.match.score[t], opp = w.match.score[t == 0 ? 1 : 0];
        const std::uint32_t pi = static_cast<std::uint32_t>(w.match.periodIndex);
        if (iabs(own - opp) <= 1 && own >= opp &&
            (pi > 1 || (pi == 1 && (w.commentary.periodClass == 2 || w.commentary.periodClass == 3))) &&
            w.opt.gameMode != 6)
            candidate(w, 0xc, 0x8000, pid); // 0x4D456F
    }
    pick(w);
}

void Commentary_4D53B0(World& w, int pid) {
    if (w.commentary.f30c == 0) say(w, 0x1de, pid);
}

void Commentary_4D5250(World& w, int pid) {
    const std::int32_t ph = w.match.phase;
    if (ph == 1) { // 0x4D52A0 throw-in
        if (pid < 0 || ringHas(w, 2, -1, 0xb) || ringHas(w, 2, -1, 0xc) || ringHas(w, 2, -1, 2) || ringHas(w, 2, -1, 1))
            return;
        clear(w);
        const std::int32_t z = w.ball.posAtTouch.z;
        const int side = w.teams[static_cast<std::size_t>(P(w, pid).team)].side;
        if (((z > 0 && side == 0) || (z < 0 && side == 1)) && iabs(z) >= w.pitch.penAreaLineZ - 0x50)
            candidate(w, 0x444, 0x8000, pid); // 0x4D5329: deep in the opponents' half
        candidate(w, 0x445, 0x8000, pid);
        pick(w);
    } else if (ph == 2) { // corner
        if (ringHas(w, 1, -1, 0xc)) crowd(w, 7);
        say(w, 0x159, pid);
    }
}

// ---------------------------------------------------------------- shot ended (ball crossed a line)
namespace {

// Goal mark (stamp 6) still ahead in the forecast ring.
bool goalAhead(World& w) {
    const BallState& b = w.ball;
    return b.stamp[6] != -1 && Ball_ringIndex(w, b.stamp[6] - b.consumed) >= 0;
}

// 0x4D49C8: header off target.
void headerWide(World& w, int pid) {
    const std::int32_t ax = iabs(w.ball.posAtTouch.x);
    if (ax <= w.pitch.penAreaHalfWidth) crowd(w, 6);
    stats(w, -15, 0, pid);
    candidate(w, ax <= w.pitch.goalHalfWidth ? 0x3cf : 0x3d0, 0x2c, pid);
}

// 0x4D4A58: shot off target: miss grade f014 0 close .. 2 well wide, 3 from the penalty spot, 4 over the bar.
void shotWide(World& w, int pid) {
    CommentaryState& c = w.commentary;
    if (w.match.phase != 9) return;
    const PlayerState& p = P(w, pid);
    const Pitch& pi = w.pitch;
    const Vec3& t = w.ball.posAtTouch;
    const Vec3 goal{0, 0, p.posI.z < 0 ? -pi.halfLength : pi.halfLength}; // y is a stale stack word; x/z distance
    const std::int32_t d = octDistance(p.posI, goal).dist;
    if (d > 0x960) return;
    const std::int32_t ax = iabs(t.x), px = iabs(p.posI.x), pz = iabs(p.posI.z);
    const u32 wide = u32(ax - pi.goalHalfWidth);
    const auto grade = [&](u32 lo, u32 hi) { return wide <= lo ? 0 : wide <= hi ? 1 : 2; };
    int f;
    if (ax < pi.goalHalfWidth) f = 4; // 0x4D4EC5
    else if (half(w, pid, 1) == sideOf(w, pid)) f = grade(0x50, 0xf0);
    else if (pz >= pi.halfLength - pi.penSpotDist && px <= pi.goalHalfWidth) f = 3;
    else if (pz >= pi.halfLength - 0x190 && px <= pi.goalAreaHalfWidth) f = grade(0x30, 0x60);
    else if (px <= pi.penAreaHalfWidth) f = grade(0x40, 0xa0);
    else if (pz > pi.halfLength - pi.goalAreaDepth) f = grade(0x50, 0xf0);
    else f = grade(0x50, 0xc0);
    c.f014 = static_cast<std::uint8_t>(f);
    if (f != 2) crowd(w, 6);
    const std::int32_t bar = pi.goalHeight + 0x20;
    const int team = p.team;
    const std::int32_t lead = w.match.score[team == 0 ? 1 : 0] - w.match.score[team];
    const int keeper = w.teams[static_cast<std::size_t>(w.teams[static_cast<std::size_t>(team)].opponent)].f1bc;
    std::int32_t dk = 0;
    if (keeper >= 0) dk = octDistance(P(w, keeper).posI, goal).dist;
    if (bar < t.y && c.f014 <= 1) ++c.f014;
    if (c.f014 == 4) {
        if (ringHas(w, 1, pid, 4) || ringHas(w, 1, pid, 3) || ringHas(w, 1, pid, 1) ||
            (w.ball.prevPossessor == c.kicker && c.kickKind == 4))
            candidate(w, 0x1fd, 0x8000, pid);
        else
            candidate(w, bar >= t.y ? 0x381 : 0x384, 0x8000, pid);
        if (bar >= t.y) stats(w, 1, 0, pid);
    } else {
        stats(w, c.f014 == 0 ? 1 : (c.f014 == 2 || c.f014 == 3) ? -3 : -1, 0, pid);
        if (ringHas(w, 1, pid, 4) || ringHas(w, 1, pid, 3) || ringHas(w, 1, pid, 1)) {
            candidate(w, 0x37c, 0x8000, pid);
            return;
        }
        static constexpr int kLine[4] = {0x37e, 0x382, 0x385, 0x37d}; // jump table 0x4D4A48
        candidate(w, c.f014 <= 3 ? kLine[c.f014] : 0x382, 0x8000, pid);
    }
    if (keeper >= 0 && (p.posI.z >= 0 ? 1 : 0) != sideOf(w, pid) && pz > pi.penAreaLineZ && px < pi.penAreaHalfWidth &&
        d <= dk) // 0x455D98
        candidate(w, 0x28, 0x8000, pid);
    if (d >= 0x690 && !ringHas(w, 1, -1, 5)) candidate(w, 0x431, 0x8000, pid);
    if (c.f014 == 0 && half(w, pid, 1) != sideOf(w, pid) && (lead == 0 || lead == 1) && w.match.periodIndex >= 1)
        candidate(w, 0x380, 0x8000, pid);
    if (c.f014 == 0 && half(w, pid, 1) != sideOf(w, pid) && c.kickKind == 5) candidate(w, 0x432, 0x8000, pid);
}

// 0x4D4890: the kicker's shot is over; describe it.
void shotEnded(World& w, int pid) {
    CommentaryState& c = w.commentary;
    c.prevKicker = c.kicker;
    c.kicker = -1;
    c.f27c = 0;
    if (w.match.phase != 9 || c.f280 || c.f284 || P(w, pid).slot == 0) return;
    if (!ringHas(w, 1, pid, 7) && half(w, pid, -1) == sideOf(w, pid)) return;
    if (iabs(w.ball.posAtTouch.x) > w.pitch.halfWidth / 2) return;
    if (u32(c.looseFrames) > 150u) return; // fild of the zero-extended count vs 150.0 (0x574988)
    clear(w);
    const int pp = w.ball.prevPossessor;
    if (pp >= 0 && P(w, pp).slot == 0) return;
    if (ringHas(w, 1, pid, 7)) headerWide(w, pid);
    else shotWide(w, pid);
    pick(w);
}

// 0x4D50E0: shoot-out kick over or wide.
void shootoutMiss(World& w) {
    CommentaryState& c = w.commentary;
    const BallState& b = w.ball;
    const Pitch& pi = w.pitch;
    c.f30c = 1;
    if (u32(iabs(b.posI.z)) <= u32(pi.halfLength + b.radius) || (b.flags & 2)) return;
    if (iabs(b.posAtTouch.x) < pi.goalHalfWidth && b.posAtTouch.y < pi.goalHeight) return;
    stats(w, -15, 0, c.kicker >= 0 ? c.kicker : c.prevKicker);
    if (w.match.so.flags & 0x24) {
        c.f32c = 3;
        return;
    }
    if (w.match.phase != 9) return;
    const int pp = b.prevPossessor;
    if (pp >= 0 && P(w, pp).slot == 0) return;
    if (goalAhead(w)) return;
    crowd(w, 6);
    clear(w);
    candidate(w, iabs(b.posAtTouch.x) > pi.goalHalfWidth ? 0x3d0 : 0x3cf, 0x2c, -1);
    pick(w);
}

// 0x4D476F / 0x4D948E: a fast ball last touched by the side attacking that end (-1 none).
int attackerLastTouch(World& w) {
    const BallState& b = w.ball;
    if (goalAhead(w) || b.speed <= 0x80000) return -1;
    const int def = b.posI.z > 0 ? (w.teams[0].side == 1 ? 0 : 1) : (w.teams[0].side == 0 ? 0 : 1);
    return b.lastToucher >= 0 && P(w, b.lastToucher).team != def ? b.lastToucher : -1;
}

// 0x4D7F4C (EDX n): shoot-out save line; 0 keeper held it (0x3D3), else parried (0x3D4).
void shootoutSave(World& w, int keeper, int n) {
    CommentaryState& c = w.commentary;
    if (w.match.so.flags & 0x24) {
        c.f32c = 2;
        return;
    }
    clear(w);
    c.f310 = 1;
    candidate(w, n == 0 ? 0x3d3 : 0x3d4, 0x8000, keeper);
    pick(w);
    if (n == 0) crowd(w, 0xf);
    else crowd(w, P(w, keeper).team == 0 ? 5 : 0xe);
}

// 0x4D9870 (EAX shooter, EDX keeper): shot from a wide angle after a pass/cross (ring kinds 0 / 0xA / 4 two
// back) by a player outside the box width, keeper inside the box and the goal area width.
bool wideAngle(World& w, int sh, int keeper) {
    if (sh < 0 || keeper < 0 || w.commentary.kickKind == 3) return false;
    if (!ringHas(w, 2, sh, 0) && !ringHas(w, 2, sh, 0xa) && !ringHas(w, 2, sh, 4)) return false;
    if (half(w, sh, 1) == sideOf(w, sh)) return false;
    if (iabs(P(w, sh).posI.x) <= w.pitch.penAreaHalfWidth) return false;
    const Vec3& k = P(w, keeper).posI;
    if (!(iabs(k.z) > w.pitch.penAreaLineZ && iabs(k.x) < w.pitch.penAreaHalfWidth)) return false; // 0x455D98
    return iabs(k.x) < w.pitch.goalAreaHalfWidth;
}

// 0x4D7D94: the larger of |dx| / |dz| from the shooter to the goal it attacks.
std::int32_t goalDist(World& w, int sh) {
    const PlayerState& p = P(w, sh);
    const std::int32_t hl = w.pitch.halfLength;
    const OctDist d = octDistance(p.posI, Vec3{0, 0, sideOf(w, sh) == 1 ? -hl : hl});
    const std::int32_t ax = iabs(d.dx), az = iabs(d.dz);
    return ax > az ? ax : az;
}

// 0x4D7BF4 (EAX kind, EDX keeper, EBX shooter, ECX flag): rating points for a save; a match-saving one
// (draw or one goal ahead late on) adds 7.
void saveCredit(World& w, int kind, int keeper, int sh, int flag) {
    bool late = false; // ECX
    switch (kind) { // jump table 0x4D7BD8
    case 0: case 1: case 3: case 4: // 0x4D7C0A
        if (flag != 2 && wideAngle(w, sh, keeper)) {
            stats(w, 3, 1, keeper);
            stats(w, 2, 0, sh);
        } else {
            stats(w, 4, 1, keeper);
            stats(w, 3, 0, sh);
        }
        late = true;
        break;
    case 2: // 0x4D7CC5
        if (flag != 2 && wideAngle(w, sh, keeper)) {
            stats(w, 3, 1, keeper);
            stats(w, 2, 0, sh);
        } else if (flag == 2) {
            stats(w, 4, 1, keeper);
            stats(w, 3, 0, sh);
        } else if (flag == 0) { // 0x4D7D13 jumps past `mov ecx,1` (0x4D7CEF): no late bonus
            stats(w, 2, 1, keeper);
            stats(w, 0, 0, sh);
        } else {
            stats(w, 3, 1, keeper);
            stats(w, 2, 0, sh);
        }
        late = flag != 0 || wideAngle(w, sh, keeper);
        stats(w, 3, 1, keeper); // 0x4D7CF9
        break;
    case 5: // 0x4D7D4B
        stats(w, 3, 1, keeper);
        stats(w, 2, 0, sh);
        break;
    case 6: stats(w, 3, 1, keeper); break; // 0x4D7CF9
    default: break;
    }
    const MatchState& m = w.match;
    const std::int32_t diff = m.score[P(w, keeper).team] - m.score[P(w, sh).team];
    if (!late || w.opt.gameMode == 6) return;
    const std::uint32_t pi = static_cast<std::uint32_t>(m.periodIndex);
    const bool close = diff == 1 || diff == 0;
    if ((close && ((pi == 1 && (w.commentary.periodClass == 2 || w.commentary.periodClass == 3)) || pi > 1)) ||
        (!close && pi > 1))
        stats(w, 7, 1, keeper); // 0x4D7D7E
}

} // namespace

void Commentary_4D4624(World& w) {
    CommentaryState& c = w.commentary;
    if (c.f30c || c.f310 || c.ringFresh == 1 || c.ringFresh == 2) return;
    if (w.match.periodType == 3) {
        shootoutMiss(w);
        return;
    }
    const BallState& b = w.ball;
    // Crowd "ooh" when the ball went out near the goal from the attacking half.
    const auto ooh = [&](int k) {
        if (w.match.phase != 9 || iabs(b.posAtTouch.x) > w.pitch.penAreaHalfWidth) return;
        if ((P(w, k).posI.z >= 0 ? 1 : 0) != sideOf(w, k)) crowd(w, 6);
    };
    if (b.possessor >= 0) {
        ooh(b.possessor);
        return;
    }
    const int cand = attackerLastTouch(w);
    if (cand < 0 && c.f27c == 0) {
        if (c.kicker >= 0) ooh(c.kicker);
        return;
    }
    if (c.kicker < 0) {
        if (cand < 0) return;
        c.prevKicker = c.kicker;
        c.kicker = cand;
    }
    if (ringHas(w, 1, -1, 0xb) || ringHas(w, 1, -1, 5) || ringHas(w, 1, -1, 0xc) || ringHas(w, 1, -1, 2) ||
        ringHas(w, 1, -1, 1))
        return;
    c.f30c = 1;
    shotEnded(w, c.kicker);
}

void Commentary_woodwork(World& w, int which) {
    CommentaryState& c = w.commentary;
    const int group = which == 1 ? 0x383 : 0x37f;
    if (w.match.phase != 9 || c.f30c || c.f310 || c.f308 || w.ball.possessor >= 0) return;
    if (w.match.periodType == 3 && !goalAhead(w)) { // 0x4D9420: shoot-out kick off the woodwork
        crowd(w, 6);
        c.f30c = 1;
        if (w.match.so.flags & 0x24) {
            c.f32c = 3;
            return;
        }
        clear(w);
        candidate(w, group, 0x8000, c.trackHolder);
        if (which == 1) candidate(w, 0x29, 0x8000, c.trackHolder);
        pick(w);
        return;
    }
    const int cand = attackerLastTouch(w);
    if (c.kicker < 0) {
        if (cand < 0) return;
        c.prevKicker = c.kicker;
        c.kicker = cand;
    }
    if (goalAhead(w)) {
        c.ringFresh = static_cast<std::uint8_t>(which); // rebound goes in: 0x4D4624 stays quiet
    } else { // 0x4D94EB
        c.f30c = 1;
        crowd(w, 6);
        stats(w, 2, 0, c.kicker);
        clear(w);
        candidate(w, group, 0x8000, c.kicker);
        if (which == 1 && !ringHas(w, 1, c.kicker, 7)) candidate(w, 0x29, 0x8000, c.kicker);
        pick(w);
    }
    c.prevKicker = c.kicker; // 0x4D9407
    c.kicker = -1;
}

void Commentary_4D9150(World& w, int keeper) {
    CommentaryState& c = w.commentary;
    static constexpr int kParry[7] = {9, 0xa, 0xb, 0xc, 0xd, 0xe, 0xf}; // 0x4D5490 ball sounds
    audioCall(w, 0x4A2818, 1); // EAX ball pos, EBX 7
    audioCall(w, 0x4A2818, kParry[w.rand2.next() % 7]);
    if (w.ball.possessor >= 0 || keeper < 0 || c.kicker < 0) return;
    PlayerState& k = P(w, keeper);
    const auto done = [&] { // 0x4D91CB
        c.f278 = 0;
        c.prevKicker = c.kicker;
        c.kicker = -1;
    };
    if (goalAhead(w)) { // still going in
        if (k.slot == 0) c.f280 = 1;
        else c.f284 = 1;
        return;
    }
    if (P(w, c.kicker).team == k.team) { // own player's shot
        done();
        return;
    }
    if (ringHas(w, 2, c.kicker, 6)) {
        if (c.f278 == 1 && c.stats[k.team][w.attrs[static_cast<std::size_t>(k.attr)].squadIndex][2] == 1)
            say(w, 0x164, keeper);
        c.f278 = 0;
    }
    if (half(w, keeper, -1) != sideOf(w, keeper) && k.slot != 0) { // outfielder blocking up the pitch
        done();
        return;
    }
    if (w.match.periodType == 3 && k.slot == 0) shootoutSave(w, keeper, 1);
    else say(w, 0x160, keeper);
    crowd(w, 6);
    if (k.slot == 0) c.f280 = 1;
    else c.f284 = 1;
    done();
}

} // namespace f99::sim

namespace f99::sim {

// 0x4D7218 (EAX keeper, EDX kind, EBX flag): the keeper touched a shot. Kind (jump table 0x4D71EC) is the
// keeper action from the callers (0..10); flag is a per-anim byte (2 = clean catch line).
void Commentary_4D7218(World& w, int keeper, int kind, int flag) {
    CommentaryState& c = w.commentary;
    const BallState& b = w.ball;
    const MatchState& m = w.match;
    if (keeper < 0) return;
    const int t = P(w, keeper).team;
    ++c.stats[t][22][1]; // 0x667150
    static constexpr int kSound[11] = {0x1b, 0x1b, 3, 0x1b, 3, 4, 0x21, 0x21, 3, 0x1b, 0x21}; // 0x4D7B84 table 0x4D7B58
    if (kind >= 0 && kind <= 10) audioCall(w, 0x4A2818, kSound[kind]);
    audioCall(w, 0x4A2D68); // crowd-noise reset (0x667384.. audio state, [0x5872CC])
    if (w.teams[static_cast<std::size_t>(t)].f204 != 0) return;
    int sh = b.prevPossessor;
    if (sh == keeper || sh < 0) sh = b.kickerByTeam[t == 0 ? 1 : 0];
    if (sh < 0 || P(w, sh).team == t) return;
    if ((b.flags & 2) || (keeper != b.possessor && goalAhead(w))) { // 0x4D72B8
        if (keeper == b.prevPossessor) c.f280 = 1;
        return;
    }
    if (ringHas(w, 2, -1, 0xb) || ringHas(w, 2, -1, 0xc) || ringHas(w, 2, -1, 2) || ringHas(w, 2, -1, 1)) return;
    if (P(w, sh).slot == 0 && (ringHas(w, 2, sh, 0xd) || ringHas(w, 2, sh, 0xe))) return;
    if (c.kickKind == 3) c.f27c = 1;
    if (ringHas(w, 2, sh, 4) || ringHas(w, 2, sh, 3)) c.f27c = 1;
    const auto remap = [&] { // 0x4D73C1
        if (kind == 2 && flag != 2) kind = 8;
        else if (kind == 1) kind = 9;
    };
    if (c.kickKind == 3 || c.f27c) { // 0x4D767F
        if (ringHas(w, 2, sh, 5)) remap();
        else if (m.phase != 4 && m.periodType != 3 && !ringHas(w, 2, sh, 7)) saveCredit(w, kind, keeper, sh, flag);
    } else {
        remap();
    }
    c.f27c = 0; // 0x4D73DE
    if (m.periodType == 3 || m.phase == 4 || m.phase == 6 || ringHas(w, 2, sh, 7)) { // 0x4D76F7
        stats(w, 10, 1, keeper);
        shootoutSave(w, keeper, flag);
        return;
    }
    clear(w);
    const u32 frac = m.durationSec ? u32(m.elapsedSec) * 0xa8cu / u32(m.durationSec) : 0; // 0x4D7719
    const int opp = t == 0 ? 1 : 0;
    const bool first = c.stats[t][22][1] == 1 && m.score[opp] == 0 && m.stats[t].f200 == 1 && frac >= 0x1e0;
    const bool late = u32(m.periodIndex) >= 1 && u32(m.stats[t].f200) > 3 && m.score[opp] == 0;
    const bool ownHalf = half(w, sh, 1) == sideOf(w, sh); // shooter in his own half
    bool crowdSel = false, tail = false; // [esp+0xC], [esp+0x10]
    if (ownHalf && flag == 2) {
        candidate(w, 0x3f1, 0x32, keeper);
        flag = 1;
    }
    const auto lateOrPower = [&](int group) { // late-on line, else a powerful shot names the kicker
        if (late) candidate(w, group, 0x36, keeper);
        else if (b.speed >= 0x1b0000) candidate(w, 0x430, 0x8000, c.kicker);
    };
    switch (kind) {
    case 0: case 1: case 3: // 0x4D753C
        if (goalDist(w, sh) >= 0x690 || ownHalf) candidate(w, 0x34, 0x8000, keeper);
        crowd(w, 6);
        candidate(w, 0x3ef, 0x37, keeper);
        candidate(w, 0x3f2, 0x38, keeper);
        tail = true;
        lateOrPower(0x3f2);
        break;
    case 4: crowdSel = tail = true; [[fallthrough]]; // 0x4D77B7
    case 2: // 0x4D77C4
        if (first) candidate(w, 0x3ed, 0x8000, keeper);
        if (flag != 2 && wideAngle(w, sh, keeper)) { // 0x4D788E
            candidate(w, 0x3ec, 0x31, keeper);
        } else if (flag == 0) {
            candidate(w, 0x3f0, 0x8000, keeper);
        } else if (flag == 2) { // 0x4D78BD
            crowdSel = tail = true;
            candidate(w, 0x3ef, 0x38, keeper);
            lateOrPower(0x3ef);
        } else if (ownHalf) {
            candidate(w, 0x34, 0x8000, keeper);
        } else { // 0x4D7815
            crowdSel = true;
            candidate(w, 0x3ee, ringHas(w, 2, sh, 6) ? 0x8000 : 0x33, keeper);
            lateOrPower(0x3ee);
        }
        break;
    case 5: // 0x4D7A40
        crowd(w, 6);
        if (b.speed >= 0x1b0000) candidate(w, 0x430, 0x8000, c.kicker);
        if (b.possessor < 0 && keeper == b.prevPossessor) c.f280 = 1;
        if (b.possessor < 0) candidate(w, 0x160, 0x8000, keeper);
        else if (keeper == b.possessor) candidate(w, 0x3ee, ringHas(w, 2, sh, 6) ? 0x8000 : 0x33, keeper);
        break;
    case 6: // 0x4D79E1
        if (keeper != b.possessor) return;
        candidate(w, 0x3f8, 0x3c, keeper);
        crowdSel = tail = true;
        if (late) candidate(w, 0x3f8, 0x36, keeper);
        if (first) candidate(w, 0x3ed, 0x8000, keeper);
        break;
    case 7: // 0x4D797F
        if (keeper != b.possessor) return;
        if (c.f280 || c.f284 || c.ringFresh == 1 || c.ringFresh == 2 || keeper == b.prevPossessor ||
            Player_animId(w, keeper) == 0xd8)
            candidate(w, 0x3f5, 0x8000, keeper);
        else
            candidate(w, 0x3f4, 0x8000, keeper);
        break;
    case 8: candidate(w, wideAngle(w, sh, keeper) ? 0x3ec : 0x3eb, wideAngle(w, sh, keeper) ? 0x31 : 0x8000, keeper); break;
    case 9: candidate(w, 0x3f9, 0x8000, keeper); break; // 0x4D77A8
    default: break;
    }
    // 0x4D75B1
    const int r = static_cast<int>(w.rand2.next() % 100);
    if (c.saveLine == 0 && !ownHalf && tail && r < 0x1e && audioCall(w, 0x4D7E30, keeper)) {
        say(w, 0x38, -1); // 0x4D7B06: the sink said the saves-count line (0x4D7E30)
        c.saveLine = 1;
    } else {
        pick(w);
        c.saveLine = 0;
    }
    crowd(w, !crowdSel ? 0xf : t == 0 ? 5 : 0xe); // 0x4D7601
}

namespace {

// u16 0x65E252 + t*0x60C + squad*0x44: goals of the match record (team, squadIndex) of a player.
int recordGoals(World& w, int pid) {
    const PlayerState& p = P(w, pid);
    const int squad = w.attrs[static_cast<std::size_t>(p.attr)].squadIndex;
    return w.attrs[static_cast<std::size_t>(p.team * kSquadMax + squad)].goals;
}

// 0x4D8BC8 (EAX scorer, EDX tryName): rand2 % 100 < 0x30 and the sink's 0x4D9000 (speech for the scorer's
// goal tally) said its line -> the "and that's his Nth" follow-up; else pick the queued candidates.
void goalTally(World& w, int scorer, bool tryName) {
    if (tryName && w.rand2.next() % 100 < 0x30 && audioCall(w, 0x4D9000, scorer)) {
        say(w, w.attrs[static_cast<std::size_t>(P(w, scorer).attr)].goals == 2 ? 0xf : 0x1a, -1);
        return;
    }
    pick(w);
}

// 0x4D8C18 (EAX keeper, EDX scorer, EBX shooter-to-goal distance): goal rating points.
void goalRating(World& w, int keeper, int scorer, u32 dist) {
    const BallState& b = w.ball;
    const MatchState& m = w.match;
    if (scorer >= 0 && keeper >= 0 && P(w, scorer).team == P(w, keeper).team) {
        stats(w, -0x1e, 0, scorer); // own goal
        return;
    }
    const auto credit = [&](int k, int s) { stats(w, k, 1, keeper); stats(w, s, 0, scorer); };
    if (ringHas(w, 1, scorer, 4) || ringHas(w, 1, scorer, 3) || ringHas(w, 1, scorer, 6) || ringHas(w, 1, scorer, 5)) {
        credit(-7, 0x10);
    } else if (w.commentary.ringFresh == 2 || w.commentary.ringFresh == 1) {
        credit(-5, 0x10);
    } else if (w.pitch.goalHeight * 2 / 3 <= b.posAtTouch.y && iabs(b.posAtTouch.x) >= w.pitch.goalHalfWidth / 2 &&
               b.speed > 0xc0000) {
        credit(-5, 0x10); // top corner
    } else if (b.speed < 0x80000 && (b.apexHeight > b.posI.y ? b.apexHeight : b.posI.y) < 0x30) {
        credit(-9, 0xc); // 0x4D8E48 soft, low
    } else if (b.speed >= 0x1b0000) {
        credit(-7, 0x10);
    } else if (dist >= 0x690 || half(w, scorer, 1) == sideOf(w, scorer)) {
        credit(-9, 0x10);
    } else if (dist < 0x3c0 && b.speed < 0x140000) {
        credit(-9, 0xc);
    } else {
        credit(-7, 0xe);
    }
    if (recordGoals(w, scorer) == 3) stats(w, 5, 0, scorer); // 0x4D8C9B hat-trick
    const std::int32_t diff = m.score[P(w, scorer).team] - m.score[P(w, keeper).team];
    const u32 pi = u32(m.periodIndex);
    const bool lateClass = pi == 1 && (w.commentary.periodClass == 2 || w.commentary.periodClass == 3);
    if ((diff == 1 || diff == 0) && lateClass && w.opt.gameMode != 6) stats(w, 10, 0, scorer); // 0x4D8EB2
    else if (w.opt.gameMode != 6 && pi > 1) stats(w, 10, 0, scorer);
}

// 0x4D8ED8 (EAX scorer, EDX keeper): goal in a shoot-out / at a penalty / at a set piece.
void goalShootout(World& w, int scorer, int keeper) {
    CommentaryState& c = w.commentary;
    const BallState& b = w.ball;
    stats(w, -1, 1, keeper);
    stats(w, 5, 0, scorer);
    if ((w.match.so.flags & 0x20) && w.match.periodType == 3) {
        c.f32c = 1;
        return;
    }
    clear(w);
    if (c.f280 == 1 || (b.possessor < 0 && keeper == b.prevPossessor)) { // 0x4D8FB0
        candidate(w, 0x1f1, 0x8000, scorer);
        c.f280 = 0;
        pick(w);
        c.f27c = 0;
        return;
    }
    candidate(w, 0x3d7, 0x2d, scorer);
    const std::int32_t x = b.posAtTouch.x;
    const Vec3& k = P(w, keeper).posI;
    if (iabs(x) > 0x20 && iabs(add(x, -k.x)) >= 0x20) { // which side of the keeper it went
        if ((x < k.x && k.z > 0) || (x > k.x && k.z < 0)) candidate(w, 0x3db, 0x2d, scorer);
        else candidate(w, 0x3d9, 0x2d, scorer);
    }
    c.f27c = 0;
    pick(w);
}

} // namespace

// 0x4D7FE8 (EAX keeper of the conceding team, EDX scorer [0x65F288]).
void Commentary_4D7FE8(World& w, int keeper, int scorer) {
    CommentaryState& c = w.commentary;
    const BallState& b = w.ball;
    const MatchState& m = w.match;
    u32 named = 0; // [esp+0x38]
    c.f320 = 0;
    if (scorer < 0 || keeper < 0) return;
    if (m.seqId == 5) return; // 0x46FB5C
    const int st = P(w, scorer).team, kt = P(w, keeper).team;
    audioCall(w, 0x4A2CD4, st); // crowd roar
    const std::int32_t sScore = m.score[st], kScore = m.score[kt];
    const Vec3 from = scorer == c.kicker ? Vec3{c.kickPos[0], c.kickPos[1], c.kickPos[2]} : P(w, scorer).posI;
    const std::int32_t hl = w.pitch.halfLength;
    const OctDist d1 = octDistance(from, Vec3{0, 0, sideOf(w, keeper) == 1 ? hl : -hl}); // the keeper's goal (0x4D807E)
    const OctDist d2 = octDistance(b.posAtTouch, P(w, keeper).posI);
    const auto cheb = [](const OctDist& d) {
        const u32 z = u32(iabs(d.dz)), x = u32(iabs(d.dx));
        return x > z ? x : z;
    };
    const u32 dist = cheb(d1), keeperDist = cheb(d2); // [esp+0x48], [esp+0x30]
    audioCall(w, 0x48067C);
    audioCall(w, 0x4A2470, kt);
    if (m.periodType == 3 || m.phase == 4 || m.phase == 6 || ringHas(w, 1, scorer, 7)) {
        goalShootout(w, scorer, keeper);
        return;
    }
    if (scorer != keeper && ringHas(w, 2, scorer, 7) &&
        (c.f280 == 1 || (b.possessor < 0 && keeper == b.prevPossessor))) {
        goalShootout(w, scorer, keeper);
        return;
    }
    goalRating(w, keeper, scorer, dist); // 0x4D8169
    if (scorer == c.kicker && half(w, scorer, 1) != sideOf(w, scorer) && c.f280 == 0 && st != kt &&
        m.ownGoalPlayer < 0 && !ringHas(w, 1, scorer, 7) && m.periodType != 3 && b.speed >= 0xd0000 &&
        !ringHas(w, 1, scorer, 2) && !ringHas(w, 1, scorer, 4) && !ringHas(w, 1, scorer, 3) &&
        !ringHas(w, 1, scorer, 1)) { // 0x4D82B6
        if (!(iabs(from.z) > w.pitch.penAreaLineZ && iabs(from.x) < w.pitch.penAreaHalfWidth) && c.kickKind == 3)
            c.f320 = 1; // 0x455D98 outside the box
        if (c.kickKind == 5 || c.kickKind == 6 || c.kickKind == 7) c.f320 = 1;
    }
    const std::int32_t gold = w.opt.goldenGoalTarget;
    if (m.ownGoalPlayer < 0 && w.opt.gameMode == 6 && gold - 1 == sScore) { // 0x4D81B2
        say(w, gold - 1 == kScore ? 0x1fb : 0x1fc, -1);
        return;
    }
    if (m.ownGoalPlayer < 0 && w.opt.gameMode == 6 && sScore == gold) { // 0x4D84AB
        say(w, 0x1fa, -1);
        c.f334 = 1;
        return;
    }
    const bool extra = m.periodIndex == 2 || m.periodIndex == 3; // 0x4D83F5
    if (extra) {
        c.f334 = 1;
        if (m.ownGoalPlayer < 0) return;
    }
    clear(w);
    if (st != kt && recordGoals(w, scorer) == 3) { // 0x4D84D9 hat-trick
        candidate(w, 0x1ef, 0x1c, scorer);
        goalTally(w, scorer, true);
        return;
    }
    const auto done = [&] { pick(w); c.f27c = 0; }; // 0x4D8803
    if (scorer != keeper && (c.f280 == 1 || (b.possessor < 0 && keeper == b.prevPossessor))) { // 0x4D8531
        candidate(w, 0x1f1, 0x1e, scorer);
        c.f280 = 0;
        done();
        return;
    }
    if (keeper == b.possessor) { // 0x4D8464
        candidate(w, 0x1e4, extra ? 0x8000 : 0x23, scorer);
        c.f280 = 0;
        done();
        return;
    }
    if (st == kt) { // 0x4D87D1 own goal, keeper not holding
        if (scorer == keeper && keeper == c.kicker) {
            candidate(w, 0x1e4, extra ? 0x8000 : 0x23, extra ? scorer : c.kicker);
            c.f280 = 0;
            done();
            return;
        }
        const auto f284Line = [&] { // 0x4D8835
            candidate(w, 0x1f5, extra ? 0x8000 : 0x22, scorer);
            pick(w);
            c.f284 = 0;
            c.f27c = 0;
        };
        if (c.f284 == 1) return f284Line();
        const int k = c.kicker, th = c.trackHolder;
        const bool ours = k < 0 || P(w, k).team == kt || (th >= 0 && P(w, th).team == kt);
        if (!ours) return f284Line();
        bool own = P(w, scorer).slot == 0; // 0x4D888B: the keeper himself
        if (!own) own = !(add(hl, -iabs(from.z)) > 0x20 || ringHas(w, 1, scorer, 0xa) || b.speed >= 0xf0000);
        if (own) candidate(w, 0x1f4, extra ? 0x8000 : 0x21, scorer); // 0x4D8891
        else candidate(w, 0x1f6, extra ? 0x8000 : 0x23, scorer);     // 0x4D88FD
        done();
        return;
    }
    // 0x4D856E
    const auto line = [&](int g, int f) { candidate(w, g, f, scorer); pick(w); };
    if (ringHas(w, 1, scorer, 5)) return line(0x1e7, 0x12);
    if (ringHas(w, 1, scorer, 2) || ringHas(w, 1, scorer, 4) || ringHas(w, 1, scorer, 3) || ringHas(w, 1, scorer, 1))
        return line(0x1f0, 0x1d);
    if (ringHas(w, 1, scorer, 6)) return line(0x1e9, 0x17);
    const u32 held = u32(w.time.possessionFrames);
    if (b.possessor >= 0 && held >= 0xb4) return line(0x1eb, 0x16);
    if (ringHas(w, 1, scorer, 0xa) && c.f27c == 0) return line(0x1eb, 0x16);
    if (ringHas(w, 1, scorer, 0xf) && held <= 0x78) return line(0x1ea, 0x14);
    if (w.pitch.goalHeight * 2 / 3 <= b.posAtTouch.y && iabs(b.posAtTouch.x) >= w.pitch.goalHalfWidth / 2 &&
        b.speed > 0xc0000)
        candidate(w, 0x1f9, 0x26, scorer); // top corner
    if (c.ringFresh == 2 || c.ringFresh == 1) { // 0x4D8A28 / 0x4D8A56
        const bool two = c.ringFresh == 2;
        candidate(w, two ? 0x1e8 : 0x1f7, two ? 0x13 : 0x24, scorer);
        c.ringFresh = 0;
        goalTally(w, scorer, true);
        return;
    }
    if (sScore - kScore == 1 && w.teams[static_cast<std::size_t>(st)].playerCount == 10 &&
        w.teams[static_cast<std::size_t>(kt)].playerCount == 11)
        candidate(w, 0x1e5, 0xe, scorer); // ten men lead
    if (iabs(sScore - kScore) <= 1 && sScore >= kScore && m.periodIndex == 1 &&
        (c.periodClass == 2 || c.periodClass == 3) && w.opt.gameMode != 6)
        candidate(w, 0x1e6, 0x10, scorer); // 0x4D8A9A
    if (dist >= 0x690 || half(w, scorer, 1) == sideOf(w, scorer)) { // 0x4D8799
        candidate(w, 0x1f2, 0x1f, scorer);
        goalTally(w, scorer, named != 0);
        return;
    }
    if (b.speed < 0x80000 && (b.apexHeight > b.posI.y ? b.apexHeight : b.posI.y) < 0x30) return line(0x1f8, 0x25);
    if (b.speed >= 0x1b0000) { // 0x4D8AEB
        candidate(w, 0x1ee, 0x1b, scorer);
        named = 1;
    }
    if (b.speed >= 0xf0000 && u32(w.pitch.goalWidth + 0x20) <= keeperDist && keeper != b.prevPossessor &&
        keeper != b.prevPossessor2)
        candidate(w, 0x1f3, 0x20, scorer); // away from the keeper
    if (dist >= 0x4b0 || b.speed >= 0x190000) { // 0x4D8B4C
        candidate(w, 0x1ed, 0x1a, scorer);
        named = 1;
    }
    candidate(w, 0x1ec, 0x1a, scorer);
    goalTally(w, scorer, named != 0);
    c.f27c = 0;
}

// 0x480570 (EAX player walking off): count the substitution (0x66714C row 22 [0]) and queue its line.
void Commentary_480570(World& w, int player) {
    CommentaryState& c = w.commentary;
    ++c.stats[P(w, player).team][22][0];
    if (c.subLinePlayer >= 0) return;
    c.subLinePlayer = player;
    Commentary_schedule(w, 0x4805B0, 0xb4); // 0x4805A8
}

} // namespace f99::sim
