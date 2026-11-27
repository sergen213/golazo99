// Training module 0x46D420..0x46DD5C of FIFA99.EXE v1.1: drill set-up (PMOBJEC BUT1 0x4284F0 /
// PMPAUST RSTS 0x4268CC / Match_run 0x40A7D8), restarts, scoring and the per-drill history read by
// the training screens. The event side is Match_onTrainingEvent 0x473B20 and seqs 10/11 (rules.cpp).
#include <cstdint>

#include "f99/sim/ball.hpp"
#include "f99/sim/player.hpp"
#include "f99/sim/rules.hpp"
#include "f99/sim/team.hpp"
#include "f99/sim/world.hpp"

namespace f99::sim {
namespace {

using u32 = std::uint32_t;

// exe 0x580E50, 4 x i32 (tools/sim-tables/dump.py): phase each drill restarts in.
constexpr std::int32_t kTrainPhase[4] = {2, 5, 0, 4};
// exe 0x580E60 (team 0) / 0x580EAD (team 1), 11 x 7-byte formation descriptors per team indexed by
// the outfield count; byte 0 (keepers) is replaced by 0x46DCEC (tools/sim-tables/dump.py 0x580e60 154 u8).
constexpr std::uint8_t kTrainDesc[2][11][7] = {
    {{0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 1, 0, 0}, {0, 0, 0, 2, 0, 0, 0}, {0, 0, 0, 1, 2, 0, 0},
     {0, 0, 0, 2, 2, 0, 0}, {0, 0, 0, 3, 2, 0, 0}, {0, 0, 2, 2, 2, 0, 0}, {0, 0, 2, 2, 3, 0, 0},
     {0, 0, 2, 3, 3, 0, 0}, {0, 0, 3, 3, 3, 0, 0}, {0, 0, 3, 3, 4, 0, 0}},
    {{0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 1, 0, 0, 0}, {0, 0, 0, 2, 0, 0, 0}, {0, 0, 1, 2, 0, 0, 0},
     {0, 0, 2, 2, 0, 0, 0}, {0, 0, 2, 2, 1, 0, 0}, {0, 0, 3, 2, 1, 0, 0}, {0, 0, 3, 3, 1, 0, 0},
     {0, 0, 4, 3, 1, 0, 0}, {0, 0, 4, 3, 2, 0, 0}, {0, 0, 5, 3, 2, 0, 0}},
};

std::int32_t phaseOf(const MatchState& m) { return kTrainPhase[m.trainDrill]; }

} // namespace

void Training_start_46D420(World& w, int drill, int n0, int n1, int keepers0, int keepers1) {
    MatchState& m = w.match;
    // 0x44BEC4(0x667410, 0x12C): the block from trainDrill to trainFlags is zeroed (trainLast survives).
    m.trainTime = m.trainPrevTotal = m.trainCtrl = m.trainMisses = m.trainBestLead = m.trainResult = 0;
    m.trainSide = m.trainBusy = m.trainFirst = 0;
    m.trainSpot = {};
    for (auto& h : m.trainHistory) h[0] = h[1] = h[2] = 0;
    m.trainGoal = 0;
    m.trainFlags = 0;
    m.trainDrill = drill;
    m.trainBusy = m.trainFirst = 1;
    m.score[0] = m.score[1] = 0;
    Match_buildPeriodTable(w, 0, 4);
    Match_startPeriodIndex(w, 0);
    Training_setupTeam_46DCEC(w, 0, n0, keepers0);
    Training_setupTeam_46DCEC(w, 1, n1, keepers1);
    Team_allocateTakers_4A0AA0(w, 0);
    for (int c = 0; c < kMaxControllers; ++c) { // 0x46D4A2: rebind every active pad to its player's team
        const ControllerState& k = w.controllers[static_cast<std::size_t>(c)];
        if (k.player != 0) Input_assignController(w, c, w.players[k.player - 1].team, k.devType);
    }
    Match_setPhase(w, 8, 0);
    m.trainSide = w.teams[0].humans == 0 ? 1 : (w.teams[1].humans != 0 ? 2 : 0);
}

void Training_restart_46D570(World& w) {
    MatchState& m = w.match;
    SetPiece_reset(w);
    const Vec3 centre{0, 0, 0}; // 0x65F38C
    switch (static_cast<u32>(m.trainDrill)) {
    case 2: m.trainSpot = centre; break;
    case 3: { // 0x46D611: the taker stands 0x90 short of the penalty spot 0x65F3A4
        const Vec3 spot{0, 0, w.pitch.penSpotZ};
        PlayerState& p = w.players[Training_penaltyTaker_46DD5C(w)];
        p.posI = spot;
        p.posI.z -= 0x90;
        m.trainSpot = spot;
        break;
    }
    default: m.trainSpot = {centre.x, centre.y, w.pitch.quarterLength}; break; // z = 0x65F404
    }
    m.setPieceAim = m.trainSpot;
    Ball_placeAt(w, m.trainSpot, false, 1); // 0x474F78(EDX 1, EBX 0)
    Training_setupPlayers_46DC0C(w, 1, 1);
    Training_setupPlayers_46DC0C(w, 0, 1);
    m.totalSec = m.elapsedSec = 0;
    m.trainBusy = 0;
    Match_dispatchEvent(w, 0, 0); // PTR 0x58104C
}

void Training_nextDrill_46D658(World& w) {
    MatchState& m = w.match;
    m.f200 = 0;
    m.trainFirst = 0;
    Training_setupPlayers_46DC0C(w, 0, 0);
    Training_setupPlayers_46DC0C(w, 1, 0);
    const std::int32_t total = m.score[0] + m.score[1];
    m.trainCtrl = total;
    if (m.trainPrevTotal != total) {
        if (total <= 20) {
            for (int i = 0; i < 3; ++i) m.trainHistory[m.trainPrevTotal][i] = m.trainLast[i];
        } else { // 0x46D6A3: drop the oldest entry
            for (int e = 0; e < 19; ++e)
                for (int i = 0; i < 3; ++i) m.trainHistory[e][i] = m.trainHistory[e + 1][i];
            for (int i = 0; i < 3; ++i) m.trainHistory[19][i] = m.trainLast[i];
        }
    }
    m.trainPrevTotal = total;
}

void Training_reset_46D704(World& w) {
    MatchState& m = w.match;
    if (m.trainDrill == 0) m.setPieceAim.z = w.pitch.halfLength;
    else if (m.trainDrill != 1) return;
    // The x += / -= 1 at 0x46D72E / 0x46D771 is overwritten again before the copy (0x46D746).
    Vec3 t = m.setPieceAim;
    t.z += 1;
    w.ball.posAtTouch = t;
    if (m.trainDrill == 1) m.foulSpot = m.setPieceAim; // drill 0 jumps past this copy (0x46D7AF -> 0x46D756)
    m.trainSpot = m.setPieceAim;
}

void Training_placeBall_46D7BC(World& w) {
    MatchState& m = w.match;
    if (m.trainFirst != 0) {
        if (m.trainDrill == 0) m.setPieceAim = {w.pitch.halfWidth, 0, w.pitch.halfLength};
        else m.setPieceAim = {0, 0, 0}; // centre spot 0x65F38C
        return;
    }
    if (m.trainDrill == 1) m.setPieceAim = m.trainSpot;
    else m.setPieceAim.x = m.setPieceAim.x > 0 ? w.pitch.halfWidth : -w.pitch.halfWidth;
}

void Training_clampAim_46D83C(World& w, std::uint32_t padBits) {
    MatchState& m = w.match;
    const Pitch& g = w.pitch;
    Vec3& a = m.setPieceAim;
    if (m.trainDrill == 0) { // corner-flag drill: pad left / right picks the flag
        if (padBits & 1) a.x = -g.halfWidth;
        else if (padBits & 2) a.x = g.halfWidth;
        else a.x = a.x > 0 ? g.halfWidth : -g.halfWidth;
        a.z = g.halfLength < 0 ? 0 : g.halfLength;
        return;
    }
    const std::int32_t limZ = g.halfLength - 0x10;
    if (a.z < 0) a.z = 0;
    else if (a.z > limZ) a.z = limZ;
    const std::int32_t limX = g.halfWidth - 0x10;
    const std::int32_t ax = a.x < 0 ? -a.x : a.x;
    if (a.z > g.penAreaLineZ + 0x20) { // 0x46D90D: beside the box, not inside it
        std::int32_t x = ax;
        if (ax < g.penAreaHalfWidth) x = g.penAreaHalfWidth;
        else if (ax > limX) x = limX;
        a.x = a.x < 0 ? -x : x;
        return;
    }
    if (a.z > g.penAreaLineZ && ax <= g.penAreaHalfWidth) a.z = g.penAreaLineZ;
    if (-limX > a.x) a.x = -limX;
    else if (limX < a.x) a.x = limX;
}

void Training_score_46D9A8(World& w, int team) {
    MatchState& m = w.match;
    m.trainLast[0] = team;
    ++m.score[team];
    if (m.trainSide == 2) return;
    const std::int32_t lead = m.score[m.trainSide == 0 ? 1 : 0] - m.score[m.trainSide];
    if (lead > m.trainBestLead) m.trainBestLead = lead;
}

void Training_drillEnd_46DA18(World& w) {
    MatchState& m = w.match;
    m.trainLast[1] = m.trainResult;
    if (m.trainDrill == 3) {
        m.trainTime += 0x400;
        m.trainLast[2] = 0;
    } else {
        m.trainLast[2] = static_cast<std::int32_t>(static_cast<u32>(m.elapsedSec) / 0x3c);
        m.trainTime += m.elapsedSec;
    }
    const std::int32_t r = m.trainResult;
    switch (static_cast<u32>(m.trainDrill)) { // jump table 0x46DA08
    case 0: case 1:
        if (r == 1) Training_score_46D9A8(w, 0);
        else if (r == 5) Training_score_46D9A8(w, 1);
        else ++m.trainMisses;
        return;
    case 2:
        if (r == 1) Training_score_46D9A8(w, 0);
        else if (r == 2) Training_score_46D9A8(w, 1);
        else ++m.trainMisses;
        return;
    case 3:
        if (r == 1) {
            if (m.trainSide == 0) ++m.trainTime;
            Training_score_46D9A8(w, 0);
        } else {
            if (m.trainSide == 1) ++m.trainTime;
            Training_score_46D9A8(w, 1);
        }
        return;
    default: return;
    }
}

void Training_onPhase_46DB28(World& w) {
    MatchState& m = w.match;
    if (!(m.trainFlags & 1) || m.phase != phaseOf(m)) return;
    m.trainFlags &= ~1u;
    for (int t = 0; t < 2; ++t) {
        for (int i = 0; i < w.teams[t].playerCount; ++i) {
            const int pid = w.teams[t].players[i];
            PlayerState& p = w.players[pid];
            if (p.moveFlags & 1) { // back to the own target, refresh the distance (0x46DBDA)
                p.targetRef = 0;
                p.moveFlags &= ~1u;
                const OctDist d = octDistance(p.posI, p.target);
                p.targetDist = d.dist;
                p.targetDx = d.dx;
                p.targetDz = d.dz;
            }
            Motion_warpTo(w, pid, &Motion_targetVec(w, pid), nullptr);
        }
    }
}

void Training_setupPlayers_46DC0C(World& w, int team, int defer) {
    MatchState& m = w.match;
    const TeamState& T = w.teams[team];
    if (m.trainDrill == 1)
        for (int i = 0; i < T.playerCount; ++i) w.players[T.players[i]].flags22c &= ~4u;
    m.phase = phaseOf(m);
    if (defer != 0) {
        m.trainFlags |= 1;
        return;
    }
    for (int i = 0; i < T.playerCount; ++i) {
        const int pid = T.players[i];
        Player_reset(w, pid, &w.players[pid].posI, m.phase); // EBX = the phase value as callback index
        Player_setState(w, pid, 4, 0, 0);
    }
}

void Training_setupTeam_46DCEC(World& w, int team, int n, int keepers) {
    TeamState& T = w.teams[team];
    T.playerCount = n + keepers;
    if (keepers == 0) T.f1e4 = -1;
    std::uint8_t desc[7];
    for (int i = 0; i < 7; ++i) desc[i] = kTrainDesc[team][n][i];
    desc[0] = static_cast<std::uint8_t>(keepers);
    Formation_applyDescriptor(w, team, desc);
    Team_fillFromSquad_4A0074(w, team);
    Team_convertTacticsIds(w, team);
}

int Training_penaltyTaker_46DD5C(const World& w) {
    const TeamState& T = w.teams[0];
    const std::uint16_t tag = static_cast<std::uint16_t>(T.blk[0x166 - 0x0C] | (T.blk[0x167 - 0x0C] << 8));
    for (int i = 0; i < T.playerCount; ++i)
        if (static_cast<u32>(w.attrs[w.players[T.players[i]].attr].squadIndex) == tag) return T.players[i];
    // shortcut: playerCount 0 makes the exe read team+0x180 (players[-1]); drills always field a team 0.
    return T.players[T.playerCount - 1];
}

} // namespace f99::sim
