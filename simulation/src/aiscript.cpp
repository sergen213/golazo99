// Cut-scene script engine: AISCRIPT.VIV loading (Script_loadAll 0x40A240), registration
// (0x4625E0), selection (0x4643F0 / 0x46484C / 0x4621F0 / 0x4628FC / 0x464CD4), the per-frame
// runner (0x463DD4 / 0x462824 / 0x463F58) with its event executors (0x463004 sound, 0x46312C camera,
// 0x4637B0 actor, 0x463D10 ball) and the presentation-trigger table (0x474D40 / 0x474A44).
// Transcribed from the disassembly of FIFA99.EXE v1.1; see aiscript.hpp for the memory model.
#include "f99/sim/aiscript.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/sim/data.hpp"
#include "f99/sim/sim.hpp"

namespace f99::sim {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using i16 = std::int16_t;
using i32 = std::int32_t;

bool Pitch_inPenaltyArea(const World& w, const Vec3& p); // rules.hpp (unused here; keeps include order free)

namespace {

// ---- engine globals (exe addresses) ----
constexpr u32 kTeamGroup = 0x6633AC; // i16[2] script group of team 0 / 1 (-1 none)
constexpr u32 kCategory = 0x6633B0;  // i16 id of the running script
constexpr u32 kBallSide = 0x6633B2;  // i16 ball z >= 0 at start
constexpr u32 kRequest = 0x6633B4;   // i16 requested category id
constexpr u32 kLeaderSet = 0x6633B6; // i16
constexpr u32 kLeader = 0x6633BA;    // i16 slot of the first actor (dword read at 0x6633B8 >> 16)
constexpr u32 kBusy = 0x6633BC;      // i16 1 = no actor events (stopped / idle)
constexpr u32 kFinished = 0x6633BE;  // i16 actors done
constexpr u32 kTracks = 0x6633C0;    // i16 actor tracks (+1 referee)
constexpr u32 kMirX = 0x6633C2, kMirZ = 0x6633C4; // i16 +-1
constexpr u32 kActors = 0x6633C6;    // i16 players taking part (+1 referee)
constexpr u32 kStepped = 0x6633C8;   // i16 actors processed this step
constexpr u32 kLastId = 0x6633CA;    // i16
constexpr u32 kAnchor = 0x6633CC;    // i32[3]
constexpr u32 kRefIdx = 0x6633DC, kBallIdx = 0x6633E0, kCamIdx = 0x6633E4, kSoundIdx = 0x6633E8;
constexpr u32 kAnimBase = 0x6633EC;  // registered anim base id (-1 none)
constexpr u32 kFrame = 0x6633F0, kTotal = 0x6633F4;
constexpr u32 kW8 = 0x6633F8, kWC = 0x6633FC, kW0 = 0x663400, kW4 = 0x663404; // goal-script weighting
constexpr u32 kStepAt = 0x663408, kStepPrev = 0x66340C;
constexpr u32 kContext = 0x663410, kMask = 0x663414, kPeriodSeen = 0x663418;
constexpr u32 kEnd420 = 0x663420, kEnd424 = 0x663424;
constexpr u32 kSel = 0x663428, kSelRec = 0x66342C, kSelViv = 0x66374C, kList = 0x663A6C;
constexpr u32 kFocus = 0x663A70, kBallActor = 0x663A74, kCamTrack = 0x663A78;
constexpr u32 kActorSlots = 0x663A7C;     // 22 x {i32 event count, player ptr, track ptr}
constexpr u32 kCats = 0x663B84;      // 18 x 0xBC {i32 last, i32 count, ptr[45]}
constexpr u32 kCurrent = 0x6648BC;
constexpr u32 kCam = 0x6632EC;       // ScriptCam block (0xC0 bytes)
constexpr u32 kClock = 0x663308;     // camera clock (cam +0x1C)
constexpr u32 kState = 0x6633D8, kCutScene = 0x66341C;
constexpr u32 kList660724 = 0x660724;

// ---- memory ----
u8* cellByte(World& w, u32 a) {
    if (a >= kState && a < kState + 4) return reinterpret_cast<u8*>(&w.match.scriptState) + (a - kState);
    if (a >= kCutScene && a < kCutScene + 4) return reinterpret_cast<u8*>(&w.match.cutScene) + (a - kCutScene);
    if (a >= kScriptMem && a < kScriptMemEnd) return &w.script.mem[a - kScriptMem];
    if (a >= kScriptArena && a - kScriptArena < w.scriptArena.size()) return &w.scriptArena[a - kScriptArena];
    return nullptr;
}
u8 rb(const World& w, u32 a) {
    const u8* p = cellByte(const_cast<World&>(w), a);
    return p ? *p : 0; // shortcut: unmapped reads (exe faults / foreign memory) read 0
}
void wb(World& w, u32 a, u8 v) {
    if (u8* p = cellByte(w, a)) *p = v;
}
u32 r32(const World& w, u32 a) { return rb(w, a) | rb(w, a + 1) << 8 | rb(w, a + 2) << 16 | static_cast<u32>(rb(w, a + 3)) << 24; }
i32 s32(const World& w, u32 a) { return static_cast<i32>(r32(w, a)); }
i32 s16(const World& w, u32 a) { return static_cast<i16>(rb(w, a) | rb(w, a + 1) << 8); }
u32 u16r(const World& w, u32 a) { return rb(w, a) | rb(w, a + 1) << 8; }
i32 s8(const World& w, u32 a) { return static_cast<std::int8_t>(rb(w, a)); }
void w32(World& w, u32 a, u32 v) {
    for (int k = 0; k < 4; ++k) wb(w, a + k, static_cast<u8>(v >> (8 * k)));
}
void w16(World& w, u32 a, u32 v) {
    wb(w, a, static_cast<u8>(v));
    wb(w, a + 1, static_cast<u8>(v >> 8));
}
void or8(World& w, u32 a, u8 v) { wb(w, a, rb(w, a) | v); }

// ---- pointers ----
u32 playerPtr(int pid) { return pid < 0 ? 0 : pid == kReferee ? kScriptReferee : kScriptPlayer + static_cast<u32>(pid) * kScriptPlayerStride; }
int pidOf(u32 p) {
    if (p == kScriptReferee) return kReferee;
    if (p >= kScriptPlayer && p < kScriptPlayer + kPlayers * kScriptPlayerStride && (p - kScriptPlayer) % kScriptPlayerStride == 0)
        return static_cast<int>((p - kScriptPlayer) / kScriptPlayerStride);
    return -1;
}
// Ptr + 0xD4 (posI) of a player / the referee (0x667668) as stored in the camera block -> pid.
int posPid(u32 p) { return pidOf(p - 0xd4); }
// Player pointers of other globals.
u32 ptrOf(int pid) { return playerPtr(pid); }

// Fixed division `cdq; idiv; shrd; idiv` (16.16 quotient).
i32 fdiv16(i32 a, i32 b) {
    const i32 q = a / b, r = a % b;
    return static_cast<i32>((static_cast<u32>(q) << 16) + static_cast<u32>(static_cast<i32>((static_cast<std::int64_t>(r) << 16) / b)));
}

// Team index ([[player+0x20]]) and in-team index ([player]) of an actor.
int teamOfPid(const World& w, int pid) { return w.players[static_cast<std::size_t>(pid)].team; }

// 0x452978 (EAX = z): team attacking the goal at that end.
int teamAttackingZ(const World& w, i32 z) {
    if (z > 0) return w.teams[0].side != 0 ? 1 : 0;
    return w.teams[0].side == 1 ? 0 : 1;
}

// ---- triggers ----
// Ticked handlers registered by the match loader (0x474C20): 0x4678DC camera director, 0x4680F4 /
// 0x46810C replay recorder. Returns 1 while busy. The recorder's ring side effects are presentation.
int tickedHandler(const World& w, u32 fn, int id, i32 elapsed) {
    const u32 e = static_cast<u32>(elapsed);
    switch (fn) {
    case 0x4678DC:
        if (id == 5) return e >= 0x78 ? 0 : 1;
        if (id == 6) return e >= 0xb4 ? 0 : 1;
        if (id == 8) return e >= 0xc ? 0 : 1;
        if (id == 0x14) return (w.match.restartType == 3 ? e >= 0x3c : e >= 0x78) ? 0 : 1;
        if (id == 0x1a) return e >= 0x168 ? 0 : 1;
        return 1;
    case 0x4680F4: return e >= 0x5a ? 0 : 1;
    case 0x46810C: return e >= 0x14 ? 0 : 1;
    default: return 0;
    }
}
int handlerCount(int id, u32 out[2]) {
    switch (id) {
    case 2: out[0] = 0x4680F4; return 1;
    case 5: case 6: case 8: case 0x1a: out[0] = 0x4678DC; return 1;
    case 0x14: out[0] = 0x4678DC; out[1] = 0x46810C; return 2;
    default: return 0;
    }
}

// ---- scripts in the arena ----
u32 cur(const World& w) { return r32(w, kCurrent); }
i32 evFrame(const World& w, u32 ev) { return s32(w, ev + 6) >> 16; }

void fire(World& w, int id) { SeqTrigger_fire(w, id); }

// 0x45F53C: AISEQS name-table entry of a clip name (case-insensitive, 10 chars) -> clip index, -1.
i32 clipByName(const World& w, u32 namePtr) {
    char name[11] = {};
    for (int k = 0; k < 10; ++k) name[k] = static_cast<char>(rb(w, namePtr + k));
    const auto& clips = w.data->anim.clips;
    for (std::size_t i = 0; i < clips.size(); ++i) {
        const std::string& c = clips[i].name;
        bool eq = true;
        for (int k = 0; k < 10 && eq; ++k) {
            const char a = k < static_cast<int>(c.size()) ? c[static_cast<std::size_t>(k)] : 0;
            eq = std::toupper(static_cast<unsigned char>(a)) == std::toupper(static_cast<unsigned char>(name[k]));
            if (eq && a == 0) break;
        }
        if (eq) return static_cast<i32>(i);
    }
    return -1;
}

// 0x4CC810 (EAX = name table, EDX = count): register script anims, base id 0x1C4 + slot * 0x80.
i32 animRegister(World& w, u32 names, i32 count) {
    if (!names) return -1;
    ScriptEngine& s = w.script;
    int k = s.animCursor;
    if (s.animSlots[k]) {
        const int start = s.animCursor;
        do {
            ++k;
            if (k >= 0x63) k = 0;
            if (k == start) return -1;
        } while (s.animSlots[k]);
    }
    s.animSlots[k] = names;
    s.animCursor = k;
    for (i32 i = 0; i < count; ++i) w32(w, names + i * 0x14, static_cast<u32>(clipByName(w, names + i * 0x14 + 8)));
    return (k << 7) + 0x1c4;
}

// 0x4CC89C (EAX = base id): unregister.
void animUnregister(World& w, i32 id) {
    const i32 e = id - 0x1c4;
    if (e & 0x7f) return;
    const i32 k = e >> 7;
    if (k < 0 || k >= 99 || !w.script.animSlots[k]) return;
    w.script.animSlots[k] = 0;
}

// ---- 0x4625E0 Script_register (EAX = id or -1, EDX = script) ----
int scriptRegister(World& w, i32 id, u32 sc) {
    if (!sc) return -3;
    const u32 ver = u16r(w, sc + 0xc);
    if (((ver & 0xf0) >> 4) != 4 || (ver & 0xf) != 4) return -3;
    if (id == -1) id = s32(w, sc);
    const u32 cat = kCats + static_cast<u32>(((id & 0xff0) >> 4) - 1) * 0xbc;
    if (id & 0xf) {
        w32(w, cat + 8, sc);
    } else {
        const i32 n = s32(w, cat + 4);
        if (n == 0x2d) return -2;
        w32(w, cat + 8 + n * 4, sc);
        sc = r32(w, cat + 8 + n * 4);
        w32(w, cat + 4, n + 1);
    }
    if (!sc) return -3;
    w32(w, sc + 0x1c, sc + 0x38);
    w32(w, sc + 0x20, r32(w, sc + 0x1c) + s16(w, sc + 0x1a) * 0x14);
    w32(w, sc + 0x24, r32(w, sc + 0x20) + s16(w, sc + 0x12) * 0x10);
    w32(w, sc + 0x28, r32(w, sc + 0x24) + s16(w, sc + 0x16) * 0xc);
    w32(w, sc + 0x2c, r32(w, sc + 0x28) + s16(w, sc + 0x14) * 0xc);
    w32(w, sc + 0x30, r32(w, sc + 0x2c) + s16(w, sc + 0x18) * 8);
    w32(w, sc + 0x34, r32(w, sc + 0x30) + 0xc);
    i32 ev = s16(w, sc + 0x10);
    for (i32 i = 0; i < s16(w, sc + 0x1a); ++i) w32(w, r32(w, sc + 0x1c) + i * 0x14, 0);
    for (i32 i = 0; i < s16(w, sc + 0x16); ++i) {
        const u32 t = r32(w, sc + 0x24) + i * 0xc;
        const u32 p = r32(w, sc + 0x20) + ev * 0x10;
        w32(w, t + 4, p);
        w32(w, t + 8, p);
        ev += s16(w, t);
    }
    for (i32 i = 0; i < s16(w, sc + 0x14); ++i) {
        const u32 t = r32(w, sc + 0x28) + i * 0xc;
        const u32 p = r32(w, sc + 0x20) + ev * 0x10;
        w32(w, t + 4, p);
        w32(w, t + 8, p);
        ev += s16(w, t);
    }
    w32(w, r32(w, sc + 0x2c) + 4, r32(w, sc + 0x28));
    if (s16(w, sc + 0x18) == 2)
        w32(w, r32(w, sc + 0x2c) + 0xc, s8(w, r32(w, sc + 0x2c) + 1) * 0xc + r32(w, sc + 0x28));
    if (const u32 r = r32(w, sc + 0x30); r && s16(w, r) > 0) {
        w32(w, r + 4, ev * 0x10 + r32(w, sc + 0x20));
        w32(w, r + 8, r32(w, r + 4));
        ev += s16(w, r);
    }
    if (const u32 b = r32(w, sc + 0x34); b && s16(w, b) > 0) {
        w32(w, b + 4, ev * 0x10 + r32(w, sc + 0x20));
        w32(w, b + 8, r32(w, b + 4));
    }
    return 2;
}

// ---- selection ----
// 0x4620F0 (EAX = n, EDX = record, EBX = list): list entry n.
void listAdd(World& w, i32 n, i32 rec) {
    w.script.listRec[n] = kScriptTable + static_cast<u32>(rec) * 0x30;
    w.script.listViv[n] = kScriptTable + static_cast<u32>(rec) * 0x30 + 0x20;
}

// 0x4621F0 (EAX = mask[4], EDX = load filter): candidate records -> list 0x660724.
u32 selectCandidates(World& w, const u32 mask[4], int loadFilter) {
    const auto& tab = w.data->script.table;
    const i32 count = static_cast<i32>(tab.size());
    i32 n = 0;
    if (loadFilter) { // 0x46215C
        const u32 m2 = mask[2], m3 = mask[3];
        for (i32 i = 0; i < count; ++i) {
            const ScriptRecord& r = tab[static_cast<std::size_t>(i)];
            if (!(m2 & r.c & 0x3f8) || !((m2 & 6) & r.c) || !(m2 & r.c & 0xe000)) continue;
            if (static_cast<i32>(m3) >= 1 && !(r.d & m3)) continue;
            listAdd(w, n++, i);
        }
        w.script.listCount = n;
        return kList660724;
    }
    struct Entry { i32 rec, used, b, c, d, partial; };
    Entry e[0x4b] = {};
    i32 last = 0;
    bool core = false;
    const u32 m0 = mask[0], m1 = mask[1], m2 = mask[2], m3 = mask[3];
    for (i32 i = 0; i < count; ++i) {
        const ScriptRecord& r = tab[static_cast<std::size_t>(i)];
        const bool isCore = r.viv == "CORE"; // 0x489A6D strcmp with "CORE" (0x570008)
        if (m0 & 0x100000) {
            core = true;
            if (isCore) listAdd(w, n++, i);
            continue;
        }
        if (isCore) continue;
        bool added = false;
        if ((m0 & r.a) && n < 0x4b) {
            e[n] = {i, 1, 0, 0, 0, 0};
            last = n++;
            added = true;
        }
        if (n > 0 && added) {
            Entry& x = e[last];
            if (static_cast<i32>(m1) < 1 || (r.b & m1)) x.b = 1;
            if (static_cast<i32>(m2) < 1 || (m2 & r.c) == m2) x.c = 1;
            else if (r.c & 0x3f8 & m2) x.partial = 1;
            if (static_cast<i32>(m3) < 1 || (r.d & m3)) x.d = 1;
        }
    }
    if (core) {
        w.script.listCount = n;
        return kList660724;
    }
    i32 sel = 0, kn = 0;
    i32 klist[0x4b] = {};
    for (i32 j = 0; j < n; ++j) {
        if (e[j].used != 1 || e[j].b != 1) continue;
        if (kn < 0x4b) klist[kn++] = e[j].rec;
        if (e[j].c == 1 && e[j].d == 1) listAdd(w, sel++, e[j].rec);
    }
    if (sel <= 0) {
        if (kn <= 0) {
            sel = 0;
        } else {
            // 0x46246F: the partial pass walks the entries by the k-list position (exe quirk kept).
            for (i32 j = 0; j < kn; ++j)
                if (e[j].partial == 1 && e[j].d == 1) listAdd(w, sel++, klist[j]);
            if (sel <= 0) {
                for (i32 j = 0; j < kn; ++j) listAdd(w, j, klist[j]);
                sel = kn;
            }
        }
    }
    w.script.listCount = sel;
    return kList660724;
}

// 0x4646FC: match context bits 0x663410.
u32 matchContext(World& w) {
    u32 c = 0;
    const i32 gm = w.opt.gameMode;
    switch (gm) {
    case 0: case 1: case 2: case 3: c |= 8; break;
    case 4: c = 0x100; break;
    case 5:
        switch (w.opt.competitionKind) {
        case 0: c = 0x40; break;
        case 1: c = 0x20; break;
        case 2: c = 0x80; break;
        case 3:
            c = 0x200;
            if (w.opt.leagueResult == 0) c = 0x1200;
            else if (w.opt.leagueResult == 1) c = 0x600;
            else if (w.opt.leagueResult == 2) c = 0xa00;
            break;
        default: break;
        }
        break;
    case 6: c = 0x10; break;
    default: break;
    }
    const u32 st = static_cast<u32>(w.opt.competitionStage);
    if (st < 1) c |= 0x8000;
    else if (st == 1) c |= 0x4000;
    else if (st == 8) c |= 0x2000;
    else c |= 0x8000;
    i32 x = w.pitch.entryPos[0][0], z = w.pitch.entryPos[0][2];
    if (x < 0) x = -x;
    if (z < 0) z = -z;
    c |= x < z ? 2 : 4;
    w32(w, kContext, c);
    return c;
}

// 0x46484C (EAX = id): category mask, candidate list, random selection 0x663428.
int selectForId(World& w, i32 id) {
    int ebx = 0;
    if (r32(w, kContext) == 0) matchContext(w);
    w32(w, kMask, 0);
    auto setMask = [&](u32 v) { w32(w, kMask, v); };
    auto orb = [&](u32 off, u8 v) { or8(w, kMask + off, v); };
    const MatchState& m = w.match;
    if (id >= 0x80) {
        switch (id) {
        case 0x80: setMask(0x18000); break;
        case 0x90: setMask(0x44000); break;
        case 0xa0: setMask(0x48000); break;
        case 0xb0: setMask(4); break;
        case 0xc0: setMask(0x800); break;
        case 0xd0: setMask(0x10400); break;
        case 0xe0: setMask(0x20400); break;
        case 0xf0: setMask(0x40400); break;
        case 0x100: setMask(0x1040); break;
        case 0x110: setMask(0x210); break;
        case 0x120: setMask(0x1100); break;
        default: break;
        }
    } else if (id >= 0x30) {
        if (id == 0x30) orb(0, 0x60);
        else if (id == 0x40) w16(w, kMask, u16r(w, kMask) | 0x120);
        else if (id == 0x50 || id == 0x60) {
            orb(0, id == 0x50 ? 0x10 : 8);
            if (m.periodType == 3) orb(0, 0x40);
            else orb(0, m.score[0] == m.score[1] ? 0x80 : 0x40);
        } else if (id == 0x70) setMask(0x14000);
    } else if (id >= 0xf) {
        if (id == 0xf) setMask(0x100000);
        else if (id == 0x10) orb(0, (r32(w, kContext) & 8) ? 1 : 2);
        else if (id == 0x20) {
            orb(1, 0x20);
            const int sc = m.scorer;
            if (sc < 0) {
                orb(2, 2);
            } else {
                const int t = teamOfPid(w, sc);
                const int o = w.teams[static_cast<std::size_t>(t)].index == 0 ? 1 : 0;
                i32 d = m.score[t] - m.score[o];
                if (m.ownGoalPlayer >= 0) d = -d;
                if (d < -2) orb(2, 1);
                if (d <= 3) orb(2, 2);
                else if (d < 6) orb(2, 4);
                else orb(2, (w.rng.next() & 3) ? 4 : 8);
            }
        }
    } else if (id == -3) {
        setMask(0xfffff);
        ebx = 1;
    }
    const u32 mk = r32(w, kMask), cx = r32(w, kContext);
    const u32 mask[4] = {mk & 0xfff0fc3fu, mk & 0xf03c0u, cx & ~0x1c00u, cx & 0x1c00u};
    const u32 list = selectCandidates(w, mask, ebx);
    w32(w, kList, list);
    if (id != -3 && id != 0xf) {
        w16(w, kLastId, static_cast<u32>(id));
        if (list && w.script.listCount != 0) {
            const u32 k = w.rng.next() % static_cast<u32>(w.script.listCount);
            w32(w, kSel, 1);
            w32(w, kSelRec, w.script.listRec[k]);
            w32(w, kSelViv, w.script.listViv[k]);
        }
    }
    return ebx;
}

// ---- 0x462B94 Script_reset ----
void scriptReset(World& w) {
    w16(w, 0x6633ac, 0xffff);
    w16(w, 0x6633ae, 0xffff);
    for (u32 a : {0x6633b0u, 0x6633b2u, 0x6633b4u, 0x6633b6u}) w16(w, a, 0);
    w16(w, 0x6633b8, 0xffff);
    w16(w, kFinished, 0);
    w16(w, kTracks, 0);
    w16(w, kActors, 0);
    w16(w, kLeader, 0);
    w16(w, kBusy, 1);
    w16(w, kMirX, 1);
    w16(w, kMirZ, 1);
    for (u32 a : {kTotal, 0x6633d4u, 0x6633d0u, 0x6633ccu, kRefIdx, kBallIdx, kCamIdx, kSoundIdx, kAnimBase, kFrame, kStepAt,
                  kStepPrev, kMask, kCutScene, kEnd420, kEnd424, kList})
        w32(w, a, 0);
    w16(w, kLastId, 0);
    w16(w, kStepped, 0);
    for (u32 a = kSel; a < kSel + 0x644; ++a) wb(w, a, 0);
    w32(w, kFocus, 0);
    w32(w, kBallActor, 0);
    w32(w, kCamTrack, 0);
    for (u32 a = kActorSlots; a < kActorSlots + 0x108; ++a) wb(w, a, 0);
    for (u32 a = kCam; a < kCam + 0xc0; ++a) wb(w, a, 0);
}

// ---- 0x4628FC Script_pickForCategory (EAX = id): DAT_006648BC, 3 ok / -1 ----
int pickForCategory(World& w, i32 id) {
    const u32 C = kCats + static_cast<u32>(((id & 0xff0) >> 4) - 1) * 0xbc;
    auto slot = [&](i32 k) { return r32(w, C + 8 + static_cast<u32>(k) * 4); };
    if (id & 0xf) {
        w32(w, kCurrent, r32(w, C + 8));
    } else {
        i32 dx; // word index (movsx dx)
        const i32 count = s32(w, C + 4);
        bool pick = true;
        if (id == 0x20) {
            if (count >= 3) { // 0x4629FC weighted pick (flags 0x10000 / 0x20000)
                const u32 edi = r32(w, kMask) & 0xf0000;
                i32 best = 0;
                const u32 ebp = edi == 0x10000 ? 0x20000 : 0x10000;
                if (edi != r32(w, kW8)) {
                    i32 v = 0;
                    if (edi == r32(w, kWC)) v = s16(w, kW4);
                    w32(w, kWC, r32(w, kW8));
                    w32(w, kW8, edi);
                    w32(w, kW4, r32(w, kW0));
                    w32(w, kW0, static_cast<u32>(v));
                }
                const i32 esi = s32(w, kW0);
                u32 r;
                if (esi == 0) r = w.rng.next();
                else r = (w.rng.next() & 1) + static_cast<u32>(esi) + 1;
                i32 d = static_cast<i32>(r % static_cast<u32>(count));
                if (static_cast<i16>(d) == 0) d = 1;
                if (edi) {
                    for (i32 n = 0; static_cast<i16>(n) < count; ++n) {
                        const u32 sc = slot(static_cast<i16>(d));
                        w32(w, kCurrent, sc);
                        if (sc) {
                            const u32 f = r32(w, sc + 4);
                            if (edi & f) {
                                best = d;
                                break;
                            }
                            if (ebp & f) best = d;
                        }
                        d = (static_cast<i16>(d) + 1) % (count - 1);
                    }
                    d = best;
                }
                w32(w, kW0, static_cast<u32>(static_cast<i16>(d)));
                dx = static_cast<i16>(d);
            } else {
                dx = static_cast<i16>(count - 1);
            }
        } else if (count == 1) {
            dx = 0;
        } else {
            const u32 r = w.rng.next() % static_cast<u32>(count - 1);
            u32 v = (static_cast<u32>(s32(w, C)) + 1 + r) % static_cast<u32>(count);
            if (static_cast<u16>(v) == 0) v = 1;
            dx = static_cast<i16>(v);
            w32(w, C, static_cast<u32>(dx));
        }
        if (pick) {
            const u32 sc = slot(dx);
            w32(w, kCurrent, sc);
            if (sc && (id == 0x50 || id == 0x60)) {
                u32 want = 0;
                const bool tie = w.match.periodType != 3 && w.match.score[0] == w.match.score[1];
                const u32 f = r32(w, sc + 4);
                if (!tie) want = (f & 0x80) ? 0x40 : 0;
                else want = (f & 0x80) ? 0 : 0x80;
                if (want) {
                    i32 d = dx;
                    for (i32 n = 0; n < count; ++n) {
                        d = (d + 1) % count;
                        d = static_cast<i16>(d);
                        const u32 c2 = slot(d);
                        if (c2 && (r32(w, c2 + 4) & want)) {
                            w32(w, kCurrent, c2);
                            w32(w, C, static_cast<u32>(d));
                            break;
                        }
                    }
                }
            }
        }
    }
    if (cur(w) == 0) return -1;
    w16(w, kBusy, 0);
    return 3;
}

// 0x462CFC (EAX = group table): team the script's group 0 plays, -1 unknown.
int scriptTeam(World& w, u32 groups) {
    const MatchState& m = w.match;
    const i32 cat = s16(w, kCategory) & 0xff0;
    const bool so = m.periodType == 3 || w.opt.gameMode == 3 || m.phase == 6;
    const int bit18 = static_cast<int>((m.flags278 >> 18) & 1);
    const int kickBit = (m.flags278 >> 18 & 1); // 0x65F27A & 4
    switch (rb(w, groups)) {
    case 1:
        if (so) return bit18;
        if (s32(w, kEnd420)) return cat == 0x100 ? s32(w, kEnd424) : (s32(w, kEnd424) == 0 ? 1 : 0);
        return m.endTeam;
    case 2:
        if (so) return kickBit ? 0 : 1;
        if (s32(w, kEnd420)) return cat != 0x100 ? s32(w, kEnd424) : (s32(w, kEnd424) == 0 ? 1 : 0);
        return m.endTeam == 0 ? 1 : 0;
    case 3:
        if (m.periodType == 3) return bit18;
        return teamAttackingZ(w, w.ball.posI.z);
    case 4:
        if (m.periodType == 3) return kickBit ? 0 : 1;
        return teamAttackingZ(w, w.ball.posI.z) == 0 ? 1 : 0;
    case 5: {
        if (cat == 0x50 || cat == 0x60) return m.score[0] - m.score[1] < 0 ? 1 : 0;
        const i32 gm = w.opt.gameMode;
        if ((gm == 0 || gm == 6 || gm == 2) && m.periodIndex == 0) return m.phaseTeam;
        if (m.periodType == 3 || cat == 0xb0) return m.phaseTeam != 0 ? 0 : 1;
        return 0;
    }
    case 6: {
        if (cat == 0x50 || cat == 0x60) return m.score[0] - m.score[1] < 0 ? 0 : 1;
        const i32 gm = w.opt.gameMode;
        if ((gm == 0 || gm == 6 || gm == 2) && m.periodIndex == 0) return m.phaseTeam != 0 ? 0 : 1;
        if (m.periodType == 3 || cat == 0xb0) return m.phaseTeam;
        return 1;
    }
    case 7: return groups != r32(w, cur(w) + 0x2c) ? 1 : 0;
    case 8: case 10: return m.phaseTeam == 0 ? 1 : 0;
    case 9: case 11: return m.phaseTeam;
    default: return -1;
    }
}

// ---- 0x464CD4 Script_start: 3 started / -1 ----
int scriptStart(World& w) {
    if (pickForCategory(w, s16(w, kRequest)) != 3) {
        w32(w, kCurrent, 0);
        return -1;
    }
    fire(w, 0x2d);
    u32 s = cur(w);
    const u32 names = r32(w, s + 0x1c);
    if (names && s16(w, s + 0x1a) != 0) {
        const i32 base = animRegister(w, names, s16(w, s + 0x1a));
        w32(w, kAnimBase, static_cast<u32>(base));
        if (base == -1) return -1;
    } else {
        w32(w, kAnimBase, 0xffffffffu);
    }
    s = cur(w);
    w16(w, kCategory, u16r(w, s));
    w16(w, kTracks, u16r(w, s + 0x14));
    w32(w, kTotal, static_cast<u32>(s32(w, s + 0xc) >> 16));
    if (const u32 r = r32(w, s + 0x30); r && s16(w, r) > 0) {
        w16(w, kActors, 1);
        w16(w, kTracks, u16r(w, kTracks) + 1);
    }
    int team = scriptTeam(w, r32(w, s + 0x2c));
    if (team == -1) team = 0;
    w16(w, kTeamGroup + team * 2, 0);
    w16(w, kActors, u16r(w, kActors) + static_cast<u32>(w.teams[static_cast<std::size_t>(team)].playerCount));
    if (s16(w, s + 0x18) == 2) {
        const int o = team ^ 1;
        w16(w, kTeamGroup + o * 2, 1);
        w16(w, kActors, u16r(w, kActors) + static_cast<u32>(w.teams[static_cast<std::size_t>(o)].playerCount));
    }
    w16(w, kBallSide, w.ball.posI.z >= 0 ? 1 : 0);
    const i32 cat = s16(w, kCategory) & 0xff0;
    const Pitch& P = w.pitch;
    if (cat == 0x20 || cat == 0x70 || cat == 0x80) {
        if (s16(w, kBallSide) == 0) w16(w, kMirZ, 0xffff);
    } else if (cat == 0x10 || cat == 0x50 || cat == 0x60) { // 0x464F08: tunnel side (entry point)
        const i32 ex = P.entryPos[0][0], ez = P.entryPos[0][2];
        const i32 ax = ex < 0 ? -ex : ex, az = ez < 0 ? -ez : ez;
        if (ax > az) {
            w16(w, kMirZ, 1);
            if (ex > 0) w16(w, kMirX, 0xffff);
        } else {
            if (ex > 0) w16(w, kMirX, 0xffff);
            if (ez < 0) w16(w, kMirZ, 0xffff);
        }
    } else if (cat == 0xd0 || cat == 0xe0 || cat == 0xf0) { // 0x464F69: booking at the foul spot
        const MatchState& m = w.match;
        if (m.foulSpot.x < 0) w16(w, kMirX, 0xffff);
        if (m.offender >= 0 && w.teams[static_cast<std::size_t>(teamOfPid(w, m.offender))].side == 1) w16(w, kMirZ, 0xffff);
        i32 x = m.foulSpot.x, z = m.foulSpot.z;
        if (-P.halfWidth + 0x240 > x) x = -P.halfWidth + 0x240;
        else if (P.halfWidth - 0x240 < x) x = P.halfWidth - 0x240;
        if (-P.halfLength + 0x240 > z) z = -P.halfLength + 0x240;
        else if (P.halfLength - 0x240 < z) z = P.halfLength - 0x240;
        w32(w, kAnchor, static_cast<u32>(x));
        w32(w, kAnchor + 4, static_cast<u32>(m.foulSpot.y));
        w32(w, kAnchor + 8, static_cast<u32>(z));
    } else if (w.teams[static_cast<std::size_t>(team)].side == 0) {
        w16(w, kMirZ, 0xffff);
    }
    // 0x464E3B: focus player 0x663A70.
    const MatchState& m = w.match;
    const BallState& b = w.ball;
    int focus = -1;
    const int kick = (m.flags278 >> 18) & 1;
    auto scorerFocus = [&] { return (m.scorer >= 0 && m.ownGoalPlayer < 0) ? m.scorer : -1; };
    auto shootoutFocus = [&]() -> int {
        const int kt = kick ? 0 : 1;
        if (b.kickerByTeam[kt] >= 0) return b.kickerByTeam[kt];
        if (b.possessor >= 0 && kick != teamOfPid(w, b.possessor)) return b.possessor;
        if (b.prevPossessor >= 0 && kick != teamOfPid(w, b.prevPossessor)) return b.prevPossessor;
        return b.lastToucher;
    };
    if (cat == 0x20 || cat == 0x70 || cat == 0x90) focus = scorerFocus();
    else if (cat == 0x80 || cat == 0xa0) focus = shootoutFocus();
    else if (cat == 0xb0) focus = m.shootoutKicker;
    else if (cat == 0xc0) focus = b.lastToucher >= 0 ? b.lastToucher : b.possessor >= 0 ? b.possessor : b.prevPossessor;
    else if (cat == 0xd0 || cat == 0xe0 || cat == 0xf0) focus = m.offender;
    w32(w, kFocus, ptrOf(focus));
    s = cur(w);
    const u32 r = w.rng.next() % static_cast<u32>(s16(w, s + 0x16));
    const u32 track = r32(w, s + 0x24) + r * 0xc;
    w32(w, kCamTrack, track);
    w32(w, track + 8, r32(w, track + 4));
    return 3;
}

// ---- execution ----
void execSound(World& w, u32 ev) { // 0x463004
    if (u16r(w, ev + 0xc) != 0x13) return;
    const u32 id = r32(w, ev);
    if (id - 1 > 0x1d) return;
    // Callees (jump table 0x462F8C): 0x4A31C0.. crowd/SFX, 0x46D314 / 0x4D9F10 / 0x4D9F38 / 0x4D53CC..0x4D545C
    // speech that only reads sim state: the sink, synchronously (several draw rand2). Id 30 0x4D9D20 writes the
    // foul report state, so the sim runs it.
    w.emit(EventType::ScriptSound, -1, -1, static_cast<i32>(id), 0);
    if (id == 30) Commentary_4D9D20(w); // 0x463122
    else Commentary_audioCall(w, 0x463004, static_cast<int>(id));
}

void execCamera(World& w, u32 ev) { // 0x46312C: queued for the presentation's ScriptCam
    ScriptCamEvent c{};
    for (int k = 0; k < 16; ++k) c.raw[k] = rb(w, ev + k);
    c.anchor[0] = s32(w, kAnchor);
    c.anchor[1] = s32(w, kAnchor + 4);
    c.anchor[2] = s32(w, kAnchor + 8);
    c.mirX = static_cast<i16>(s16(w, kMirX));
    c.mirZ = static_cast<i16>(s16(w, kMirZ));
    c.track = -1;
    const u32 op = u16r(w, ev + 0xc);
    if (op == 0x19 || op == 0x1b) { // 0x4632A8: track a scripted player (shirt order) or the referee
        const i32 si = s16(w, ev);
        if (si == 0) {
            c.track = kReferee;
        } else {
            const int team = s16(w, kTeamGroup) == si - 1 ? 0 : 1;
            u32 slot = kActorSlots + static_cast<u32>(team) * 0x84;
            const i32 n = w.teams[static_cast<std::size_t>(team)].playerCount;
            const u32 want = static_cast<u32>(s32(w, ev) >> 16);
            if (want > static_cast<u32>(n - 1)) {
                c.track = kReferee;
                c.trackFallback = true;
            } else {
                for (i32 i = 0; i < n; ++i, slot += 0xc) {
                    const u32 t = r32(w, slot + 8);
                    if (static_cast<u32>(s32(w, t) >> 16) == want) break; // shortcut: a null track reads 0
                }
                c.track = posPid(r32(w, slot + 4) + 0xd4);
            }
        }
    }
    w.scriptCam.push_back(c);
}

void execActor(World& w, u32 slot, u32 ev) { // 0x4637B0 (EAX = actor slot or 0 = referee, EDX = event)
    const int pid = slot ? pidOf(r32(w, slot + 4)) : kReferee;
    const int tgt = pid >= 0 ? pid : kReferee; // exe: slot without player -> referee objects (0x463B46)
    PlayerState& p = w.players[static_cast<std::size_t>(tgt)];
    const u32 op = u16r(w, ev + 0xc);
    const i32 mirX = s16(w, kMirX), mirZ = s16(w, kMirZ);
    auto animId = [&] {
        const i32 base = s32(w, kAnimBase);
        return static_cast<i32>(u16r(w, ev + 2)) + (base != -1 ? base : 0);
    };
    switch (op) {
    case 1: { // play anim
        u32 deg = u16r(w, ev);
        int mirror = 0;
        if (mirX < 0 || mirZ < 0) {
            if (mirX < 0) deg = 0x168 - deg;
            if (mirZ < 0) deg = static_cast<i32>(deg) <= 0xb4 ? 0xb4 - deg : 0x21c - deg;
            mirror = (mirX < 0 && mirZ < 0) ? 0 : 1;
        }
        const i32 angle = (static_cast<i32>(deg << 10) + 0xb4) / 0x168;
        Anim_playScripted(w, tgt, animId(), rb(w, ev + 4) * 2, angle, rb(w, ev + 5), mirror != 0);
        break;
    }
    case 2: { // turn rate
        const i32 cat = s16(w, kCategory) & 0xff0;
        const i32 f = (cat == 0x10 || cat == 0x60 || cat == 0xb0) ? mirX * mirZ : mirZ;
        const i32 v = s32(w, ev) * f;
        i32 a = ((v < 0 ? -v : v) * 1024 + 0xb4) / 0x168;
        if (v < 0) a = -a;
        p.anim.turnStep = static_cast<i16>(a);
        break;
    }
    case 3: p.anim.rateReq = s32(w, ev); break;
    case 4: case 5: case 6: { // move / warp
        const Vec3 pos{s32(w, kAnchor) + s16(w, ev) * mirX, s32(w, kAnchor + 4) + (s32(w, ev) >> 16),
                       s32(w, kAnchor + 8) + s16(w, ev + 4) * mirZ};
        if (op == 6 || s16(w, ev + 0xa) == 0) Motion_snapTo(w, tgt, pos);
        else Motion_setTarget(w, tgt, pos);
        break;
    }
    case 0x16: p.anim.height = static_cast<i16>(s32(w, ev)); break;
    case 0x17:
        if (pid >= 0 && slot) {
            Ball_takePossession(w, pid, s32(w, ev));
            if (pid == w.ball.possessor) w.ball.dribbler = w.ball.possessor;
        }
        break;
    case 0x18:
        if (pid >= 0 && slot) {
            if (pid == w.ball.dribbler) w.ball.dribbler = -1;
            Ball_releaseFromPossessor(w, pid);
            w32(w, kBallActor, 0);
        }
        break;
    case 0x1d: p.anim.f50 = s32(w, ev) & 1; break;
    default: break;
    }
}

void execBall(World& w, u32 ev) { // 0x463D10
    const i32 op = s32(w, ev + 0xa) >> 16;
    if (op != 4 && op != 0x1f && op != 0x20) return;
    const i32 mirX = s16(w, kMirX), mirZ = s16(w, kMirZ);
    const Vec3 pos{s32(w, kAnchor) + s16(w, ev) * mirX, s32(w, kAnchor + 4) + (s32(w, ev) >> 16),
                   s32(w, kAnchor + 8) + s16(w, ev + 4) * mirZ};
    const i32 n = (s32(w, ev + 8) >> 16) << 2;
    if (op == 4) Ball_placeAt(w, pos, false, 0);
    else if (op == 0x1f) Ball_kickTimed(w, -1, pos, n, 0, 0);
    else Ball_kickGroundPass(w, -1, pos, n, 0);
}

// 0x4656F0: idle the actors (the exe loop never advances its slot pointer: only slot 0 is reset).
void stopActors(World& w) {
    for (int k = 0; k < 22; ++k) {
        const int pid = pidOf(r32(w, kActorSlots + 4));
        if (!r32(w, kActorSlots + 4)) continue;
        if (pid >= 0) {
            Anim_start(w, pid, 0x166, 0, w.players[static_cast<std::size_t>(pid)].facingDesired);
            w.players[static_cast<std::size_t>(pid)].anim.f50 = 1;
        }
        w32(w, kActorSlots, 0);
        w32(w, kActorSlots + 4, 0);
        w32(w, kActorSlots + 8, 0);
    }
    const u32 s = cur(w);
    if (!s || r32(w, s + 0x30) == 0) return;
    Anim_start(w, kReferee, 0x166, 0, w.players[kReferee].facingDesired);
    w.players[kReferee].anim.f50 = 1;
}

void endScript(World& w) {
    w16(w, kBusy, 1);
    w.match.scriptState = 4;
}

// 0x463C44 (EAX = slot or 0): an actor's track ended.
void actorDone(World& w, u32 slot) {
    if (cur(w) == 0 || s16(w, kBusy) != 0) return endScript(w);
    const int pid = slot ? pidOf(r32(w, slot + 4)) : -1;
    if (pid < 0) {
        Anim_start(w, kReferee, 0x166, 0, w.players[kReferee].facingDesired);
        w.players[kReferee].anim.f50 = 1;
    } else {
        Anim_start(w, pid, 0x166, 0, w.players[static_cast<std::size_t>(pid)].facingDesired);
        w.players[static_cast<std::size_t>(pid)].anim.f50 = 1;
        w32(w, slot + 8, 0);
        w32(w, slot + 4, 0);
    }
    w16(w, kFinished, u16r(w, kFinished) + 1);
    const i32 f = s16(w, kFinished);
    if (f == s16(w, kTracks) || f == s16(w, kActors)) endScript(w);
}

// 0x4628BC: next script frame once every actor stepped.
void stepFrame(World& w) {
    const i32 n = s16(w, kStepped);
    if (n != s16(w, kTracks) && n != s16(w, kActors)) return;
    w16(w, kStepped, u16r(w, kFinished));
    w32(w, kFrame, r32(w, kFrame) + 1);
}

// Runs the events of `track` due this frame; cursor = track+8, counter at cnt.
template <class F>
void runTrack(World& w, u32 track, u32 cnt, F exec) {
    u32 ev = r32(w, track + 8);
    for (;;) {
        if (evFrame(w, ev) != s32(w, kFrame) || s16(w, track) <= s32(w, cnt)) return;
        w32(w, cnt, r32(w, cnt) + 1);
        exec(ev);
        if (s16(w, track) > s32(w, cnt)) ev += 0x10;
        w32(w, track + 8, ev);
    }
}

// 0x463F58 (EAX = player ptr): one actor's step.
void runActor(World& w, u32 player) {
    u32 s = cur(w);
    if (s == 0) {
        stopActors(w);
        w16(w, kBusy, 1);
        w.match.scriptState = 4;
        return;
    }
    const int pid = pidOf(player);
    if (pid < 0) return;
    const PlayerState& P = w.players[static_cast<std::size_t>(pid)];
    const i32 k = P.team * kPlayersPerTeam + P.index;
    const u32 slot = kActorSlots + static_cast<u32>(k) * 0xc;
    if (r32(w, slot + 8) == 0) return;
    const i32 leader = s32(w, 0x6633b8) >> 16;
    if (w.match.flags278 & 0x80) { // skip requested: finish at once
        actorDone(w, slot);
        if (k == leader) {
            if (s32(w, kFrame) < s32(w, kTotal)) fire(w, 0x30);
            const u32 r = r32(w, cur(w) + 0x30);
            if (r && s16(w, r) > 0) actorDone(w, 0);
        }
        return;
    }
    if (k == leader) {
        if (s32(w, kTotal) - 2 == s32(w, kFrame)) fire(w, 0x30);
        { // sound events: the first i16 [+0x10] events of the pool
            u32 ev = r32(w, s + 0x20) + r32(w, kSoundIdx) * 0x10;
            for (;;) {
                if (evFrame(w, ev) != s32(w, kFrame) || s16(w, s + 0x10) <= s32(w, kSoundIdx)) break;
                w32(w, kSoundIdx, r32(w, kSoundIdx) + 1);
                execSound(w, ev);
                if (s16(w, s + 0x10) > s32(w, kSoundIdx)) ev += 0x10;
            }
        }
        runTrack(w, r32(w, kCamTrack), kCamIdx, [&](u32 ev) { execCamera(w, ev); });
        s = cur(w);
        if (const u32 r = r32(w, s + 0x30); r && s16(w, r) > 0) {
            runTrack(w, r, kRefIdx, [&](u32 ev) { execActor(w, 0, ev); });
            if (s32(w, kFrame) == s32(w, kTotal)) actorDone(w, 0);
            w16(w, kStepped, u16r(w, kStepped) + 1);
        }
        s = cur(w);
        if (const u32 b = r32(w, s + 0x34); b && s16(w, b) > 0)
            runTrack(w, b, kBallIdx, [&](u32 ev) { execBall(w, ev); });
    }
    if (s16(w, kBusy) != 0) return;
    const u32 t = r32(w, slot + 8);
    if (t == 0) {
        stopActors(w);
        w16(w, kBusy, 1);
        w.match.scriptState = 4;
        return;
    }
    runTrack(w, t, slot, [&](u32 ev) { execActor(w, slot, ev); });
    if (s32(w, kFrame) == s32(w, kTotal)) actorDone(w, slot);
    if (s32(w, kFrame) > s32(w, kTotal)) {
        stopActors(w);
        w16(w, kBusy, 1);
        w.match.scriptState = 4;
        return;
    }
    w16(w, kStepped, u16r(w, kStepped) + 1);
    stepFrame(w);
}

// 0x452A40 (EAX = team): Anim_updateScripted for every player of the team.
void teamUpdateScripted(World& w, int t) {
    const TeamState& T = w.teams[static_cast<std::size_t>(t)];
    for (int i = 0; i < T.playerCount; ++i) {
        w.pl.current = T.players[i];
        Anim_updateScripted(w, T.players[i]);
    }
}

// 0x46546C (EAX = focus, EDX = player): role of the player in its group (focus becomes role 1).
int roleOf(const World& w, int focus, int player) {
    const int a = w.players[static_cast<std::size_t>(focus)].index, b = w.players[static_cast<std::size_t>(player)].index;
    if (a == 0) {
        if (b == 0) return 1;
        return b == 1 ? 0 : b;
    }
    if (player == focus) return 1;
    return b == 1 ? a : b;
}

} // namespace

// ---------------------------------------------------------------------------------------------

const ScriptFile* ScriptData::find(std::string_view name) const {
    for (const ScriptFile& f : files) {
        if (f.name.size() != name.size()) continue;
        bool eq = true;
        for (std::size_t i = 0; i < name.size() && eq; ++i)
            eq = std::tolower(static_cast<unsigned char>(f.name[i])) == std::tolower(static_cast<unsigned char>(name[i]));
        if (eq) return &f;
    }
    return nullptr;
}

bool loadScriptData(MatchData& d, const std::filesystem::path& gameDir) {
    const auto p = findCaseInsensitive(gameDir, "DATA/CMN/AI/AISCRIPT.VIV");
    if (p.empty()) return false;
    const auto bytes = readFile(p);
    const auto big = formats::BigArchive::parse(bytes);
    ScriptData sd;
    for (const auto& e : big.entries) {
        const auto pl = formats::BigArchive::payload(bytes, e);
        ScriptFile f;
        f.name = e.name;
        for (char& c : f.name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        f.bytes.assign(pl.begin(), pl.end());
        sd.files.push_back(std::move(f));
    }
    const ScriptFile* t = sd.find("sctable.sti");
    if (!t || t->bytes.size() < 4) return false;
    const auto& b = t->bytes;
    auto u32at = [&](std::size_t o) { return static_cast<u32>(b[o] | b[o + 1] << 8 | b[o + 2] << 16 | static_cast<u32>(b[o + 3]) << 24); };
    const u32 n = u32at(0);
    if (b.size() < 4 + static_cast<std::size_t>(n) * 0x30) return false;
    for (u32 i = 0; i < n; ++i) { // Script_copyTable 0x462114
        const std::size_t o = 4 + i * 0x30;
        ScriptRecord r;
        r.sci.assign(reinterpret_cast<const char*>(&b[o]), strnlen(reinterpret_cast<const char*>(&b[o]), 16));
        r.a = u32at(o + 0x10);
        r.b = u32at(o + 0x14);
        r.c = u32at(o + 0x18);
        r.d = u32at(o + 0x1c);
        r.viv.assign(reinterpret_cast<const char*>(&b[o + 0x20]), strnlen(reinterpret_cast<const char*>(&b[o + 0x20]), 16));
        sd.table.push_back(std::move(r));
    }
    d.script = std::move(sd);
    return true;
}

void Script_initEngine(World& w) { // 0x464344
    for (u32 a = 0x6633ac; a < 0x6633ac + 0x1510; ++a) wb(w, a, 0);
    w.match.scriptState = 1;
    scriptReset(w);
    for (int k = 0; k < 0x12; ++k) w32(w, kCats + 4 + static_cast<u32>(k) * 0xbc, 1);
    w32(w, kW8, 0x20000);
    w32(w, kWC, 0x10000);
    w32(w, kW0, 0);
    w32(w, kW4, 0);
}

void Script_loadAll(World& w) { // 0x40A240
    if (w.opt.gameMode == 1 || !w.data) return;
    selectForId(w, -3); // 0x464C78(EDX = -3)
    w.script.loadedCount = 0;
    const auto& tab = w.data->script.table;
    for (i32 i = 0; i < w.script.listCount; ++i) {
        const ScriptFile* f = w.data->script.find(tab[(w.script.listRec[i] - kScriptTable) / 0x30].sci);
        if (!f) continue; // 0x461F90 failed
        while (w.scriptArena.size() & 3) w.scriptArena.push_back(0);
        const u32 at = kScriptArena + static_cast<u32>(w.scriptArena.size());
        w.scriptArena.insert(w.scriptArena.end(), f->bytes.begin(), f->bytes.end());
        if (scriptRegister(w, -1, at) == 2) ++w.script.loadedCount;
    }
}

namespace {

// 0x4655C4: end-of-match script (0x100 win / 0x120 loss) for the human side; 0x663424 = team shown.
int endOfMatchWin(World& w) {
    const MatchState& m = w.match;
    const i32 h0 = w.teams[0].humans, h1 = w.teams[1].humans;
    if (w.opt.presentationMode != 0) {
        w32(w, kEnd424, 0);
        return w.opt.presentationResult != 0 ? 1 : 0;
    }
    if (w.opt.competitionStage == 8) {
        const int r = Script_decideMatch(w);
        if (h0 > 0 && r == 0) {
            w32(w, kEnd424, 0);
            return 1;
        }
        if (h1 > 0 && r == 1) {
            w32(w, kEnd424, 1);
            return 1;
        }
        w32(w, kEnd424, h0 > 0 ? 0 : 1);
        return 0;
    }
    if (h0 > 0 && m.endTeam == 0) {
        w32(w, kEnd424, 0);
        return 1;
    }
    if (h1 > 0 && m.endTeam == 1) {
        w32(w, kEnd424, 1);
        return 1;
    }
    w32(w, kEnd424, h0 > 0 ? 0 : 1);
    return 0;
}

} // namespace

int Script_decideMatch(const World& w) { // 0x46FD94
    const MatchState& m = w.match;
    if (w.opt.tieBreak == 4) {
        int a = m.score[0] + w.opt.firstLegGoals[0], b = m.score[1] + w.opt.firstLegGoals[1];
        if (a == b) {
            a = w.opt.firstLegGoals[0];
            b = m.score[1];
        }
        return Match_decideByTargets(a, b, w);
    }
    return Match_decideByTargets(m.score[0], m.score[1], w);
}

int CutScene_playForEvent(World& w, int id) { // 0x4643F0
    i32 edx = -1;
    w32(w, kCurrent, 0);
    scriptReset(w);
    MatchState& m = w.match;
    m.cutScene = 1;
    w16(w, kBusy, 1);
    const bool cinemas = (w.opt.rules & 0x40) != 0;
    if ((cinemas || id == 0xd || id == 0xa || id == 0x15) && w.teams[0].playerCount > 5 && w.teams[1].playerCount > 5 &&
        static_cast<u32>(id - 6) <= 0xf) {
        switch (id) {
        case 6: edx = (m.flags278 & 0x20000) ? 0x70 : 0x80; break;
        case 0xa:
            if (m.card == 0) edx = 0xd0;
            else if (m.card == 1) edx = 0xe0;
            else if (m.card == 2) edx = 0xf0;
            break;
        case 0xc: { // 0x4644F3
            const i32 pi = m.periodIndex;
            if (pi == 0) {
                edx = m.periodType == 3 ? 0xb0 : 0x10;
                m.cutScene = 1;
            } else if (pi == 1) {
                edx = 0x60;
                m.cutScene = (m.periodType == 0 || m.periodType == 1) ? 1 : 0;
            } else if (pi == 4 && m.periodType == 3 && s32(w, kPeriodSeen) == 1) {
                edx = 0xb0;
                m.cutScene = 1;
            } else {
                edx = 0x60;
                m.cutScene = 0;
            }
            w32(w, kPeriodSeen, static_cast<u32>(pi));
            break;
        }
        case 0xd: edx = 0x20; break;
        case 0xe:
            if (m.periodIndex == 0) edx = m.periodType == 0 ? 0x50 : m.periodType == 3 ? 0xb0 : 0x110;
            else edx = m.periods[m.periodIndex + 1].type == 3 ? 0xb0 : 0x110;
            break;
        case 0xf: edx = 0x50; break;
        case 0x10: case 0x11:
            if (m.periodType == 3 || w.opt.gameMode == 3 || m.phase == 6) edx = (m.flags278 & 0x20000) ? 0x90 : 0xa0;
            else edx = w.teams[static_cast<std::size_t>(m.endTeam)].humans > 0 ? 0x30 : 0x40;
            break;
        case 0x14: edx = 0xc0; break;
        case 0x15:
            w32(w, kEnd420, 1);
            edx = endOfMatchWin(w) ? 0x100 : 0x120;
            break;
        default: break;
        }
    }
    if (edx != -1 && m.cutScene == 1) { // 0x464466
        selectForId(w, edx);
        w16(w, kRequest, static_cast<u32>(edx));
        m.scriptState = 2;
        fire(w, 0x2f);
        return edx;
    }
    fire(w, 0x2d); // 0x4644BE
    fire(w, 0x30);
    w16(w, kBusy, 1);
    m.scriptState = 4;
    return edx;
}

void Script_tick(World& w) { // 0x463DD4
    MatchState& m = w.match;
    if (m.scriptState & 8) w32(w, kClock, r32(w, kClock) + static_cast<u32>(fdiv16(w.time.simFrames << 16, 0x3c0000)));
    const i32 st = m.scriptState;
    if (st & 2) {
        if (SeqTrigger_busy(w, 0x2f)) return;
        if (m.status & 0x18) Commentary_audioCall(w, 0x504348); // 0x463EDA: flush deferred speech once the period is over
        if (scriptStart(w) == 3) {
            Ball_releaseFromPossessor(w, w.ball.possessor);
            m.scriptState = 8;
            w32(w, kStepAt, 0x40000);
            w32(w, kStepPrev, 0);
        } else {
            m.scriptState = 4;
            fire(w, 0x30);
        }
        return;
    }
    if (!(st & 4)) return;
    if (!(w.opt.rules & 0x40) && (m.status & 0x18)) Commentary_audioCall(w, 0x504348); // 0x463E16
    if (const u32 s = cur(w); s && r32(w, s + 0x1c) && s16(w, s + 0x1a) > 0) animUnregister(w, s32(w, kAnimBase));
    if (const int a = pidOf(r32(w, kBallActor)); r32(w, kBallActor)) {
        if (a == w.ball.dribbler) w.ball.dribbler = -1;
        Ball_releaseFromPossessor(w, a);
        w32(w, kBallActor, 0);
    }
    m.scriptState = 1;
    fire(w, 0x2e);
    if (s32(w, kEnd420)) w32(w, kEnd420, 0);
}

void Script_runActors(World& w, std::int32_t simDt) { // 0x462824
    u32 at = r32(w, kStepAt), prev = r32(w, kStepPrev);
    i32 dt = simDt;
    for (;;) {
        prev += static_cast<u32>(dt);
        if (at > prev) {
            Players_animate(w, dt);
            break;
        }
        dt += static_cast<i32>(at - prev);
        Players_animate(w, dt);
        w.pl.current = -1;
        Anim_updateScripted(w, kReferee);
        teamUpdateScripted(w, 0);
        teamUpdateScripted(w, 1);
        for (u32 k = 0; k < 22; ++k) runActor(w, r32(w, kActorSlots + 4 + k * 0xc));
        dt = static_cast<i32>(prev - at);
        prev = at;
        at += 0x40000;
        if (dt <= 0) break;
    }
    w32(w, kStepAt, at);
    w32(w, kStepPrev, prev);
}

int CutScene_isReady(World& w) { // 0x46520C
    const MatchState& m = w.match;
    if (m.scriptState & 2) return 0;
    const u32 s = cur(w);
    const u32 r = s ? r32(w, s + 0x30) : 0;
    if (!r || s16(w, r) <= 0 || (m.scriptState & 4)) return -1;
    w32(w, kRefIdx, 0);
    w32(w, r + 8, r32(w, r + 4));
    Anim_playScripted(w, kReferee, 0x166, 0, 0, w.players[kReferee].facingDesired, false);
    w.players[kReferee].anim.rateReq = 0x10000;
    w.players[kReferee].anim.turnStep = 0;
    return 1;
}

int CutScene_playerReady(World& w, int pid) { // 0x465294
    const MatchState& m = w.match;
    if (m.scriptState & 2) return 0;
    const u32 s = cur(w);
    if (!s || (m.scriptState & 4) || pid < 0) return -1;
    PlayerState& p = w.players[static_cast<std::size_t>(pid)];
    const i32 k = p.team * kPlayersPerTeam + p.index;
    const i32 grp = s16(w, kTeamGroup + static_cast<u32>(p.team) * 2);
    const u32 slot = kActorSlots + static_cast<u32>(k) * 0xc;
    if (grp == -1) return -1;
    i32 role = static_cast<i16>(p.index);
    const int focus = pidOf(r32(w, kFocus));
    if (focus >= 0) {
        if (teamOfPid(w, focus) == p.team) role = roleOf(w, focus, pid);
        else goto byCategory;
    } else {
    byCategory:
        const i32 c = s16(w, kCategory);
        if ((c == 0xd0 || c == 0xf0 || c == 0xe0) && m.victim >= 0 && teamOfPid(w, m.victim) == p.team)
            role = roleOf(w, m.victim, pid);
    }
    const u32 g = r32(w, s + 0x2c) + static_cast<u32>(grp) * 8;
    if (static_cast<i16>(role) >= s8(w, g + 1)) {
        w32(w, slot + 8, 0);
        return -1;
    }
    w32(w, slot + 8, r32(w, g + 4) + static_cast<u32>(static_cast<i16>(role)) * 0xc);
    const u32 t = r32(w, slot + 8);
    w32(w, slot + 4, playerPtr(pid));
    w32(w, t + 8, r32(w, t + 4));
    w32(w, slot, 0);
    // EBX angle 0, ECX start 0, stack: blend = facingDesired (player+0x134; exe argument order kept), mirror 0.
    Anim_playScripted(w, pid, 0x166, 0, 0, p.facingDesired, false);
    p.anim.turnStep = 0;
    p.anim.rateReq = 0x10000;
    if (s16(w, kLeaderSet) == 0) {
        w16(w, kLeader, static_cast<u32>(k));
        w16(w, kLeaderSet, 1);
    }
    return 1;
}

int CutScene_pickEndScript(World& w) { // 0x46549C
    const MatchState& m = w.match;
    const i32 st = w.opt.competitionStage;
    int dec = 2;
    if (st == 8) dec = Script_decideMatch(w);
    const i32 h0 = w.teams[0].humans, h1 = w.teams[1].humans;
    if (h0 <= 0 && h1 <= 0) return 0;
    if (w.opt.gameMode != 4 && !(w.opt.gameMode == 5 && (w.opt.competitionKind == 1 || w.opt.competitionKind == 3))) return 0;
    if (w.opt.tieBreak == 0) return 0;
    if (st == 8) {
        if (h0 > 0 && (m.endTeam == 0 || dec == 0)) return 1;
        if (h1 > 0 && (m.endTeam == 1 || dec == 1)) return 1;
    }
    if (static_cast<u32>(st) < 6) return 0;
    if (!(h0 > 0 && m.endTeam != 0)) { // 0x465596
        if (h1 <= 0 || m.endTeam == 1) return 0;
    }
    if (h0 > 0 && h1 <= 0) return 1; // 0x46553D
    if (h0 <= 0) return h1 > 0 ? 1 : 0;
    return 0;
}

bool Script_animEntry(const World& w, int animId, std::int32_t& clip, std::uint32_t& flags) {
    const i32 e = animId - 0x1c4;
    const i32 k = e >> 7;
    if (e < 0 || k >= 99 || !w.script.animSlots[k]) return false;
    const u32 ent = w.script.animSlots[k] + static_cast<u32>(e & 0x7f) * 0x14;
    clip = s32(w, ent);
    flags = r32(w, ent + 4) & 0x8000;
    return true;
}

std::uint32_t Script_introSlot(const World& w) { return r32(w, kCats); }
void Script_setIntroSlot(World& w, std::uint32_t slot) { w32(w, kCats, slot); }
std::uint32_t Script_current(const World& w) { return cur(w); }
std::string Script_currentName(const World& w) {
    const u32 s = cur(w);
    if (!s || !w.data) return {};
    // Script_register leaves header bytes +0..+0x1B untouched: match them against the shipped files.
    for (const ScriptFile& f : w.data->script.files) {
        if (f.bytes.size() < 0x1c || s - kScriptArena + f.bytes.size() > w.scriptArena.size()) continue;
        if (std::memcmp(&w.scriptArena[s - kScriptArena], f.bytes.data(), 0x1c) == 0) return f.name;
    }
    return {};
}
std::int32_t Script_clock(const World& w) { return s32(w, kClock); }
int CutScene_active663420(const World& w) { return s32(w, kEnd420); }
std::uint32_t Script_hash(const World& w) {
    u32 h = 2166136261u;
    for (u8 c : w.script.mem) h = (h ^ c) * 16777619u;
    for (u8 c : w.scriptArena) h = (h ^ c) * 16777619u;
    return h;
}

int SeqTrigger_busy(World& w, int id) { // 0x474A44
    if (id < 0 || id >= 0x31) return 0;
    SeqTriggerState& t = w.triggers;
    if (!t.pending[id]) return 0;
    const i32 elapsed = w.time.stampFrames - t.stamp[id];
    u32 fn[2] = {};
    const int n = handlerCount(id, fn);
    int busy = 0;
    for (int k = 0; k < n; ++k) {
        if (!t.active[id][k]) continue;
        const int r = tickedHandler(w, fn[k], id, elapsed);
        busy |= r;
        t.active[id][k] = r;
    }
    if (busy) return 1;
    t.active[id][0] = t.active[id][1] = 1;
    t.pending[id] = 0;
    return 0;
}

void SeqTrigger_fire(World& w, int id) { // 0x474D40 (immediate handlers 0x474A00 are presentation)
    if (id >= 0 && id < 0x31) {
        w.triggers.stamp[id] = w.time.stampFrames;
        w.triggers.pending[id] = 1;
    }
    if (id != 0x1f) w.emit(EventType::Trigger, -1, -1, id); // 0x1F fires every Sim_frame (0x455331): hook only
    if (w.triggerHook) w.triggerHook(w.triggerUser, w, id); // 0x474D64: immediate handlers (presentation)
}

} // namespace f99::sim
