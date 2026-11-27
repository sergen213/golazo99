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

int runQueued(World& w, u32 fn) {
    switch (fn) {
    case 0x4D5FB0: return keeperLongKick(w);
    case 0x46C544: return periodLine(w);
    default: return audioCall(w, fn); // audio-side callbacks (0x46C7DC, 0x4805A8, 0x4A27AD, 0x4A30BD)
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

} // namespace f99::sim
