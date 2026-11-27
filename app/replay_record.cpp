#include "replay_record.hpp"

namespace f99::app {

namespace pr = presentation;

namespace {

// FUN_004688CC: (pos >> 16) truncated to 16 bits; objects outside +-32000 are parked at 0x7D10.
void putPos(pr::ReplayRecord& r, std::size_t o, const sim::Vec3& p, std::int32_t facing) {
    int x = p.x >> 16, z = p.z >> 16;
    if (x > 32000 || x < -32000 || z > 32000 || z < -32000) x = z = 0x7D10;
    r.set16(o, x);
    r.set16(o + 2, int(std::uint32_t(p.y) >> 16));
    r.set16(o + 4, z);
    r.set16(o + 6, facing);
}

// FUN_00460818: foot flags = channel 0 of the current key (computed like 0x45FC30 when the key cache is
// stale), mirrored by 0x500650.
std::int32_t feetOf(const sim::World& w, const sim::AnimInstance& a) {
    if (!w.data || a.clip < 0 || std::size_t(a.clip) >= w.data->anim.clips.size()) return 0;
    const sim::AnimClip& c = w.data->anim.clips[std::size_t(a.clip)];
    if (c.keys.empty()) return 0;
    std::int32_t k = a.keyA;
    if (!(a.cache & 8)) k = ((a.time >> ((c.flags & 1) + 1)) << 8) >> 16;
    const std::int32_t n = std::int32_t(c.keys.size());
    k = k < 0 ? 0 : (k >= n ? n - 1 : k);
    const std::int32_t f = c.keys[std::size_t(k)][0];
    if (!(a.flags & 1)) return f;
    return (f & 1) | (((f >> 2) & 1) << 1) | (((f >> 1) & 1) << 2) | (((f >> 6) & 7) << 3) | (((f >> 3) & 7) << 6) | (((f >> 9) & 3) << 9);
}

pr::RecordAnimSource sourceOf(const sim::World& w, const sim::AnimInstance& a) {
    pr::RecordAnimSource s;
    s.headYaw = a.headYaw, s.headPitch = a.headPitch;
    s.flags = a.flags;
    s.time = a.time;
    s.weight = a.weight;
    s.angle = a.angle;
    s.clip = std::uint16_t(a.clip < 0 ? 0 : a.clip); // name record +0x0A index = AISEQS name-table index
    s.feet = feetOf(w, a);
    return s;
}

// FUN_00504730(EAX = block, EDX = player +0x74 = newest instance).
void putAnim(const sim::World& w, pr::ReplayRecord& r, std::size_t o, const sim::AnimCtl& ctl) {
    if (ctl.inst <= 0 || ctl.inst > sim::kAnimInstances) return pr::encodeRecordAnim(r, o, nullptr, nullptr);
    const sim::AnimInstance& a = w.anim.inst[std::size_t(ctl.inst - 1)];
    const pr::RecordAnimSource sa = sourceOf(w, a);
    if (a.prev > 0 && a.prev <= sim::kAnimInstances) {
        const pr::RecordAnimSource sp = sourceOf(w, w.anim.inst[std::size_t(a.prev - 1)]);
        return pr::encodeRecordAnim(r, o, &sa, &sp);
    }
    pr::encodeRecordAnim(r, o, &sa, nullptr);
}

} // namespace

void recordOf(const sim::World& w, pr::ReplayRecord& r) {
    r.set16(pr::rec::kBall, w.ball.posI.x);
    r.set16(pr::rec::kBall + 2, w.ball.posI.y);
    r.set16(pr::rec::kBall + 4, w.ball.posI.z);
    r.set16(pr::rec::kBall + 6, w.ball.rollPhase);
    r.set16(pr::rec::kBall + 8, w.ball.heading);
    const int n0 = w.teams[0].playerCount & 0xF, n1 = w.teams[1].playerCount & 0xF;
    r.set16(pr::rec::kCounts, n0 | n1 << 4 | (w.ball.outKind & 0xF) << 8 | (w.ball.netKind & 0xF) << 12);
    for (int t = 0; t < 2; ++t) {
        const int n = t ? n1 : n0;
        for (int k = 0; k < n && k < sim::kPlayersPerTeam; ++k) {
            const int pid = w.teams[std::size_t(t)].players[k];
            if (pid < 0 || pid >= sim::kPlayers) continue;
            const sim::PlayerState& P = w.players[std::size_t(pid)];
            putPos(r, (t ? pr::rec::kPosTeam1 : pr::rec::kPosTeam0) + std::size_t(k) * pr::rec::kPosBlock, P.pos, P.animFacing);
            putAnim(w, r, (t ? pr::rec::kAnimTeam1 : pr::rec::kAnimTeam0) + std::size_t(k) * pr::rec::kAnimBlock, P.anim);
        }
    }
    const sim::PlayerState& R = w.players[sim::kReferee]; // M 0x66764C: pos 0x667650, facing 0x66765C
    putPos(r, pr::rec::kPosRef, R.pos, R.animFacing);
    putAnim(w, r, pr::rec::kAnimRef, R.anim);
    r.set32(pr::rec::kFrame, std::uint32_t(w.time.totalFrames)); // DAT_0065F1D4
}

pr::RecordIdentity recordIdentity(const sim::World& w, const pr::MatchSnapshot& live) {
    pr::RecordIdentity id;
    for (int t = 0; t < 2; ++t)
        for (int k = 0; k < sim::kPlayersPerTeam; ++k) {
            const int pid = w.teams[std::size_t(t)].players[k];
            if (pid >= 0 && pid < sim::kPlayers) id.slot[std::size_t(t)][std::size_t(k)] = live.players[std::size_t(pid)];
            id.slot[std::size_t(t)][std::size_t(k)].team = std::uint8_t(t);
        }
    return id;
}

int pollingTrigger(const sim::World& w) {
    // The poll that returns 0 is also the frame the sequence moves on, so a tick-end check accepts the
    // polling step and later steps of the same sequence.
    if (w.match.seqId == 7 && w.match.seqStep >= 1) return 2;    // MatchSeq_goalCelebration 0x472CCC
    if (w.match.seqId == 4 && w.match.seqStep >= 3) return 0x14; // MatchSeq_takeRestart 0x47306A..
    return -1;
}

std::vector<std::uint8_t> highlightMatchBlock(const sim::World& w) { // 0x402FEC
    std::vector<std::uint8_t> b(presentation::highlight::kExtra, 0);
    auto put = [&](std::size_t o, std::int32_t v) {
        for (int k = 0; k < 4; ++k) b[o + std::size_t(k)] = std::uint8_t(std::uint32_t(v) >> (8 * k));
    };
    for (int t = 0; t < 2; ++t) {
        put(std::size_t(t) * 0x530, w.opt.teamPlayers[t]);
        put(std::size_t(t) * 0x530 + 4, w.teams[std::size_t(t)].playerCount);
    }
    const sim::Pitch& p = w.pitch;
    put(0xA6C, p.length), put(0xA70, p.width), put(0xA74, p.penAreaDepth), put(0xA78, p.penAreaWidth);
    put(0xA7C, p.goalAreaDepth), put(0xA80, p.goalAreaWidth), put(0xA84, p.goalWidthVisual);
    put(0xA88, w.match.score[0]), put(0xA8C, w.match.score[1]), put(0xA90, w.match.elapsedSec);
    put(0xA94, 11);
    return b;
}

} // namespace f99::app
