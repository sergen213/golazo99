// Team setup block 0x52168C and its helpers (0x524xxx / 0x522xxx), ported instruction by instruction from
// FIFA99.EXE v1.1; oracle-checked against the exe in unicorn (reverse/gameplay/oracle/otactics.py).
#include "f99/gameplay/tactics.hpp"

#include "f99/gameplay/game.hpp"
#include "f99/gameplay/team_management.hpp"

#include <algorithm>
#include <cstring>

namespace f99::gameplay {

namespace {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;

// 0x592C4C: 7-byte formation descriptors indexed by the FCDB team style (5 bits, so the index runs past the 17
// real entries into the following data exactly as the exe reads it); 0x592CB5 / 0x592CBC are entries 15 / 16.
constexpr u8 kStyleDesc[33 * 7] = {
    0x01, 0x01, 0x04, 0x04, 0x01, 0x00, 0x00, 0x01, 0x01, 0x04, 0x03, 0x02, 0x00, 0x00, 0x01, 0x01, 0x03, 0x05, 0x01, 0x00, 0x00,
    0x01, 0x01, 0x03, 0x04, 0x02, 0x00, 0x00, 0x01, 0x01, 0x03, 0x03, 0x03, 0x00, 0x00, 0x01, 0x00, 0x04, 0x04, 0x02, 0x00, 0x00,
    0x01, 0x00, 0x04, 0x03, 0x03, 0x00, 0x00, 0x01, 0x00, 0x03, 0x05, 0x02, 0x00, 0x00, 0x01, 0x00, 0x03, 0x04, 0x03, 0x00, 0x00,
    0x01, 0x00, 0x05, 0x04, 0x01, 0x00, 0x00, 0x01, 0x00, 0x05, 0x03, 0x02, 0x00, 0x00, 0x01, 0x00, 0x03, 0x03, 0x04, 0x00, 0x00,
    0x01, 0x00, 0x03, 0x02, 0x05, 0x00, 0x00, 0x01, 0x00, 0x04, 0x02, 0x04, 0x00, 0x00, 0x01, 0x00, 0x02, 0x01, 0x01, 0x00, 0x00,
    0x01, 0x00, 0x05, 0x04, 0x01, 0x00, 0x00, 0x01, 0x00, 0x03, 0x04, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x3A, 0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0xFE, 0xFF, 0x01, 0x00, 0x02,
    0x00, 0x00, 0x00, 0x3A, 0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x80, 0x0F, 0x00, 0x00, 0x04, 0x00,
    0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x3A, 0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00, 0xFE, 0xFF, 0x01,
};
const u8* styleDesc(int style) { return kStyleDesc + style * 7; }

// 0x592CC4: per slot {slot, position masks for 5 passes (mode 1), slot masks for 5 passes (mode 0)} (0x524630).
constexpr int kFill[17][11] = {
    {0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0},
    {1, 2, 58, 126, 1792, 131070, 2, 58, 126, 512, 3968},
    {4, 16, 58, 126, 1792, 131070, 58, 58, 126, 512, 3968},
    {3, 8, 58, 126, 1792, 131070, 24, 58, 126, 512, 3968},
    {5, 32, 58, 126, 1792, 131070, 48, 58, 126, 512, 3968},
    {14, 16384, 57344, 126976, 3968, 131070, 57344, 57344, 126976, 512, 3968},
    {13, 8192, 57344, 126976, 3968, 131070, 8192, 57344, 126976, 512, 3968},
    {15, 32768, 57344, 126976, 3968, 131070, 32768, 57344, 126976, 512, 3968},
    {9, 512, 1792, 3968, 126, 131070, 0, 0, 0, 512, 57402},
    {8, 256, 1792, 3968, 126, 131070, 0, 0, 0, 256, 57402},
    {10, 1024, 1792, 3968, 126, 131070, 0, 0, 0, 1024, 57402},
    {12, 4096, 0, 126976, 2176, 131070, 4096, 8320, 16384, 126976, 3968},
    {16, 65536, 0, 126976, 2176, 131070, 65536, 34816, 16384, 126976, 3968},
    {7, 128, 0, 3968, 126976, 131070, 0, 0, 0, 128, 4100},
    {11, 2048, 0, 3968, 126976, 131070, 0, 0, 0, 2048, 65600},
    {2, 4, 0, 126, 1792, 131070, 4, 24, 128, 58, 3968},
    {6, 64, 0, 126, 1792, 131070, 64, 48, 2048, 58, 3968},
};
constexpr int kTakerOrder0[17] = {11, 10, 9, 8, 7, 6, 5, 4, 1, 3, 2, 16, 15, 14, 13, 12, 0}; // 0x592C08
constexpr int kTakerOrder1[17] = {7, 8, 9, 10, 11, 2, 3, 4, 1, 5, 6, 12, 13, 14, 15, 16, 0}; // 0x592BC4

u16 rd16(const u8* p) { return u16(p[0] | p[1] << 8); }
void wr16(u8* p, u16 v) { p[0] = u8(v), p[1] = u8(v >> 8); }

// 14-byte squad record built by 0x524890 / 0x52498C.
struct Rec {
    u16 id = 0;
    u8 b1 = 0, overall = 0, pos = 0, slot = 0, b5 = 0, attrA = 0, attrB = 0, injured = 0, suspended = 0, taken = 0, inSlot = 0, key = 0, flag = 0;
};

struct Team {
    bool club = false; // buf +0x6E
    int style = 0;     // buf +0x6F
    std::vector<u16> squad; // buf +0x8C, count +0x8A
};

int find(u32 id, const u16* ids, int n) { // 0x5208E8
    for (int i = 0; i < n; ++i)
        if (ids[i] == id) return i;
    return -1;
}

int sum5(const u8* c) { return c[0] + c[1] + c[2] + c[3] + c[4]; } // 0x524C70

int setUsed(const u8* c, u8* slots) { // 0x524C8C
    int n = sum5(c);
    slots[0] = c[0] > 0;
    slots[6] = c[1] > 0;
    for (int r = 0; r < 3; ++r) {
        u8 v = c[2 + r];
        u8* s = slots + 0xC + r * 0x1E;
        s[0] = v >= 4, s[6] = v >= 2, s[12] = v & 1, s[18] = v >= 2, s[24] = v >= 4;
    }
    return n;
}

void clearSlot(u8* s) { s[1] = 0, s[2] = 0, wr16(s + 4, 0); } // 0x524BE8
void clearRole(u8* slots, int role) { // 0x524C0C
    switch (role) {
    case 0: clearSlot(slots); break;
    case 1: clearSlot(slots + 6); break;
    case 2: case 3: case 4:
        for (int s = 0; s < 5; ++s) clearSlot(slots + 0xC + (role - 2) * 0x1E + s * 6);
        break;
    default: break; // unsigned compare: -1 is a no-op
    }
}

int roleToRemove(const u8* c) { // 0x524DD4
    if (c[1] > 0) return 1;
    if (c[4] > 1) return 4;
    if (c[3] > 1) return 3;
    if (c[2] > 2) return 2;
    if (c[4] > 0) return 4;
    if (c[3] > 0) return 3;
    if (c[2] > 0) return 2;
    if (c[0] > 0) return 0;
    return -1;
}

int roleToAdd(const u8* c, const u8* want) { // 0x524E44
    for (int i = 0; i <= 4; ++i)
        if (want[i] > c[i]) return i;
    return -1;
}

void clearAllSlots(TacticsBlock& b) { // 0x522BF0
    for (int f = 0; f < 3; ++f) {
        u8* slots = b.data() + kFormationRecord + f * kFormationRecordSize + kSlotsOffset;
        std::memset(slots, 0, 0x66);
    }
    std::memset(b.data() + kTakersOffset, 0, 0x12);
    std::memset(b.data() + kSubsOffset, 0, 0x12);
}

int squadRecs(const Game& g, const Team& t, Rec* out) { // 0x524890: returns the available (fit, unsuspended) count
    int avail = 0;
    for (std::size_t i = 0; i < t.squad.size(); ++i) {
        u16 id = t.squad[i];
        auto p = playerSetupInfo(g, id);
        auto st = g.competition.playerStats(id); // 0x4A7B10
        Rec& r = out[i];
        r.id = id;
        r.pos = r.slot = t.club ? p.clubPosition : p.natPosition;
        r.overall = p.overall;
        r.attrA = p.attrA, r.attrB = p.attrB;
        r.injured = st.injuryGames > 0;
        r.suspended = st.suspended > 0;
        r.flag = t.club ? p.flagClub : p.flagNat;
        r.key = r.taken = r.inSlot = 0;
        if (!r.suspended && !r.injured) ++avail;
    }
    return avail;
}

int slotRecs(const Game& g, const Team& t, const u8* slots, Rec* out) { // 0x52498C
    int k = 0;
    for (int s = 0; s < 17; ++s) {
        const u8* sl = slots + s * 6;
        if (!sl[0]) continue;
        u16 id = rd16(sl + 4);
        auto p = playerSetupInfo(g, id);
        Rec& r = out[k++];
        r.id = id;
        r.pos = t.club ? p.clubPosition : p.natPosition;
        r.overall = p.overall;
        r.flag = t.club ? p.flagClub : p.flagNat;
        r.slot = u8(s);
    }
    return k;
}

int bestCandidate(u32 mask, int n, Rec* recs) { // 0x5244CC
    int cand[32], nc = 0;
    for (int i = 0; i < n; ++i)
        if (!recs[i].taken && (mask & (1u << (recs[i].key & 31)))) cand[nc++] = i;
    if (nc == 1) return cand[0];
    if (nc == 0) return -1;
    int sub[32], ns = 0;
    for (int i = 0; i < nc; ++i)
        if (recs[cand[i]].flag) sub[ns++] = cand[i];
    if (ns == 1) return sub[0];
    if (ns == 0) std::copy_n(cand, nc, sub), ns = nc;
    int best = sub[0], bv = recs[best].overall;
    for (int i = 1; i < ns; ++i)
        if (recs[sub[i]].overall > bv) bv = recs[sub[i]].overall, best = sub[i];
    return best;
}

int fillPass(int pass, int mode, int missing, int filled, int n, Rec* recs, u8* slots) { // 0x524630
    if (filled >= missing) return filled;
    for (const auto& e : kFill) {
        u8* sl = slots + e[0] * 6;
        if (!sl[0] || rd16(sl + 4)) continue;
        u32 mask = pass >= 5 ? 0xFFFFFFFFu : u32(mode == 1 ? e[1 + pass] : e[6 + pass]);
        int i = bestCandidate(mask, n, recs);
        if (i < 0) continue;
        wr16(sl + 4, recs[i].id);
        ++filled;
        recs[i].taken = 1, recs[i].inSlot = 1;
        if (filled >= missing) return filled;
    }
    return filled;
}

void fillSlots(int mode, int n, Rec* recs, u8* slots) { // 0x5246EC
    if (n <= 0) return;
    u16 ids[17];
    int missing = 0;
    for (int s = 0; s < 17; ++s) {
        ids[s] = slots[s * 6] ? rd16(slots + s * 6 + 4) : 0;
        if (slots[s * 6] && ids[s] == 0) ++missing;
    }
    for (int i = 0; i < n; ++i) {
        Rec& r = recs[i];
        int idx = find(r.id, ids, 17);
        r.inSlot = idx >= 0;
        r.taken = r.suspended || r.injured || idx >= 0;
        r.key = mode == 1 ? r.pos : idx >= 0 ? u8(idx) : r.slot;
    }
    int filled = 0;
    for (int pass = 0; missing > 0;) {
        filled = fillPass(pass, mode, missing, filled, n, recs, slots);
        if (++pass > 5 || filled >= missing) break;
    }
    if (filled == missing) return;
    for (int i = 0; i < n; ++i) recs[i].taken = u8((recs[i].injured ? 0 : 1) | recs[i].suspended | recs[i].inSlot);
    for (int pass = 0; filled < missing;) {
        filled = fillPass(pass, mode, missing, filled, n, recs, slots);
        if (++pass > 5) break;
    }
}

int argmax(int n, const int* a) { // 0x524E78
    int best = 0, v = a[0];
    for (int i = 1; i < n; ++i)
        if (a[i] > v) v = a[i], best = i;
    return best;
}

u16 takerByOrder(const u8* slots, const int* order, const int* busy) { // 0x524EA8
    for (int k = 0; k < 17; ++k)
        if (slots[order[k] * 6] && busy[order[k]] == 0) return rd16(slots + order[k] * 6 + 4);
    for (int k = 0; k < 17; ++k)
        if (slots[order[k] * 6]) return rd16(slots + order[k] * 6 + 4);
    return 0;
}

void takers(TacticsBlock& b, bool fiveASide, const Rec* recs, int n) { // 0x522EA4 (with 0x524A20)
    const u8* slots = b.data() + kFormationRecord + kSlotsOffset;
    int A[17], B[17], C[17];
    u16 D[17];
    for (int s = 0; s < 17; ++s) {
        A[s] = B[s] = -1, C[s] = 1, D[s] = 0;
        if (!slots[s * 6]) continue;
        u16 id = rd16(slots + s * 6 + 4);
        int j = 0;
        while (j < n && recs[j].id != id) ++j;
        // An id missing from the squad indexes record -1, which reads the stacked return address 0x521ED5:
        // its +8 byte (0x52) is non-zero, i.e. the "unavailable" branch.
        if (j >= n || recs[j].injured) continue;
        D[s] = recs[j].id;
        A[s] = recs[j].attrA * 60 + recs[j].attrB * 40;
        B[s] = recs[j].attrB * 60 + recs[j].attrA * 40;
        C[s] = 0;
    }
    if (A[0] > 0) A[0] = 0;
    if (B[0] > 0) B[0] = 0;
    u8* tk = b.data() + kTakersOffset;
    for (int i = 0; i < 4; ++i)
        if (u16 t = rd16(tk + 2 * i); t && find(t, D, 17) < 0) wr16(tk + 2 * i, 0);
    for (int i = 4; i < 9; ++i)
        if (u16 t = rd16(tk + 2 * i)) {
            int idx = find(t, D, 17);
            if (idx < 0) wr16(tk + 2 * i, 0);
            else B[idx] = -2;
        }
    for (int i = 0; i < 9; ++i) {
        if (rd16(tk + 2 * i)) continue;
        switch (i) {
        case 0: if (!fiveASide) wr16(tk, takerByOrder(slots, kTakerOrder0, C)); break;
        case 1: if (!fiveASide) wr16(tk + 2, takerByOrder(slots, kTakerOrder1, C)); break;
        case 2: wr16(tk + 4, rd16(slots + argmax(17, A) * 6 + 4)); break;
        case 3: wr16(tk + 6, rd16(slots + argmax(17, B) * 6 + 4)); break;
        default:
            if (fiveASide) break;
            int j = argmax(17, B);
            if (B[j] > -2) wr16(tk + 2 * i, rd16(slots + j * 6 + 4));
            B[j] = -2;
        }
    }
}

void topUpSubs(int need, int n, const Rec* recs, int have, u8* subs, const u16* slotIds) { // 0x522C60
    int injured[32], ni = 0, cand[32], nc = 0, score[32], fin[64], nf = 0;
    u16 subIds[9];
    for (int i = 0; i < have; ++i) subIds[i] = rd16(subs + 2 * i);
    for (int i = 0; i < n; ++i) {
        const Rec& r = recs[i];
        if (find(r.id, slotIds, 17) >= 0 || find(r.id, subIds, have) >= 0) continue;
        if (r.suspended) fin[nf++] = i;
        else if (r.injured) injured[ni++] = i;
        else cand[nc] = i, score[nc++] = -int(r.overall);
    }
    if (need > nf) {
        for (int i = 0; i < ni; ++i) fin[nf + i] = injured[i];
        nf += ni;
        if (need > nf)
            for (int k = 0; k < nc; ++k) {
                int m = argmax(nc, score);
                fin[nf + k] = cand[m];
                score[m] = -9999;
            }
    }
    for (int i = 0; i < need && have + i < 9; ++i) wr16(subs + 2 * (have + i), recs[fin[i]].id);
}

Team teamInfo(const Game& g, std::size_t teamIndex) { // the 0x4ABD90 fields 0x52168C reads
    const auto& t = g.data.db.teams.at(teamIndex);
    return {t.isClub, int(t.raw[5] >> 10 & 0x1F), squad(g, teamIndex)};
}

u8* rec(TacticsBlock& b, int f) { return b.data() + kFormationRecord + f * kFormationRecordSize; }

// 6-bit position field i of a tmmng record: dword 1 + i / 3, bits 14 + 6 * (i % 3); stored as value + 0x20.
u8 posField(const TmmngRecord& r, int i) { return u8((r[std::size_t(1 + i / 3)] >> (14 + 6 * (i % 3)) & 0x3F) - 0x20); }
void putPosField(TmmngRecord& r, int i, u8 v) {
    u32& d = r[std::size_t(1 + i / 3)];
    int sh = 14 + 6 * (i % 3);
    d = (d & ~(0x3Fu << sh)) | (u32(u8(v + 0x20)) & 0x3F) << sh;
}
// Descriptor/mentality halves: f0 = d23 bits 0..15, f1 = d23 bits 16..31, f2 = d24 bits 0..15.
void unpackDesc(u32 h, u8* R) {
    R[1] = h >> 9 & 1, R[2] = h >> 10 & 1, R[3] = h & 7, R[4] = h >> 3 & 7, R[5] = h >> 6 & 7;
    R[6] = h >> 11 & 1, R[7] = h >> 12 & 1, R[0] = h >> 13 & 7;
}
u32 packDesc(const u8* R) {
    return u32(R[1] & 1) << 9 | u32(R[2] & 1) << 10 | u32(R[3] & 7) | u32(R[4] & 7) << 3 | u32(R[5] & 7) << 6 |
           u32(R[6] & 1) << 11 | u32(R[7] & 1) << 12 | u32(R[0] & 7) << 13;
}

} // namespace

const std::uint8_t* formationDescriptor(int index) { return styleDesc(index); }

PlayerSetupInfo playerSetupInfo(const Game& g, std::uint16_t id) {
    PlayerSetupInfo p;
    auto pi = g.data.playerIndex(id);
    if (pi == std::size_t(-1)) return p;
    const auto& w = g.data.db.players[pi].raw;
    p.overall = u8(w[0] >> 25);
    p.flagNat = u8(w[4] >> 28 & 1), p.flagClub = u8(w[4] >> 29 & 1);
    const auto& cp = g.teamManagement.customPlayers;
    auto it = std::ranges::find_if(cp, [&](const auto& r) { return (r[0] & 0x3FFF) == id; });
    if (it == cp.end()) {
        p.clubPosition = u8(w[4] >> 15 & 0x1F), p.natPosition = u8(w[4] >> 10 & 0x1F);
        p.attrA = u8(w[3] >> 20 & 0xF), p.attrB = u8(w[3] >> 24 & 0xF);
    } else { // cusplyr.db record (0x5202B0 custom branch)
        const auto& c = *it;
        p.clubPosition = u8(c[0] >> 23 & 0x1F), p.natPosition = u8(c[3] >> 8 & 0x1F);
        p.attrA = u8(c[1] >> 16 & 0xF), p.attrB = u8(c[1] >> 20 & 0xF);
    }
    return p;
}

TacticsBlock buildTacticsBlock(const Game& g, std::size_t teamIndex, bool five) {
    TacticsBlock b{};
    const Team t = teamInfo(g, teamIndex);
    const u16 teamId = g.data.db.teams.at(teamIndex).id;
    const int n = int(t.squad.size());
    const int cap = five ? 5 : 11; // [esp+0x3AC]
    Rec recs[25]{};
    int state = 0; // [esp+0x3A8]
    u8* slots0 = rec(b, 0) + kSlotsOffset;
    if (const TmmngRecord* rp = findTmmng(g, teamId)) {
        const TmmngRecord& r = *rp;
        wr16(b.data(), teamId);
        b[5] = r[0] >> 25 & 1, b[6] = u8(r[24] >> 30), b[7] = r[0] >> 26 & 3, b[8] = r[0] >> 28 & 3, b[0xA] = u8(r[0] >> 30);
        for (int f = 0; f < 3; ++f) {
            u8* R = rec(b, f);
            std::memset(R + kSlotsOffset, 0, 0x66);
            unpackDesc(f == 0 ? r[23] & 0xFFFF : f == 1 ? r[23] >> 16 : r[24] & 0xFFFF, R);
            int cnt = setUsed(R + 1, R + kSlotsOffset);
            if (f == 0) b[3] = u8(cnt);
            int k = 0;
            for (int s = 0; s < 17; ++s) {
                u8* sl = R + kSlotsOffset + s * 6;
                if (!sl[0]) continue;
                if (k <= 10) {
                    sl[1] = posField(r, f * 22 + k);
                    sl[2] = posField(r, f * 22 + 11 + k);
                    if (f == 0) wr16(sl + 4, u16(r[std::size_t(1 + k)] & 0x3FFF));
                }
                ++k;
            }
        }
        u8* tk = b.data() + kTakersOffset;
        for (int i = 0; i < 11; ++i) wr16(tk + 2 * i, u16(r[std::size_t(12 + i)] & 0x3FFF)); // +0x154..+0x168
        wr16(b.data() + 0x16A, u16(r[24] >> 16 & 0x3FFF));
        wr16(b.data() + 0x16C, u16(r[0] >> 11 & 0x3FFF));
        wr16(b.data() + 0x16E, u16(r[25] & 0x3FFF));
        wr16(b.data() + 0x170, u16(r[25] >> 14 & 0x3FFF));
        wr16(b.data() + 0x172, u16(r[26] & 0x3FFF));
        wr16(b.data() + 0x174, u16(r[26] >> 14 & 0x3FFF));
        wr16(b.data() + 0x176, u16(r[27] & 0x3FFF));
        int avail = squadRecs(g, t, recs);
        for (int s = 0; s < 17; ++s) {
            u8* sl = slots0 + s * 6;
            if (!sl[0]) continue;
            int idx = find(rd16(sl + 4), t.squad.data(), n);
            if (idx >= 0) {
                recs[idx].slot = u8(s);
                if (!recs[idx].suspended && !recs[idx].injured) continue;
            }
            state = 1;
            wr16(sl + 4, 0);
        }
        int cnt = b[3];
        if (avail > cnt && cnt < cap) {
            state = 2;
            int add = avail < cap ? avail - cnt : cap - cnt;
            for (int c = 0; c < add; ++c)
                for (int f = 0; f < 3; ++f) {
                    u8* R = rec(b, f);
                    int role = roleToAdd(R + 1, styleDesc(t.style));
                    ++R[1 + role];
                    clearRole(R + kSlotsOffset, role);
                }
        } else if (avail < cnt || cnt > cap) {
            state = 2;
            int rem = avail >= cap ? cnt - cap : cnt - avail;
            for (int c = 0; c < rem; ++c)
                for (int f = 0; f < 3; ++f) {
                    u8* R = rec(b, f);
                    int role = roleToRemove(R + 1);
                    --R[1 + role];
                    clearRole(R + kSlotsOffset, role);
                }
        }
        if (state == 2)
            for (int f = 0; f < 3; ++f) {
                int c = setUsed(rec(b, f) + 1, rec(b, f) + kSlotsOffset);
                if (f == 0) b[3] = u8(c);
            }
        if (b[3] == 0) {
            clearAllSlots(b);
            return b;
        }
        if (state == 2) fillSlots(0, n, recs, slots0);
        else if (state == 1) fillSlots(1, n, recs, slots0);
        if (state != 0) takers(b, five, recs, n);
    } else {
        wr16(b.data(), teamId);
        b[0xA] = 2, b[0x78] = 4, b[0xE6] = 0;
        clearAllSlots(b);
        if (!five) {
            std::memcpy(rec(b, 0) + 1, styleDesc(t.style), 7);
            std::memcpy(rec(b, 1) + 1, styleDesc(15), 7);
            std::memcpy(rec(b, 2) + 1, styleDesc(16), 7);
        } else {
            for (int f = 0; f < 3; ++f) std::memcpy(rec(b, f) + 1, styleDesc(t.style), 7);
        }
        b[3] = u8(sum5(rec(b, 0) + 1));
        int avail = squadRecs(g, t, recs);
        int rem = b[3] - avail;
        for (int c = 0; c < rem; ++c)
            for (int f = 0; f < 3; ++f) {
                u8* R = rec(b, f);
                --R[1 + roleToRemove(R + 1)];
            }
        for (int f = 0; f < 3; ++f) {
            int c = setUsed(rec(b, f) + 1, rec(b, f) + kSlotsOffset);
            if (f == 0) b[3] = u8(c);
        }
        if (b[3] == 0) return b;
        fillSlots(1, n, recs, slots0);
        takers(b, five, recs, n);
    }
    // 0x521AA7: formations 1 and 2 re-fill their slots from the starting eleven of formation 0.
    Rec recs2[16]{};
    int n2 = slotRecs(g, t, slots0, recs2);
    for (int f = 1; f < 3; ++f) {
        u8* sl = rec(b, f) + kSlotsOffset;
        for (int s = 0; s < 17; ++s) wr16(sl + s * 6 + 4, 0);
        fillSlots(1, n2, recs2, sl);
    }
    for (int f = 1; f < 3; ++f) { // keep the goalkeeper of formation 0 in slot 0
        u8* sl = rec(b, f) + kSlotsOffset;
        u16 gk = rd16(slots0 + 4);
        for (int s = 0; s < 17; ++s)
            if (rd16(sl + s * 6 + 4) == gk) {
                u16 tmp = rd16(sl + 4);
                wr16(sl + 4, gk);
                wr16(sl + s * 6 + 4, tmp);
            }
    }
    u16 slotIds[17];
    for (int s = 0; s < 17; ++s) slotIds[s] = slots0[s * 6] ? rd16(slots0 + s * 6 + 4) : 0;
    u8* subs = b.data() + kSubsOffset;
    u16 keep[9];
    int nk = 0;
    for (int i = 0; i < 9; ++i) {
        u16 id = rd16(subs + 2 * i);
        if (!id) continue;
        if (find(id, t.squad.data(), n) >= 0 && find(id, slotIds, 17) < 0) keep[nk++] = id;
        wr16(subs + 2 * i, 0);
    }
    for (int i = 0; i < nk; ++i) wr16(subs + 2 * i, keep[i]);
    int maxSubs = t.club ? 0x10 : 0x16;
    int rest = n - nk;
    if (rest < maxSubs) {
        int k = std::min(maxSubs - rest, 9);
        for (int i = k - 1; i >= 0; --i) wr16(subs + 2 * i, 0);
    } else if (rest > maxSubs)
        topUpSubs(rest - maxSubs, n, recs, nk, subs, slotIds);
    return b;
}

void validateTactics(const Game& g, std::size_t teamIndex, TacticsBlock& b) {
    u8* R = rec(b, b[4]);
    b[5] = std::min<u8>(b[5], 1);
    R[0] = std::min<u8>(R[0], 4);
    for (int i = 6; i < 10; ++i) b[std::size_t(i)] = std::min<u8>(b[std::size_t(i)], 3);
    u8* c = R + 1;
    for (int i : {2, 3, 4}) c[i] = std::min<u8>(c[i], 5);
    for (int i : {0, 1, 5, 6}) c[i] = std::min<u8>(c[i], 1);
    u8* slots = R + kSlotsOffset;
    for (int s = 0; s < 17; ++s)
        for (int k : {1, 2}) slots[s * 6 + k] = u8(std::clamp<int>(std::int8_t(slots[s * 6 + k]), -0x20, 0x1F));
    u8 have[5] = {}; // 0x524B7C: used slots per role
    have[0] = slots[0], have[1] = slots[6];
    for (int r = 0; r < 3; ++r)
        for (int s = 0; s < 5; ++s) have[2 + r] = u8(have[2 + r] + slots[0xC + r * 0x1E + s * 6]);
    const Team t = teamInfo(g, teamIndex);
    Rec recs[25]{};
    int n = slotRecs(g, t, rec(b, 0) + kSlotsOffset, recs);
    bool changed[5] = {};
    bool any = false;
    for (int i = 0; i < 5; ++i)
        if (have[i] != c[i]) changed[i] = any = true, clearRole(slots, i);
    if (any) {
        if (changed[2] && changed[4] && !changed[3]) clearRole(slots, 3);
        setUsed(c, slots);
        fillSlots(b[4] != 0 ? 1 : 0, n, recs, slots);
    }
    takers(b, false, recs, n);
}

bool saveTactics(Game& g, std::size_t teamIndex, TacticsBlock& b) {
    const u16 teamId = g.data.db.teams.at(teamIndex).id;
    if (!findTmmng(g, teamId) && g.teamManagement.tmmng.size() >= kTmmngCapacity) return false; // 0x4A8950 full
    validateTactics(g, teamIndex, b);
    // 0x523460 packer
    TmmngRecord r{};
    if (const TmmngRecord* old = findTmmng(g, teamId)) r = *old;
    auto field = [](u32& d, int sh, int bits, u32 v) { d = (d & ~(((1u << bits) - 1) << sh)) | (v & ((1u << bits) - 1)) << sh; };
    field(r[0], 0, 11, teamId);
    field(r[0], 25, 1, b[5]);
    field(r[24], 30, 2, b[6]);
    field(r[0], 26, 2, b[7]);
    field(r[0], 28, 2, b[8]);
    field(r[0], 30, 2, b[0xA]);
    for (int f = 0; f < 3; ++f) {
        const u8* F = rec(b, f);
        u32 d = packDesc(F);
        if (f == 0) field(r[23], 0, 16, d);
        else if (f == 1) field(r[23], 16, 16, d);
        else field(r[24], 0, 16, d);
        int k = 0;
        for (int s = 0; s < 17; ++s) {
            const u8* sl = F + kSlotsOffset + s * 6;
            if (!sl[0]) continue;
            if (k <= 10) {
                putPosField(r, f * 22 + k, sl[1]);
                putPosField(r, f * 22 + 11 + k, sl[2]);
                if (f == 0) field(r[std::size_t(1 + k)], 0, 14, rd16(sl + 4));
            }
            ++k;
        }
    }
    for (int i = 0; i < 11; ++i) field(r[std::size_t(12 + i)], 0, 14, rd16(b.data() + kTakersOffset + 2 * i));
    field(r[24], 16, 14, rd16(b.data() + 0x16A));
    field(r[0], 11, 14, rd16(b.data() + 0x16C));
    field(r[25], 0, 14, rd16(b.data() + 0x16E));
    field(r[25], 14, 14, rd16(b.data() + 0x170));
    field(r[26], 0, 14, rd16(b.data() + 0x172));
    field(r[26], 14, 14, rd16(b.data() + 0x174));
    field(r[27], 0, 14, rd16(b.data() + 0x176));
    storeTmmng(g, r);
    return true;
}

const TmmngRecord* findTmmng(const Game& g, std::uint16_t teamId) {
    for (const auto& r : g.teamManagement.tmmng)
        if ((r[0] & 0x7FF) == teamId) return &r;
    return nullptr;
}
void storeTmmng(Game& g, const TmmngRecord& r) {
    auto& t = g.teamManagement.tmmng;
    std::erase_if(t, [&](const auto& x) { return (x[0] & 0x7FF) == (r[0] & 0x7FF); });
    t.insert(std::ranges::upper_bound(t, r[0] & 0x7FF, {}, [](const auto& x) { return x[0] & 0x7FF; }), r);
}
void eraseTmmng(Game& g, std::uint16_t teamId) {
    std::erase_if(g.teamManagement.tmmng, [&](const auto& x) { return (x[0] & 0x7FF) == teamId; });
}

} // namespace f99::gameplay
