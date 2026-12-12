#include "replay_record.hpp"

#include "f99/bytes.hpp"
#include "f99/presentation/kits.hpp"

#include <algorithm>
#include <limits>

namespace f99::app {

namespace pr = presentation;

namespace {

// Highlight_captureMatch (0x402FEC): a keeper flag followed by the expanded player (0x403093..0x4030C8).
constexpr std::size_t kTeamStride = 0x530, kPlayersOffset = 0xCC, kPlayerStride = 0x44;
constexpr std::size_t kSkinTone = 4 + 0x0B, kShirtNumber = 4 + 0x26; // Player_expandFcdb 0x52061E / 0x520612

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
        const auto& team = w.teams[std::size_t(t)];
        const std::size_t base = std::size_t(t) * kTeamStride;
        put(base, w.opt.teamPlayers[t]);
        put(base + 4, team.playerCount);
        for (int k = 0; k < team.playerCount && k < sim::kPlayersPerTeam; ++k) {
            const auto& player = w.players[std::size_t(team.players[k])];
            const std::size_t offset = base + kPlayersOffset + std::size_t(k) * kPlayerStride;
            put(offset, player.slot == 0);
            const auto& squad = w.data->sheets[t].squad;
            if (std::size_t(player.dbPlayer) >= squad.size()) continue;
            const auto look = pr::lookOf(squad[std::size_t(player.dbPlayer)]);
            b[offset + kSkinTone] = std::uint8_t(look.skin);
            b[offset + kShirtNumber] = std::uint8_t(look.number);
        }
    }
    const sim::Pitch& p = w.pitch;
    put(0xA6C, p.length), put(0xA70, p.width), put(0xA74, p.penAreaDepth), put(0xA78, p.penAreaWidth);
    put(0xA7C, p.goalAreaDepth), put(0xA80, p.goalAreaWidth), put(0xA84, p.goalWidthVisual);
    put(0xA88, w.match.score[0]), put(0xA8C, w.match.score[1]), put(0xA90, w.match.elapsedSec);
    put(0xA94, 11);
    return b;
}

void applyHighlightMatchBlock(const sim::World& w, std::span<const std::uint8_t> block,
                              pr::RecordIdentity& identity, pr::HudView& hud) {
    if (block.size() < pr::highlight::kExtra) return;
    for (std::size_t t = 0; t < identity.slot.size(); ++t) {
        const std::size_t base = t * kTeamStride;
        const auto count = ByteReader(block, base + 4).u32le();
        if (count > identity.slot[t].size()) continue;
        const auto players = block.subspan(base + kPlayersOffset, count * kPlayerStride);
        // Older native saves left this entire region zero; keep the line-up from the header teams.
        if (std::ranges::all_of(players, [](auto b) { return b == 0; })) continue;
        for (std::size_t k = 0; k < count; ++k) {
            const auto entry = players.subspan(k * kPlayerStride, kPlayerStride);
            auto& view = identity.slot[t][k];
            view.role = ByteReader(entry).u32le() ? pr::Role::Goalkeeper : pr::Role::Outfield;
            view.shirtNumber = entry[kShirtNumber];
            view.skinTone = std::int8_t(entry[kSkinTone] & 3);
        }
    }
    ByteReader scoreboard(block, 0xA88);
    hud.score = {scoreboard.i32le(), scoreboard.i32le()};
    const auto elapsed = scoreboard.i32le();
    if (elapsed >= 0 && elapsed <= std::numeric_limits<std::int32_t>::max() / 60) {
        sim::World clock;
        clock.match = w.match;
        clock.match.clockFrames = 0; // the saved clock is in whole seconds
        hud.clockSeconds = float(sim::MatchClock_toGameSeconds(clock, elapsed));
    }
}

} // namespace f99::app
