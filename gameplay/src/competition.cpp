// Competition engine: exact port of the exe's competition object (docs/GAME_MODES.md, competition.hpp).
//
// Conventions: every function mirrors one exe function (address in its comment) and works on the exe's
// memory image through 32-bit virtual addresses: the object at Competition::kObjectBase, the persistent
// block and engine globals at their exe addresses (0x63305C..0x65A2D0), the custom builder script at
// 0x673888, read-only exe data at its original address (competition_exe.inc) and temporary buffers in a
// scratch region. Integer widths follow the exe (16-bit counters and fields stay 16-bit).
#include "f99/gameplay/competition.hpp"

#include "f99/gameplay/game.hpp"
#include "f99/gameplay/match_setup.hpp"
#include "f99/gameplay/tactics.hpp"
#include "f99/gameplay/team_management.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace f99::gameplay {

namespace {
#include "competition_exe.inc"

using A = std::uint32_t;
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using s8 = std::int8_t;
using s16 = std::int16_t;

constexpr A kObj = Competition::kObjectBase;
constexpr A kPB = Competition::kPersistBase;
constexpr A kScratch = 0x20000000, kScratchSize = 0x40000;
constexpr A kTeamListCount = 0x65A176, kTeamList = 0x65A178; // 0x450FD0 team list (u16 count + ids)
constexpr A kExeScriptLeague0 = 0x59597C;
} // namespace

// 0x44F3E8 (state dwords hold 16-bit values; carry chain quirk at 0x44F4C3 kept).
std::uint16_t CompetitionRng::next() {
    std::uint32_t a = std::uint32_t(s[5]) + s[4];
    std::uint32_t c = (a >> 16) + s[3];
    a &= 0xFFFF, s[4] = std::uint16_t(a), a += c;
    c = (a >> 16) + s[2];
    a &= 0xFFFF, s[3] = std::uint16_t(a), a += c;
    c = (a >> 16) + s[1];
    a &= 0xFFFF, s[2] = std::uint16_t(a), a += c;
    c = (a >> 16) + s[0];
    a &= 0xFFFF, s[1] = std::uint16_t(a);
    a = (a + c) & 0xFFFF;
    s[0] = std::uint16_t(a);
    if (++s[5]) return std::uint16_t(a);
    if (++s[4]) return std::uint16_t(a);
    if (++s[3]) return std::uint16_t(a);
    if (++s[2] == 0) return std::uint16_t(a); // sic: 0x44F4C3 je
    if (++s[1]) return std::uint16_t(a);
    ++s[0];
    return std::uint16_t(a + 1);
}

CompetitionSetup CompetitionSetup::make(std::uint8_t type, std::span<const std::uint16_t> human, const std::array<std::uint32_t, 6>& seed) {
    if (human.size() > 32) throw std::invalid_argument("competition setup: at most 32 human teams");
    CompetitionSetup s;
    s.raw[1] = type;
    s.raw[2] = std::uint8_t(human.size());
    for (std::size_t i = 0; i < human.size(); ++i) s.raw[4 + 2 * i] = std::uint8_t(human[i]), s.raw[5 + 2 * i] = std::uint8_t(human[i] >> 8);
    for (std::size_t i = 0; i < 6; ++i)
        for (int b = 0; b < 4; ++b) s.raw[0x44 + 4 * i + std::size_t(b)] = std::uint8_t(seed[i] >> (8 * b));
    return s;
}

Competition::Competition()
    : object(kObjectSize), globals(kGlobalsEnd - kGlobalsBase), script(kScriptSize) {}

struct CompetitionEngine {
    Competition& c;
    const Game& g;
    std::vector<u8> scratch = std::vector<u8>(kScratchSize);
    A sp = kScratch;
    std::vector<u16> list; // DB result list 0x5875FC (+0x10 count, +0x28 data)

    CompetitionEngine(Competition& c, const Game& g) : c(c), g(g) {}

    // ---- memory -------------------------------------------------------------------------------------
    const u8* at(A a, u32 n) const {
        if (a >= kObj && a + n <= kObj + Competition::kObjectSize) return c.object.data() + (a - kObj);
        if (a >= Competition::kGlobalsBase && a + n <= Competition::kGlobalsEnd) return c.globals.data() + (a - Competition::kGlobalsBase);
        if (a >= Competition::kScriptBase && a + n <= Competition::kScriptBase + Competition::kScriptSize) return c.script.data() + (a - Competition::kScriptBase);
        if (a >= kScratch && a + n <= kScratch + kScratchSize) return scratch.data() + (a - kScratch);
        for (const auto& r : kExeRanges)
            if (a >= r.va && a + n <= r.va + r.size) return r.bytes + (a - r.va);
        throw std::logic_error("competition engine: unmapped read at " + std::to_string(a));
    }
    u8* wat(A a, u32 n) {
        if (a >= kObj && a + n <= kObj + Competition::kObjectSize) return c.object.data() + (a - kObj);
        if (a >= Competition::kGlobalsBase && a + n <= Competition::kGlobalsEnd) return c.globals.data() + (a - Competition::kGlobalsBase);
        if (a >= Competition::kScriptBase && a + n <= Competition::kScriptBase + Competition::kScriptSize) return c.script.data() + (a - Competition::kScriptBase);
        if (a >= kScratch && a + n <= kScratch + kScratchSize) return scratch.data() + (a - kScratch);
        throw std::logic_error("competition engine: unmapped write");
    }
    u8 b(A a) const { return *at(a, 1); }
    u16 h(A a) const { const u8* p = at(a, 2); return u16(p[0] | p[1] << 8); }
    u32 d(A a) const { const u8* p = at(a, 4); return u32(p[0]) | u32(p[1]) << 8 | u32(p[2]) << 16 | u32(p[3]) << 24; }
    void sb(A a, u32 v) { *wat(a, 1) = u8(v); }
    void sh(A a, u32 v) { u8* p = wat(a, 2); p[0] = u8(v), p[1] = u8(v >> 8); }
    void sd(A a, u32 v) { u8* p = wat(a, 4); p[0] = u8(v), p[1] = u8(v >> 8), p[2] = u8(v >> 16), p[3] = u8(v >> 24); }
    void zero(A a, u32 n) { std::memset(wat(a, n), 0, n); }        // 0x44BEC4
    void copy(A dst, A src, u32 n) { std::memmove(wat(dst, n), at(src, n), n); } // 0x44EA50
    A alloc(u32 n) {                                                  // reservememadr / stack locals
        A a = sp;
        sp += (n + 15) & ~15u;
        if (sp > kScratch + kScratchSize) throw std::logic_error("competition engine: scratch exhausted");
        return a;
    }
    struct Frame {
        CompetitionEngine& e;
        A saved;
        explicit Frame(CompetitionEngine& e) : e(e), saved(e.sp) {}
        ~Frame() { e.sp = saved; }
    };

    // object fields
    static A stage(A obj, u16 i) { return obj + 4 + u32(i) * 0x11370; }
    A stageOf(A obj, u16 i) { A s = stage(obj, i); sd(s, obj); return s; } // 0x4C6090 (writes back-pointer)
    static A phase(A st, u32 p) { return st + 0xBF4 + p * 0x2D0; }       // 0x4AAD44
    A objOf(A st) const { return d(st); }

    // ---- RNG 0x44F3E8 on object +0x11474.. ----------------------------------------------------------
    u32 rng(A obj) {
        CompetitionRng r;
        for (int i = 0; i < 6; ++i) r.s[std::size_t(i)] = u16(d(obj + 0x11474 + 4 * u32(i)));
        u32 v = r.next();
        for (int i = 0; i < 6; ++i) sd(obj + 0x11474 + 4 * u32(i), r.s[std::size_t(i)]);
        return v;
    }

    // ---- database queries ---------------------------------------------------------------------------
    // 0x4AD05C / 0x4ACFE4: team ids of a league (recursing into sub-leagues when w0 bit 24 is set).
    void leagueTeams(u16 id) {
        for (const auto& l : g.data.db.leagues) {
            if (l.id != id) continue;
            if (l.flag24) {
                for (auto sub : l.teamIds) leagueTeamsInto(sub);
            } else {
                for (auto t : l.teamIds) list.push_back(t);
            }
            return;
        }
    }
    void leagueTeamsInto(u16 id) { leagueTeams(id); }
    u32 queryLeague(u16 id) { list.clear(); leagueTeams(id); return u32(list.size()); }
    // 0x4A9358 (team manager, type 1): custom name or FCDB full name (STR0 entry +0x11).
    const std::string& teamSortName(u16 id) const {
        static const std::string empty;
        auto i = g.data.teamIndex(id);
        return i == std::size_t(-1) ? empty : g.data.teamName(i);
    }
    // strcmp 0x460B20 with the first character folded by 0x5876A4 (0x4A9588 maps both operands).
    int nameCompare(u16 x, u16 y) const {
        const std::string& a = teamSortName(x);
        const std::string& bb = teamSortName(y);
        auto ch = [&](const std::string& s, std::size_t i) -> u8 {
            u8 v = i < s.size() ? u8(s[i]) : 0;
            return i == 0 ? b(0x5876A4 + v) : v;
        };
        for (std::size_t i = 0;; ++i) {
            u8 p = ch(a, i), q = ch(bb, i);
            if (p != q) return p < q ? -1 : 1;
            if (p == 0) return 0;
        }
    }
    // 0x4A9588: quicksort of the result list by name (pivot = middle element).
    void sortList(int lo, int hi) {
        if (lo >= hi) return;
        int i = lo, j = hi;
        u16 pivot = list[std::size_t((lo + hi) >> 1)];
        if (j >= lo) {
            do {
                while (nameCompare(list[std::size_t(i)], pivot) < 0 && i < hi) ++i;
                while (nameCompare(list[std::size_t(j)], pivot) > 0 && j > lo) --j;
                if (j >= i) std::swap(list[std::size_t(i)], list[std::size_t(j)]), --j, ++i;
            } while (j >= i);
        }
        if (j > lo) sortList(lo, j);
        if (i < hi) sortList(i, hi);
    }
    void sortListByName() { sortList(0, int(list.size()) - 1); } // 0x4A8FD4(0x5875FC, 0)

    // ---- small helpers --------------------------------------------------------------------------------
    static bool cupLike(u8 type) { return type >= 4 && type <= 0x15; } // 0x4AAC74
    bool cupLikeObj(A obj) const { return cupLike(b(obj + 0x11444)); }
    // 0x4C8200: add a human team to the stage.
    void addHuman(A st, u16 team) {
        u8 n = b(st + 8);
        sh(st + 0x10 + u32(n) * 2, team);
        sb(st + 8, n + 1);
    }
    // 0x4CA620: set the human-match bit on a record and on its linked record (+0xD).
    void setUserBit(A rec, u8 v) {
        sb(rec + 8, (b(rec + 8) & 0xFE) | (v & 1));
        A link = d(rec + 0xD);
        if (link) sb(link + 8, (b(link + 8) & 0xFE) | (v & 1));
    }
    // 0x4C8274: flag every record of `team`.
    void flagTeamMatches(A st, u16 team) {
        A rec = st + 0x68D4;
        for (u32 i = 0; i < 0x7C1; ++i, rec += 0x14)
            if (h(rec) == team || h(rec + 2) == team) setUserBit(rec, 1);
    }
    // 0x4C8244 / 0x4C8218
    void flagHumanMatches(A st) {
        u8 n = b(st + 8);
        for (int i = 0; i <= int(n) - 1; ++i) flagTeamMatches(st, h(st + 0x10 + u32(i) * 2));
    }
    void flagAllHumanMatches(A obj) {
        for (u16 i = 0; i < h(obj + 0x11446); ++i) flagHumanMatches(stageOf(obj, i));
    }
    // 0x4C854C: is `team` human in this stage
    bool isHuman(A st, u16 team) const {
        for (int i = 0; i <= int(b(st + 8)) - 1; ++i)
            if (h(st + 0x10 + u32(i) * 2) == team) return true;
        return false;
    }
    bool isHumanObj(A obj, u16 team) { return isHuman(stageOf(obj, 0), team); } // 0x4AAF6C
    // 0x4AAF0C: final table of a cup stage by its format code +0x350 (0x3A..0x3E).
    A finalTable(A obj, u16 s) {
        A st = stageOf(obj, s);
        switch (b(st + 0x350)) {
        case 0x3A: return st + 0xBF4;
        case 0x3B: return st + 0x1194;
        case 0x3C: return st + 0x1CD4;
        case 0x3D: return st + 0x3354;
        case 0x3E: return st + 0x6054;
        default: return 0; // ECX of the caller
        }
    }
    // 0x4AAE38 (row 0, +0x62) / 0x4AAE98 (row 1, +0x74): champion / runner-up team after sorting the final table
    // (stage kind +0x34E: 2 cup final table, 4 phase 0). Other kinds use the caller's EBX as the table (undefined
    // in the exe); here no team (0).
    u16 finalTeam(A obj, u16 s, u32 row) {
        A st = stageOf(obj, s);
        const u8 k = b(st + 0x34E);
        A t = k == 2 ? finalTable(obj, s) : k == 4 ? st + 0xBF4 : 0;
        if (t == 0) return 0;
        sortPhase(st, t);
        return h(t + 0x62 + row * 0x12);
    }
    // 0x44F504: record sort key (year, month, day, weekday... then 0x1F - phase code).
    u32 dateKey(A r) const {
        return u32(b(r + 9) & 3) * 0x40000000u + u32(h(r + 4) >> 12) * 0x4000000u + u32((b(r + 9) & 0x7F) >> 2) * 0x200000u +
               u32(b(r + 10) & 0x1F) * 0x10000u + u32(b(r + 8) >> 2) * 0x800u + (0x1Fu - u32(b(r + 0xB) & 0x3F)) * 0x40u;
    }
    u32 recIndex(A r) const { return h(r + 4) & 0xFFF; } // 0x44F578
    // 0x4C9EFC: weekday of a date.
    u32 weekday(u32 month, u8 day, u8 year) const { return (u32(year) + u32(u8(day - 1)) + u32(b(0x58AD14 + (month & 0xFF)))) % 7; }
    // 0x4C9F30: table row of a team in a phase (0 when absent).
    A row(A ph, u16 team) const {
        for (int i = 0; i <= int(b(ph)) - 1; ++i)
            if (h(ph + u32(i) * 0x12 + 0x62) == team) return ph + u32(i) * 0x12 + 0x62;
        return 0;
    }
    // 0x4C70D8: team at table position (code 0x0E = first .. 0x15 = eighth).
    u16 rankTeam(A ph, u8 code) const {
        if (code < 0xE || code > 0x15) throw std::logic_error("competition engine: rank code out of range");
        return h(ph + 0x62 + u32(code - 0xE) * 0x12);
    }

    // ---- structure scripts (0x4C85A0, handlers 0x58AC34) -------------------------------------------
    void runScript(A st, A pc) {
        A ctx = st + 0x68C4;
        sd(ctx, pc);
        for (;;) {
            A p = d(ctx);
            u32 op = d(p);
            sd(ctx + 4, op);
            sd(ctx, p + 4);
            if (op == 0x29 || op == 0x28) return;
            scriptOp(st, op);
        }
    }
    u32 arg(A st) { A ctx = st + 0x68C4; A p = d(ctx); u32 v = d(p); sd(ctx, p + 4); return v; }
    A curPhase(A st) const { return phase(st, h(st + 0x68C4 + 0xC)); }
    void scriptOp(A st, u32 op) {
        A ctx = st + 0x68C4;
        switch (op) {
        case 0: { // 0x4C8600: select target
            u32 t = arg(st);
            if (t >= 0x42 && t <= 0x56) sh(ctx + 8, 0), sh(ctx + 0xA, t - 0x42);
            else if (t >= 0x57 && t <= 0x7E) sh(ctx + 8, 1), sh(ctx + 0xC, t - 0x57);
            else if (t == 0xD) sh(ctx + 8, 2);
            else if (t == 0xB) sh(ctx + 8, 3);
            return;
        }
        case 1: sb(st + 0x34E, arg(st)); return;                  // 0x4C8668 structure kind
        case 2: sb(st + 5, arg(st)); return;                      // 0x4C8688
        case 3: sb(st + 0x350, arg(st)); return;                  // 0x4C8770
        case 4: sb(st + 0x34C, arg(st)); return;                  // 0x4C8790 phase count
        case 5: sb(curPhase(st), arg(st)); return;                // 0x4C87B0 team count
        case 6: sd(curPhase(st) + 8, arg(st)); return;            // 0x4C87F0 pairing data pointer
        case 7: sh(st + 0x35A, arg(st)); return;                  // 0x4C882C
        case 8: sb(st + 0x34F, arg(st)); return;                  // 0x4C86A8
        case 9: sb(curPhase(st) + 2, arg(st)); return;            // 0x4C8A58 points for a win
        case 10: sb(curPhase(st) + 4, arg(st)); return;           // 0x4C8AD0 points for a loss
        case 11: sb(curPhase(st) + 3, arg(st)); return;           // 0x4C8A94 points for a draw
        case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19: { // 0x4C8888
            A ph = curPhase(st) + 0x2A8;
            u32 x = arg(st), y = arg(st);
            sb(ph + (op - 0xC) + 6, x);
            sb(ph + (op - 0xC) + 0xE, y);
            sb(ph, b(ph) + 1);
            return;
        }
        case 20: case 21: case 22: case 23: case 24: case 25: { // 0x4C8908 tie-break order
            A ph = curPhase(st);
            sb(ph + 0x2BE + (op - 0x14), arg(st));
            sb(ph + 0x2A9, b(ph + 0x2A9) + 1);
            return;
        }
        case 26: { A ph = curPhase(st); sb(ph + 0x2C4 + (op - 0x1A), arg(st)); sb(ph + 0x2AA, b(ph + 0x2AA) + 1); return; } // 0x4C8978
        case 27: case 28: case 29: case 30: case 31: { // 0x4C89E8
            A ph = curPhase(st);
            sb(ph + 0x2C9 + (op - 0x1B), arg(st));
            sb(ph + 0x2AB, b(ph + 0x2AB) + 1);
            return;
        }
        case 32: sb(curPhase(st) + 0xD, arg(st)); return;         // 0x4C884C
        case 33: sb(st + 4, arg(st)); return;                     // 0x4C8704
        case 34: sh(curPhase(st) + 0x12, arg(st)); return;        // 0x4C8720 league id of the phase
        case 35: sb(curPhase(st) + 1, arg(st)); return;           // 0x4C86C8 legs
        case 36: arg(st); return;                                 // 0x4C8760
        case 37: { A ph = curPhase(st); u32 x = arg(st), y = arg(st); sb(ph + 0x2AD, x - 0x7F); sb(ph + 0x2AC, y); return; } // 0x4C8B0C
        case 38: sb(curPhase(st) + 0x5A, 1); return;              // 0x4C8B70
        case 39: sh(curPhase(st) + 0x14, arg(st)); return;        // 0x4C8BDC
        case 42: if (d(objOf(st) + 0x11454) == 0) sb(st + 0xB, 1); return; // 0x4C8CB0
        case 43: sd(st + 0x1BC, 1); return;                       // 0x4C8CC4
        case 44: sd(st + 0x1C0, 1); return;                       // 0x4C8CD0
        case 45: sh(st + 0x358, arg(st)); return;                 // 0x4C8C1C
        case 46: sh(curPhase(st) + 0x5E, arg(st)); return;        // 0x4C8C40
        case 47: sb(curPhase(st) + 0x5C, arg(st)); return;        // 0x4C8BA0 round code
        case 48: sd(st + 0x1A8, 1); return;                       // 0x4C8CDC
        case 49: sh(st + 0x19E, 1); return;                       // 0x4C8C80
        case 50: sb(objOf(st) + 0x11490, 1); return;              // 0x4C8C8C
        case 51: sh(st + 0x19E, 2); return;                       // 0x4C8CA4
        case 52: sb(objOf(st) + 0x11490, 2); return;              // 0x4C8C98
        case 53: sd(st + 0x1A4, 1); return;                       // 0x4C8CE8
        case 54: sb(curPhase(st) + 0x60, 1); return;              // 0x4C8CF4
        case 55: sd(st + 0x1A0, 1); return;                       // 0x4C8D24
        default: throw std::logic_error("competition engine: unknown script opcode");
        }
    }
    // 0x4C85DC: clear the stage's structure area and run a script.
    void restartScript(A st, A pc) { zero(st + 0x34C, 0x6578); runScript(st, pc); }

    // ---- calendar --------------------------------------------------------------------------------------
    // 0x4C7EDC: start date from setup +0xA2 (custom competitions).
    void startDate(A obj) {
        u8 i = b(obj + 0x118B6);
        sb(obj + 0x11530, i);
        sb(obj + 0x11533, b(0x58A32C + i));
        sb(obj + 0x11532, 0);
        sb(obj + 0x11531, b(obj + 0x11533) == 0 ? b(0x58A344 + i) : b(0x58A350 + i));
        sb(obj + 0x11535, b(obj + 0x11530));
        sb(obj + 0x11537, b(obj + 0x11532));
        sb(obj + 0x11538, b(obj + 0x11533));
        sb(obj + 0x11536, b(obj + 0x11531));
    }
    void restoreDate(A obj) { // 0x4C7F74
        sb(obj + 0x11530, b(obj + 0x11535));
        sb(obj + 0x11531, b(obj + 0x11536));
        sb(obj + 0x11532, b(obj + 0x11537));
        sb(obj + 0x11533, b(obj + 0x11538));
    }
    void saveDateAdvance(A obj) { // 0x4C7FA8
        sb(obj + 0x11535, b(obj + 0x11530));
        sb(obj + 0x11536, b(obj + 0x11531));
        sb(obj + 0x11537, b(obj + 0x11532));
        sb(obj + 0x11538, b(obj + 0x11533));
        advanceDate(obj, b(obj + 0x11537), true);
    }
    // 0x4C8008: advance the date. Normal: step from table 0x58A314 by season density; alt: `days` on the
    // saved copy (+0x11535..).
    void advanceDate(A obj, u8 days, bool alt) {
        u8 dayOfMonth, year, month, wday, step;
        if (!alt) {
            dayOfMonth = b(obj + 0x11531);
            year = b(obj + 0x11533);
            month = b(obj + 0x11530);
            wday = b(obj + 0x11532);
            u8 type = b(obj + 0x11444);
            u32 div = 0; // ESI: only types 0x14 / 0x15 set it (the others never reach here)
            if (type > 0x13) div = type < 0x15 ? 0x28 : (type == 0x15 ? 0x2E : 0);
            if (div == 0) throw std::logic_error("competition engine: calendar density for scripted type");
            u32 q = (u32(h(obj + 0x1153C)) << 8) / div;
            u16 v = u16(q);
            if (u8(q) != 0) v = u16((u8(q >> 8) + 1) << 8 | u8(q));
            u32 idx = v >> 8;
            if (structureKind(obj, 0) == 1) idx = 1;
            u8 cursor = b(obj + 0x11534);
            A tab = d(0x58A314 + idx * 4);
            step = b(tab + cursor);
            if (step == 0xFF) step = b(tab), cursor = 0;
            sb(obj + 0x11534, cursor + 1);
            sh(obj + 0x1153A, h(obj + 0x1153A) + step);
        } else {
            dayOfMonth = b(obj + 0x11536);
            year = b(obj + 0x11538);
            month = b(obj + 0x11535);
            wday = b(obj + 0x11537);
            step = days;
        }
        u8 newDay, newMonth = month;
        u32 dwAdd;
        u32 len = b(0x58A338 + month);
        if (len < u32(dayOfMonth) + step) {
            u8 m = u8(month + 1);
            newDay = u8((u32(dayOfMonth) + step) % len);
            if (m > 0xB) ++year, m = 0;
            newMonth = m;
        } else {
            newDay = u8(dayOfMonth + step);
        }
        dwAdd = step;
        u8 newW = u8((u32(wday) + dwAdd) % 7);
        if (alt) {
            sb(obj + 0x11537, newW), sb(obj + 0x11536, newDay), sb(obj + 0x11538, year), sb(obj + 0x11535, newMonth);
            restoreDate(obj);
            return;
        }
        sb(obj + 0x11532, newW), sb(obj + 0x11530, newMonth), sb(obj + 0x11531, newDay), sb(obj + 0x11533, year);
    }
    // 0x4AACAC: structure kind - 1 when 1..2 (league/group), else 0
    u8 structureKind(A obj, u16 st) {
        u8 k = u8(b(stageOf(obj, st) + 0x34E) - 1);
        if (k < 4 && (k == 1 || k == 2)) return k;
        return 0;
    }

    // ---- fixtures --------------------------------------------------------------------------------------
    // 0x4C7920: round robin for phase `p` (pairs 0x58A35C / 0x58A73E; dates via 0x4C8008).
    void roundRobin(A obj, u16 p) {
        Frame fr(*this);
        A st = stageOf(obj, 0);
        A ph = phase(st, p);
        A buf = alloc(0x1760);
        zero(buf, 0x1760); // reservememadr content: rounds use +0 sizes, +0x7C0 pairs, +0xF80 used, +0x1740 in-round
        u8 n = b(ph);
        u32 total = u32(n) * u32(n - 1) / 2;
        u32 rounds = 0, written = 0, accepted = 0;
        for (;;) {
            u32 inRound = 0, k = 0;
            for (u16 it = 0; it < 0x1F0; ++it) {
                k = (k + 1) % 0x1F0;
                A pt = b(ph + 1) < 2 ? 0x58A35C : 0x58A73E;
                u8 x = b(pt + k * 2), y = b(pt + k * 2 + 1);
                if (x >= n || y >= n) continue;
                bool clash = false;
                for (u16 j = 0; u32(j) < (inRound & 0xFFFF); ++j)
                    if (x == b(buf + 0x1740 + j) || y == b(buf + 0x1740 + j)) { clash = true; break; }
                if (clash || b(buf + 0xF80 + k) != 0) continue;
                sb(buf + 0x1740 + (inRound & 0xFFFF), x);
                sb(buf + 0x1740 + ((inRound + 1) & 0xFFFF), y);
                u32 w = written & 0xFFFF;
                sb(buf + 0x7C0 + w, x), sb(buf + 0x7C1 + w, y);
                written = w + 2;
                ++accepted, inRound += 2;
                sb(buf + 0xF80 + k, b(buf + 0xF80 + k) + 1);
            }
            sb(buf + (rounds & 0xFFFF), u8((inRound & 0xFFFF) / 2));
            rounds = (rounds & 0xFFFF) + 1;
            if ((total & 0xFFFF) <= (accepted & 0xFFFF)) break;
        }
        A rec = d(ph + 0x2A4);
        sh(obj + 0x1153C, u16(rounds) * u16(b(ph + 1)));
        restoreDate(obj);
        sb(obj + 0x11534, 0);
        sh(obj + 0x1153A, 0);
        u16 index = 0;
        for (u16 leg = 0; leg < b(ph + 1); ++leg) {
            u8 r0 = b(buf);
            u32 split = rng(obj) % r0;
            u32 inRound = 0, rd = 0;
            for (u32 m = 0; (m & 0xFFFF) < (total & 0xFFFF); ++m) {
                u32 pi = m & 0xFFFF;
                sb(rec + 6, 0), sb(rec + 7, 0);
                sb(rec + 8, b(rec + 8) & 0xFD);
                u16 home = h(ph + u32(b(buf + 0x7C0 + pi * 2)) * 2 + 0x16), away = h(ph + u32(b(buf + 0x7C1 + pi * 2)) * 2 + 0x16);
                if ((leg & 1) == 0) std::swap(home, away);
                sh(rec + 2, away), sh(rec, home);
                if (u32(b(buf + (rd & 0xFFFF))) <= (inRound & 0xFFFF)) {
                    ++rd;
                    advanceDate(obj, 0, false);
                    split = rng(obj) % r0;
                    inRound = 0;
                }
                sb(rec + 0xA, (b(rec + 0xA) & 0x1F) | u8(b(obj + 0x11532) << 5));
                sb(rec + 9, (b(rec + 9) & 0x83) | u8((b(obj + 0x11531) & 0x1F) << 2));
                sb(rec + 5, b(rec + 5) & 0xF);
                sh(rec + 4, h(rec + 4) | u16(b(obj + 0x11530) << 12));
                sb(rec + 9, (b(rec + 9) & 0xFC) | (b(obj + 0x11533) & 3));
                ++inRound;
                if ((b(rec + 0xA) & 0xE0) == 0 && b(ph + 0x5C) != 0x39) {
                    sb(rec + 8, (b(rec + 8) & 3) | 0x78);
                    sb(rec + 0xB, (b(rec + 0xB) & 0x3F) | 0x40);
                    if ((inRound & 0xFFFF) < split) sb(rec + 0xA, (b(rec + 0xA) & 0xE0) | 0xC);
                    else {
                        sb(rec + 0xA, (b(rec + 0xA) & 0xE0) | 0xD);
                        if (u16(split) > 7) {
                            sb(rec + 0xB, (b(rec + 0xB) & 0x3F) | 0x80);
                            sb(rec + 8, b(rec + 8) & 3);
                            sb(rec + 0xA, (b(rec + 0xA) & 0xE0) | 0x13);
                        }
                    }
                } else {
                    sb(rec + 0xB, (b(rec + 0xB) & 0x3F) | 0x80);
                    sb(rec + 0xA, (b(rec + 0xA) & 0xE0) | 0x13);
                    if ((inRound & 0xFFFF) < split) sb(rec + 8, b(rec + 8) & 3);
                    else sb(rec + 8, (b(rec + 8) & 3) | 0x78);
                }
                sb(rec + 0xB, (b(rec + 0xB) & 0xC0) | (u8(p) & 0x3F));
                sh(rec + 4, (h(rec + 4) & 0xF000) | (index & 0xFFF));
                ++index;
                rec += 0x14;
            }
            advanceDate(obj, 0, false);
        }
        sh(ph + 0xE, u16(index + h(ph + 0xE)));
        A r = st + 0x68D4;
        for (u32 i = 0; i < 0x7C1; ++i, r += 0x14) sd(r + 0xD, 0);
        r = d(ph + 0x2A4);
        for (u16 i = 0; i < h(ph + 0xE); ++i, r += 0x14) sd(r + 0xD, r), setUserBit(r, 0);
    }

    // 0x4C9A50: knockout record kick-off/time codes per cup type.
    void cupTimes(u8 type, A rec, u32 rnd) {
        u16 cx = 0;
        u8 w = b(rec + 10) >> 5;
        u32 bit = rnd & 1;
        switch (type) {
        case 4: cx = (w != 0 && w != 6) ? u16(bit + 0x13) : u16(bit + 0xF); break;
        case 5: cx = (w == 0 || w == 6) ? u16(bit + 0x10) : (bit == 0 ? 0x15 : 0x1E0F); break;
        case 6:
            if (w == 0) cx = u16(bit + 0x12);
            else if (w == 6) cx = bit == 0 ? 0x10 : 0x1E0F;
            else cx = bit ? 0x1E13 : 0x14;
            break;
        case 7: cx = 0x1E14; break;
        case 8: cx = u16(bit + 0xF); break;
        case 9:
            if (w == 0) cx = 0x1E0E;
            else if (w == 6 && bit) cx = 0x1E13;
            else cx = 0x14;
            break;
        case 10: cx = (w != 0 && w != 6) ? 0x1E15 : u16(bit + 0xF); break;
        case 11: cx = (w != 0 && w != 6) ? u16(bit + 0x13) : u16(bit + 0xF); break;
        case 12: cx = u16(rnd % 3 + 0x12); break;
        case 13: cx = (w == 0 || w == 6) ? 0xF : u16(bit + 0x12); break;
        case 14: cx = (w == 0 || w == 6) ? u16(bit + 0xD) : u16(bit + 0x13); break;
        case 15: cx = w == 0 ? 0x1E0E : 0x14; break;
        default: break; // cx keeps the caller's CX (record pointer low word); only cup types reach here
        }
        sb(rec + 10, (b(rec + 10) & 0xE0) | (cx & 0x1F));
        sb(rec + 8, (b(rec + 8) & 3) | u8(((cx >> 8) & 0x3F) << 2));
        if (u8(cx) < 0x12) sb(rec + 0xB, (b(rec + 0xB) & 0x3F) | 0x40);
        else sb(rec + 0xB, (b(rec + 0xB) & 0x3F) | 0x80);
    }
    // 0x4C9DF0: sort the phase's records by date key (exchange sort, 20-byte records).
    void sortPhaseRecords(A st, A ph) {
        u16 n = h(ph + 0xE);
        for (u16 i = 0; i < n; ++i)
            for (u32 j = u32(i) + 1; (j & 0xFFFF) < h(ph + 0xE); ++j) {
                u16 base = h(ph + 0x56);
                A ri = st + 0x68D4 + (u32(i) + base) * 0x14, rj = st + 0x68D4 + (base + (j & 0xFFFF)) * 0x14;
                u32 ki = dateKey(ri), kj = dateKey(rj);
                if (kj < ki || (ki == kj && recIndex(rj) < recIndex(ri))) {
                    u8 t[0x14];
                    std::memcpy(t, at(ri, 0x14), 0x14);
                    copy(ri, rj, 0x14);
                    std::memcpy(wat(rj, 0x14), t, 0x14);
                }
            }
    }
    // 0x4C9768: knockout/pairing list from the phase's pairing data (7-byte entries, 0xFF ends).
    void knockout(A st, u32 p) {
        A obj = objOf(st);
        A ph = phase(st, p & 0xFFFF);
        A data = d(ph + 8);
        sh(ph + 0xE, 0);
        u32 n = 0;
        A rec = d(ph + 0x2A4);
        if (b(data) != 0xFF) {
            do {
                u32 rnd = rng(obj);
                sb(rec + 6, 0), sb(rec + 7, 0);
                sb(rec + 8, b(rec + 8) & 0xFD);
                sh(rec, h(ph + u32(b(data)) * 2 + 0x16));
                sh(rec + 2, h(ph + u32(b(data + 1)) * 2 + 0x16));
                sb(rec + 9, (b(rec + 9) & 0x83) | u8((b(data + 4) & 0x1F) << 2));
                sb(rec + 5, b(rec + 5) & 0xF);
                sh(rec + 4, h(rec + 4) | u16((b(data + 3) & 0xF) << 12));
                sb(rec + 9, (b(rec + 9) & 0xFC) | (b(data + 6) & 3));
                sb(rec + 0xB, u8((b(data + 5) & 3) << 6) | (u8(p) & 0x3F));
                sh(rec + 4, (h(rec + 4) & 0xF000) | (n & 0xFFF));
                u32 wd = weekday(u8(h(rec + 4) >> 12), u8((b(rec + 9) & 0x7F) >> 2), b(rec + 9) & 3);
                sb(rec + 0xA, (b(rec + 0xA) & 0x1F) | u8((wd & 7) << 5));
                u8 type = b(obj + 0x11444);
                if (type >= 0x10 && type <= 0x13) {
                    u8 bit = u8(rnd & 1);
                    u8 code = b(rec + 0xB) >> 6;
                    if (code == 0 || code == 1) {
                        sb(rec + 0xB, (b(rec + 0xB) & 0x3F) | 0x40);
                        sb(rec + 8, (b(rec + 8) & 3) | 0x78);
                        sb(rec + 0xA, (b(rec + 0xA) & 0xE0) | u8(bit + 0xC));
                    } else {
                        sb(rec + 0xB, (b(rec + 0xB) & 0x3F) | 0x80);
                        sb(rec + 0xA, (b(rec + 0xA) & 0xE0) | 0x13);
                        sb(rec + 8, (b(rec + 8) & 3) | u8(bit * 0x78));
                    }
                } else {
                    cupTimes(type, rec, rnd & 1);
                }
                rec += 0x14;
                data += 7;
                ++n;
            } while (b(data) != 0xFF);
        }
        sh(ph + 0xE, u16(n + h(ph + 0xE)));
        sortPhaseRecords(st, ph);
        A r = st + 0x68D4;
        for (u32 i = 0; i < 0x7C1; ++i, r += 0x14) sd(r + 0xD, 0);
        r = d(ph + 0x2A4);
        for (u16 i = 0; i < h(ph + 0xE); ++i, r += 0x14) sd(r + 0xD, r), setUserBit(r, 0);
    }
    // 0x4C9C48: date-ordered match index list (stage +0x103E8, count +0x1CA); kind 2 = only phases with +0x5B.
    void orderMatches(A st, u8 kind) {
        u16 count = 0;
        for (u32 p = 0; (p & 0xFFFF) < b(st + 0x34C); ++p) {
            A ph = phase(st, p & 0xFFFF);
            if (kind == 2 && b(ph + 0x5B) == 0) continue;
            for (u16 i = 0; i < h(ph + 0xE); ++i) sh(st + 0x103E8 + u32(count++) * 2, u16(h(ph + 0x56) + i));
        }
        sh(st + 0x1CA, count);
        for (u32 i = 0; (i & 0xFFFF) < h(st + 0x1CA); ++i)
            for (u32 j = i + 1; (j & 0xFFFF) < h(st + 0x1CA); ++j) {
                A ai = st + 0x103E8 + (i & 0xFFFF) * 2, aj = st + 0x103E8 + (j & 0xFFFF) * 2;
                A ri = st + 0x68D4 + u32(h(ai)) * 0x14, rj = st + 0x68D4 + u32(h(aj)) * 0x14;
                u32 ki = dateKey(ri), xi = recIndex(ri), kj = dateKey(rj), xj = recIndex(rj);
                if (kj < ki || (ki == kj && xj < xi)) { u16 t = h(ai); sh(ai, h(aj)); sh(aj, t); }
            }
    }

    // 0x4C96D4: sort the phase team list by name and reset its table rows.
    void resetTable(A ph) {
        list.clear();
        for (u8 i = 0; i < b(ph + 0xC); ++i) list.push_back(h(ph + 0x16 + u32(i) * 2));
        sortListByName();
        for (u8 i = 0; i < b(ph + 0xC); ++i) {
            A r = ph + 0x62 + u32(i) * 0x12;
            zero(r, 0x12);
            sh(r, list[i]);
        }
    }
    // 0x4C9374: phase teams from its league (+0x12).
    void phaseFromLeague(A ph) {
        u16 id = h(ph + 0x12);
        if (!id) return;
        u16 n = u16(queryLeague(id));
        for (u16 i = 0; i < n; ++i) {
            sh(ph + 0x16 + u32(i) * 2, list[i]);
            sb(ph + 0xC, b(ph + 0xC) + 1);
        }
    }
    // 0x4C93C4: append a league's teams to the object's team list (+0x11494, count +0x11492).
    void appendLeague(A obj, u16 id) {
        u16 at = h(obj + 0x11492);
        u16 n = u16(queryLeague(id));
        for (u16 i = 0; i < n; ++i) {
            sh(obj + 0x11494 + u32(at++) * 2, list[i]);
            sh(obj + 0x11492, at);
        }
    }
    // 0x4C941C: phase teams from the qualifier pool (stage +0x1CC entries with group == p).
    void phaseFromPool(A st, u16 p) {
        A ph = phase(st, p);
        if (b(st + 7) == 0) return;
        u16 n = h(st + 0x1C6);
        for (u16 i = 0; int(i) <= int(n) - 1; ++i) {
            A e = st + 0x1CC + u32(i) * 0xC;
            if (b(e) == p && d(e + 8) == 0) {
                u8 k = b(ph + 0xC);
                sh(ph + 0x16 + u32(k) * 2, h(e + 2));
                sb(ph + 0xC, k + 1);
                sd(e + 8, 1);
            }
        }
    }
    // 0x4C968C: first unused pool entry marked '}' (wildcard).
    A wildcard(A st) const {
        for (u32 i = 0; i <= h(st + 0x1C6); ++i) {
            A e = st + 0x1CC + i * 0xC;
            if (d(e + 8) == 0 && b(e) == '}') return e;
        }
        return 0;
    }
    // 0x4C94C4: fill the phase's remaining slots from wildcard pool entries.
    void phaseFromWildcards(A st, u32 p) {
        A ph = phase(st, p & 0xFFFF);
        if (b(st + 7) == 0) return;
        u16 missing = u16(b(ph) - b(ph + 0xC));
        for (u16 i = 0; int(i) <= int(missing) - 1; ++i) {
            A e = wildcard(st);
            if (!e || d(e + 8) != 0) continue;
            u8 k = b(ph + 0xC);
            sh(ph + 0x16 + u32(k) * 2, h(e + 2));
            sb(ph + 0xC, k + 1);
            sd(e + 8, 1);
        }
    }
    // 0x4C9564: phase teams from the object's carried team list (+0x11380, 6-byte entries, cursor +0x11442).
    void phaseFromCarried(A st, u32 p) {
        A obj = objOf(st);
        A ph = phase(st, p & 0xFFFF);
        if (h(ph + 0x14) == 0) return;
        u16 n = u16(u16(b(ph)) - u16(b(ph + 0xC)));
        u16 cur = h(obj + 0x11442);
        for (u16 i = 0; int(i) <= int(n) - 1; ++i) {
            u8 k = b(ph + 0xC);
            sh(ph + 0x16 + u32(k) * 2, h(obj + 0x11380 + u32(cur) * 6));
            sb(ph + 0xC, k + 1);
            ++cur;
            sh(obj + 0x11442, h(obj + 0x11442) + 1);
        }
    }
    // 0x4C9610: the stage's carried winner (+0x120) joins the phase.
    void phaseFromWinner(A st, u32 p) {
        A obj = objOf(st);
        A ph = phase(st, p & 0xFFFF);
        if (b(ph + 0x5A) == 0) return;
        u8 k = b(ph + 0xC);
        u16 t = h(st + 0x120);
        sh(ph + 0x16 + u32(k) * 2, t);
        sb(ph + 0xC, k + 1);
        sh(st + 0x120, t);
        if (d(st + 0x1A0) != 0) sh(obj + 0x11520, t);
    }
    // 0x4C7174: custom competition phases from setup team list (+0x11870).
    void customPhases(A st) {
        A obj = objOf(st);
        u32 phases = 0;
        if (b(st + 0x34E) == 2) {
            switch (b(st + 0x350)) {
            case ':': sb(st + 0x34D, 1), phases = 1; break;
            case ';': sb(st + 0x34D, 3), phases = 2; break;
            case '<': sb(st + 0x34D, 7), phases = 4; break;
            case '=': sb(st + 0x34D, 0xF), phases = 8; break;
            case '>': sb(st + 0x34D, 0x1F), phases = 0x10; break;
            default: break; // the builder (0x4C72D0) only emits ':'..'>'
            }
        } else {
            phases = b(stageOf(obj, 0) + 0x34C);
        }
        u16 all = 0;
        u32 src = 0;
        for (u32 p = 0; p < (phases & 0xFFFF); p = u16(p + 1)) {
            A ph = phase(stageOf(obj, 0), p & 0xFF);
            u32 i = 0;
            while ((i & 0xFFFF) < b(phase(stageOf(obj, 0), p & 0xFF))) {
                u16 t = h(obj + 0x11870 + (src & 0xFFFF) * 2);
                sh(ph + (i & 0xFFFF) * 2 + 0x16, t);
                sh(obj + 0x11494 + u32(all++) * 2, t);
                ++i, ++src;
            }
            sb(ph + 0xC, u8(i));
            sb(ph, u8(i));
        }
        sh(obj + 0x11492, all);
    }

    // 0x4C8F14: league structure (kind 1): each phase from league / pool, shuffled, round robin or pairing.
    void buildLeague(A st) {
        u8 started = b(st + 7);
        u32 g_ = 0;
        sh(st + 0x118, 0);
        if (b(st + 0x34C) != 0) {
            do {
                u32 p = g_ & 0xFF;
                A ph = phase(st, p);
                phaseFromLeague(ph);
                appendLeague(objOf(st), h(ph + 0x12));
                if (started) {
                    phaseFromCarried(st, p);
                    phaseFromWinner(st, p);
                    phaseFromPool(st, u16(p));
                    phaseFromWildcards(st, p);
                }
                resetTable(ph);
                A obj = objOf(st);
                u32 swaps = rng(obj) & 0x3F;
                for (u32 i = 0; (i & 0xFFFF) < swaps; ++i) {
                    u32 x = (rng(obj) & 0x7F) % b(ph);
                    u32 y = (rng(obj) & 0xFF) % b(ph);
                    u16 t = h(ph + x * 2 + 0x16);
                    sh(ph + x * 2 + 0x16, h(ph + y * 2 + 0x16));
                    sh(ph + y * 2 + 0x16, t);
                }
                u16 base = h(st + 0x118);
                sh(ph + 0x56, base);
                sd(ph + 0x2A4, st + 0x68D4 + u32(base) * 0x14);
                if (h(st + 0x35A) == 0x30) knockout(st, p);
                else sd(ph + 0xE, 0), roundRobin(obj, u16(p));
                sh(st + 0x118, u16(h(st + 0x118) + h(ph + 0xE)));
                ++g_;
            } while (u8(g_) < b(st + 0x34C));
        }
        orderMatches(st, 3);
    }
    // 0x4C910C: kind 3 (phases set up; knockout lists only).
    void buildGroups(A st) {
        u8 started = b(st + 7);
        sh(st + 0x118, 0);
        u32 g_ = 0;
        if (b(st + 0x34C) != 0) {
            do {
                u32 p = g_ & 0xFF;
                A ph = phase(st, p);
                phaseFromLeague(ph);
                appendLeague(objOf(st), h(ph + 0x12));
                if (started) phaseFromWinner(st, p), phaseFromPool(st, u16(p)), phaseFromWildcards(st, p);
                resetTable(ph);
                u16 base = h(st + 0x118);
                sh(ph + 0x56, base);
                sd(ph + 0x2A4, st + 0x68D4 + u32(base) * 0x14);
                if (h(st + 0x35A) == 0x30) knockout(st, p), sh(st + 0x118, u16(h(st + 0x118) + h(ph + 0xE)));
                ++g_;
            } while (u8(g_) < b(st + 0x34C));
        }
        orderMatches(st, 3);
    }
    // 0x4C9298: build one knockout tie phase.
    void buildTie(A st, u16 p) {
        A obj = objOf(st);
        A ph = phase(st, p);
        phaseFromWildcards(st, p);
        phaseFromPool(st, p);
        sb(ph + 0x5B, 1);
        resetTable(ph);
        u16 base = h(st + 0x118);
        sh(ph + 0x56, base);
        sd(ph + 0x2A4, st + 0x68D4 + u32(base) * 0x14);
        if (h(st + 0x35A) != 0x30) {
            sh(ph + 0xE, 0), sh(ph + 0x10, 0);
            roundRobin(obj, p);
        } else {
            knockout(st, p);
        }
        sh(st + 0x118, u16(h(st + 0x118) + h(ph + 0xE)));
    }
    // 0x4C921C: kind 2 (cup tree): phase count from the round code, first round built.
    void buildCup(A st) {
        sh(st + 0x118, 0);
        switch (b(st + 0x350)) {
        case 0x3B: sb(st + 0x34C, 2), sb(st + 0x34D, 3); break;
        case 0x3C: sb(st + 0x34C, 4), sb(st + 0x34D, 7); break;
        case 0x3D: sb(st + 0x34C, 8), sb(st + 0x34D, 0xF); break;
        case 0x3E: sb(st + 0x34C, 0x10), sb(st + 0x34D, 0x1F); break;
        default: break;
        }
        for (u8 i = 0; i < b(st + 0x34C); ++i) buildTie(st, i);
        orderMatches(st, 2);
    }
    // 0x4C8D7C: kind 4 (national cup draw).
    void buildDraw(A st) {
        A obj = objOf(st);
        A ph = phase(st, 0);
        if (b(obj + 0x11444) == 0x15) {
            appendLeague(obj, 0x13);
        } else {
            u16 n = u16(queryLeague(b(st + 10)));
            sh(st + 0xC06, b(st + 10));
            phaseFromLeague(ph);
            appendLeague(obj, h(st + 0xC06));
            sb(ph, u8(n));
        }
        resetTable(ph);
        u32 swaps = rng(obj) & 0x3F;
        for (u32 i = 0; i < swaps; i = u16(i + 1)) {
            u32 x = (rng(obj) & 0x7F) % b(ph);
            u32 y = (rng(obj) & 0xFF) % b(ph);
            u16 t = h(st + x * 2 + 0xC0A);
            sh(st + x * 2 + 0xC0A, h(st + y * 2 + 0xC0A));
            sh(st + y * 2 + 0xC0A, t);
        }
        sd(st + 0xE98, st + 0x68D4);
        sh(st + 0xC4A, 0);
        if (h(st + 0x35A) == 0x30) {
            knockout(st, 0);
            sh(st + 0x118, u16(h(st + 0x118) + h(st + 0xC02)));
        } else {
            sh(st + 0xC02, 0), sh(st + 0xC04, 0);
            roundRobin(obj, 0);
            sh(st + 0x118, h(st + 0xC02));
        }
        orderMatches(st, 3);
    }
    // 0x4C8D40
    void buildStructure(A st) {
        switch (b(st + 0x34E)) {
        case 1: buildLeague(st); break;
        case 2: buildCup(st); break;
        case 3: buildGroups(st); break;
        case 4: buildDraw(st); break;
        default: break;
        }
    }

    // 0x450FD0: all competition teams into the global list 0x65A178 (type 17 adds league 0xE5).
    void collectTeams(A obj) {
        u16 n = h(obj + 0x11446), count = 0;
        for (u16 s = 0; int(s) <= int(n) - 1; ++s) {
            A st = stageOf(obj, s);
            u8 phases = b(st + 0x34C);
            for (u32 p = 0; int(p & 0xFFFF) <= int(phases) - 1; ++p) {
                A ph = phase(st, p & 0xFFFF);
                u8 teams = b(ph);
                for (u32 i = 0; int(i & 0xFFFF) <= int(teams) - 1; ++i) {
                    sh(kTeamListCount, u16(count + 1));
                    sh(kTeamList + u32(count) * 2, h(ph + (i & 0xFFFF) * 2 + 0x16));
                    count = h(kTeamListCount);
                }
            }
        }
        if (b(obj + 0x11444) == 0x11) {
            queryLeague(0xE5);
            for (std::size_t i = 0; i < list.size(); ++i) {
                sh(kTeamListCount, u16(count + 1));
                sh(kTeamList + u32(count) * 2, list[i]);
                count = h(kTeamListCount);
            }
        }
    }

    // ---- per-type setups after the script (0x4AB690 .. 0x4AB998) ---------------------------------------
    void copyGroupsToObject(A obj) { // 0x4AB758
        for (u8 p = 0; p < b(stageOf(obj, 0) + 0x34C); ++p) {
            A ph = phase(stageOf(obj, 0), p);
            for (u32 i = 0; (i & 0xFFFF) < b(phase(stageOf(obj, 0), p)); ++i) sh(u32(p) * 0x14 + obj + 0x114F8 + (i & 0xFFFF) * 2, h(ph + (i & 0xFFFF) * 2 + 0x16));
        }
    }
    void dreamLeague(A st) { // 0x4AB690: league 0xC5 split into the groups
        A obj = objOf(st);
        u16 all = 0, src = 0;
        queryLeague(0xC5);
        for (u8 p = 0; p < b(stageOf(obj, 0) + 0x34C); ++p) {
            A ph = phase(stageOf(obj, 0), p);
            u32 i = 0;
            while (i < b(phase(stageOf(obj, 0), p))) {
                u16 t = list[src++];
                sh(ph + 0x16 + i * 2, t);
                i = u16(i + 1);
                sh(obj + 0x11494 + u32(all++) * 2, t);
            }
            sb(ph + 0xC, u8(i));
        }
        sh(obj + 0x11492, all);
        copyGroupsToObject(obj);
    }
    void leagueSeason17(A st) { // 0x4AB828
        A obj = objOf(st);
        u16 all = 0;
        for (u8 p = 0; p < b(stageOf(obj, 0) + 0x34C); ++p) {
            A ph = phase(stageOf(obj, 0), p);
            queryLeague(h(0x587898 + u32(p) * 2));
            u32 i = 0;
            while (i < b(phase(stageOf(obj, 0), p))) {
                u16 t = list[i];
                sh(ph + 0x16 + i * 2, t);
                sh(obj + 0x11494 + u32(all++) * 2, t);
                i = u16(i + 1);
            }
            sb(ph + 0xC, u8(i));
        }
        sh(obj + 0x11492, all);
    }
    void leagueSeason18(A st) { // 0x4AB8E4
        A obj = objOf(st);
        sb(st + 0x34D, 0x10);
        u16 all = 0;
        for (u8 p = 0; p < 0x10; ++p) {
            A ph = phase(stageOf(obj, 0), p);
            queryLeague(h(0x5878B8 + u32(p) * 2));
            u32 i = 0;
            while (i < b(phase(stageOf(obj, 0), p))) {
                u16 t = list[i];
                sh(ph + 0x16 + i * 2, t);
                i = u16(i + 1);
                sh(obj + 0x11494 + u32(all++) * 2, t);
            }
            sb(ph + 0xC, u8(i));
        }
        sh(obj + 0x11492, all);
    }
    void leagueSeason19(A st) { // 0x4AB998
        A obj = objOf(st);
        sb(st + 0x34D, 0x10);
        u16 all = 0, src = 0;
        queryLeague(0xE8);
        for (u8 p = 0; p < 0x10; ++p) {
            A ph = phase(stageOf(obj, 0), p);
            u32 i = 0;
            while (i < b(phase(stageOf(obj, 0), p))) {
                u16 t = list[src++];
                sh(ph + 0x16 + i * 2, t);
                sh(obj + 0x11494 + u32(all++) * 2, t);
                i = u16(i + 1);
            }
            sb(ph + 0xC, u8(i));
        }
        sh(obj + 0x11492, all);
        sb(st + 0x34C, 0x10);
        sb(st + 0x34D, 0x1F);
        u8 phases = b(stageOf(obj, 0) + 0x34C);
        u8 size = b(phase(stageOf(obj, 0), 0));
        for (int i = 0; i < 0x14; ++i) {
            u32 r1 = rng(obj), r2 = rng(obj), r3 = rng(obj), r4 = rng(obj);
            A p1 = phase(stageOf(obj, 0), u8(r1 % phases));
            A p2 = phase(stageOf(obj, 0), u8(r2 % phases));
            A x = p1 + (r3 % size) * 2, y = p2 + (r4 % size) * 2;
            u16 t = h(x + 0x16);
            sh(x + 0x16, h(y + 0x16));
            sh(y + 0x16, t);
        }
    }

    // 0x4C72D0: custom competition script (written to 0x673888) from the creator choices.
    void customScript(A obj) {
        u8 format = b(obj + 0x118B0);
        A kinds = 0;
        u32 phases = 0, perPhase = 0, legs = 0, ko = 0, codeRounds = 0;
        u32 groupsPerPhase = 0; // local_40
        u8 code = 0;           // local_20
        u32 koPhases = 0;      // local_4c
        u32 legsVal = 0;       // local_38
        if (format == 0) {
            kinds = 0x58AB20, groupsPerPhase = 1, phases = 1;
            sb(obj + 0x118B2, 1);
            perPhase = b(obj + 0x118B1);
            legsVal = b(obj + 0x118B7);
            codeRounds = 1;
        } else if (format < 2) {
            phases = 2, kinds = 0x58AB28;
        } else if (format == 2) {
            phases = 1, kinds = 0x58AB24, perPhase = 2, codeRounds = 1;
        }
        if (format == 1 || format == 2) {
            u16 teams = format == 1 ? u16(u16(b(obj + 0x118B2)) * u16(b(obj + 0x118B3))) : u16(b(obj + 0x118B1));
            if (teams < 8) {
                if (teams > 1) {
                    if (teams < 3) code = 0x3A, koPhases = 1;
                    else if (teams == 4) code = 0x3B, koPhases = 3;
                }
            } else if (teams < 9) code = 0x3C, koPhases = 7;
            else if (teams > 0xF) {
                if (teams < 0x11) code = 0x3D, koPhases = 0xF;
                else if (teams == 0x20) code = 0x3E, koPhases = 0x1F;
            }
        }
        (void)legs, (void)ko;
        sd(0x673888, 2);
        sd(0x67388C, phases);
        A out = 0x673890;
        u32 pairCode = 0; // local_30
        u32 tieKind = 0;  // local_5c
        for (u32 i = 0;; i = u16(i + 1)) {
            if (phases <= (i & 0xFFFF)) {
                sd(out, 0x29);
                runScript(stageOf(obj, 0), 0x673888);
                return;
            }
            u8 f = b(obj + 0x118B0);
            if (f != 0) {
                if (f < 2) {
                    if (i == 0) {
                        groupsPerPhase = b(obj + 0x118B2);
                        perPhase = u32(b(obj + 0x118B1)) / u32(b(obj + 0x118B2));
                        legsVal = b(obj + 0x118B7);
                        codeRounds = b(obj + 0x118B3);
                    } else {
                        groupsPerPhase = koPhases, legsVal = b(obj + 0x118B4), perPhase = 2, codeRounds = 1;
                    }
                } else if (f == 2) {
                    groupsPerPhase = koPhases, legsVal = b(obj + 0x118B4), perPhase = 2;
                }
            }
            sd(out, 0);
            sd(out + 4, phases + 0x42);
            sd(out + 8, 1);
            u32 kind = d(kinds);
            sd(out + 12, kind);
            sd(out + 16, 4);
            sd(out + 20, groupsPerPhase);
            kinds += 4;
            sd(out + 24, 8);
            sd(out + 28, 0x28);
            A q = out + 32;
            if (kind == 2) sd(q, 3), sd(out + 36, code), q = out + 40;
            for (u32 gi = 0; (gi & 0xFFFF) < groupsPerPhase; ++gi) {
                if (kind == 2) {
                    switch (code) {
                    case 0x3A: pairCode = h(0x58AB30 + (gi & 0xFFFF) * 4); break;
                    case 0x3B: pairCode = h(0x58AB34 + (gi & 0xFFFF) * 4); break;
                    case 0x3C: pairCode = h(0x58AB40 + (gi & 0xFFFF) * 4); break;
                    case 0x3D: pairCode = h(0x58AB5C + (gi & 0xFFFF) * 4); break;
                    case 0x3E: pairCode = h(0x58AB98 + (gi & 0xFFFF) * 4); break;
                    default: break;
                    }
                }
                A tb;
                u32 nTb, tieB, tieC;
                if (kind == 4 || kind == 1) {
                    tb = 0x58AC14, nTb = 4, tieB = 1, tieC = 3;
                } else {
                    legsVal = pairCode == 0x39 ? b(obj + 0x118B5) : b(obj + 0x118B4);
                    if (legsVal == 1) tb = 0x58AC30, tieB = 1, nTb = 1, tieC = 3;
                    else tb = 0x58AC24, nTb = 3, tieB = 0, tieC = 0;
                }
                if (kind == 2) tieKind = legsVal < 2 ? 0x21 : 0x22;
                sd(q, 0);
                sd(q + 4, (gi & 0xFFFF) + 0x57);
                sd(q + 8, 5);
                sd(q + 12, perPhase);
                A r = q + 16;
                if (kind == 2) {
                    sd(r, 0x2F);
                    sd(q + 20, pairCode);
                    r = q + 24;
                    if (pairCode == 0x39) legsVal = b(obj + 0x118B5);
                }
                sd(r, 0x23);
                sd(r + 4, legsVal);
                sd(r + 8, 8);
                sd(r + 12, 0x28);
                sd(r + 16, 9);
                sd(r + 20, tieC);
                sd(r + 24, 0xB);
                sd(r + 28, tieB);
                sd(r + 32, 10);
                sd(r + 36, 0);
                q = r + 40;
                if (kind == 2) sd(q, 0x1A), sd(r + 44, tieKind), q = r + 48;
                for (u16 k = 0; u32(k) < (nTb & 0xFFFF); ++k) {
                    sd(q, u32(k) + 0x14);
                    sd(q + 4, d(tb));
                    tb += 4;
                    q += 8;
                }
                for (u16 k = 0; u32(k) < (codeRounds & 0xFFFF); ++k) {
                    sd(q, u32(k) + 0xC);
                    sd(q + 4, u32(k) + 0xE);
                    sd(q + 8, 0x2F);
                    q += 12;
                }
                sd(q, 7);
                sd(q + 4, 0x31);
                q += 8;
            }
            sd(q, 0x28);
            out = q + 4;
        }
    }

    // ---- 0x4AA834: run the type's script --------------------------------------------------------------
    void runTypeScript(A st, u8 type) {
        A obj = objOf(st);
        struct Cup { A data; u8 league; bool fourLegs; };
        static constexpr Cup cups[12] = {{0x59900C, 0x25, false}, {0x59C27E, 0x27, true}, {0x59A961, 0x30, false},
                                         {0x59A102, 0x28, false}, {0x59BA1F, 0x26, false}, {0x59A102, 0x2A, false},
                                         {0x59D9DC, 0xC4, false}, {0x59C58F, 0x32, true}, {0x59CA7C, 0x29, false},
                                         {0x59D4E1, 0x34, false}, {0x599A71, 0x2B, false}, {0x59E23B, 0xC3, false}};
        switch (type) {
        case 0: runScript(st, kExeScriptLeague0); break;
        case 1: runScript(st, 0x595B2C); break;
        case 2: runScript(st, 0x595A54); break;
        case 3: runScript(st, 0x595AC0); break;
        case 0x10: runScript(st, 0x595C30); break;
        case 0x11: runScript(st, 0x596224); break;
        case 0x12: runScript(st, 0x5971D8); break;
        case 0x13: runScript(st, 0x5981D8); break;
        case 0x14: case 0x15: startDate(obj), customScript(obj); break;
        case 0x16: runScript(st, 0x5959E8); break;
        default:
            if (type >= 4 && type <= 0xF) {
                const Cup& cp = cups[type - 4];
                sd(st + 0xBFC, cp.data);
                sb(st + 10, cp.league);
                runScript(st, 0x595B98);
                if (cp.fourLegs) sb(st + 0xBF5, 4);
            }
            break;
        }
    }

    // 0x4AA5C0: create.
    void create(const CompetitionSetup& s) {
        A obj = kObj;
        std::fill(c.object.begin(), c.object.end(), u8(0));
        if (s.raw[0] == 0) std::fill(c.globals.begin(), c.globals.end(), u8(0)); // 0x63305C, 0x27274 bytes
        sd(obj + 0x1137C, kPB);
        sb(obj + 0x11444, s.raw[1]);
        A st = stageOf(obj, h(obj + 0x11446));
        sh(obj + 0x11446, u16(h(obj + 0x11446) + 1));
        resetStats(); // 0x4A7390
        std::memcpy(wat(obj + 0x11814, 0xB8), s.raw.data(), 0xB8);
        for (u32 i = 0; i < 6; ++i) {
            u32 v = d(obj + 0x11814 + 0x44 + i * 4);
            sd(obj + 0x11474 + i * 4, v), sd(obj + 0x1145C + i * 4, v);
        }
        sd(obj + 0x114F0, d(obj + 0x11814 + 0x44));
        // 0x5877AC (progress callback) is never set by the front end.
        for (u16 i = 0; i < s.raw[2]; ++i) addHuman(st, u16(s.raw[4 + i * 2] | s.raw[5 + i * 2] << 8));
        if (cupLikeObj(obj)) {
            for (int i = 0; i < 0x14; ++i) {
                u8 n1 = s.raw[2];
                u32 x = rng(obj) % n1;
                u8 n2 = s.raw[2];
                u32 y = rng(obj) % n2;
                u16 t = h(st + x * 2 + 0x10);
                sh(st + x * 2 + 0x10, h(st + 0x10 + y * 2));
                sh(st + 0x10 + y * 2, t);
            }
        }
        runTypeScript(st, s.raw[1]);
        switch (s.raw[1]) {
        case 0x10: dreamLeague(st); break;
        case 0x11: leagueSeason17(st); break;
        case 0x12: leagueSeason18(st); break;
        case 0x13: leagueSeason19(st); break;
        case 0x14: case 0x15: customPhases(st); break;
        default: break;
        }
        sd(obj + 0x11528, 0xFFFF);
        buildStructure(st);
        flagAllHumanMatches(obj);
        collectTeams(obj);
        sh(0x6330E0, b(st + 0xC50));
    }

    // ---- tables (0x4505D0, 0x4C9F84, 0x4CA030, 0x4CA354) -------------------------------------------
    // 0x4505D0: fold a played record into the phase table (points per result from phase +2/+3/+4).
    void tableAdd(A ph, A rec) {
        A hr = row(ph, h(rec)), ar = row(ph, h(rec + 2));
        s16 win = s8(b(ph + 2)), loss = s8(b(ph + 4)), draw = s8(b(ph + 3));
        u8 hg = b(rec + 6), ag = b(rec + 7);
        if (hg == ag) {
            sb(hr + 7, b(hr + 7) + 1), sb(ar + 7, b(ar + 7) + 1);
            sh(hr + 8, u16(h(hr + 8) + draw)), sh(ar + 8, u16(h(ar + 8) + draw));
        } else if (hg <= ag) {
            sb(ar + 4, b(ar + 4) + 1), sb(ar + 5, b(ar + 5) + 1), sb(hr + 6, b(hr + 6) + 1);
            sh(ar + 8, u16(h(ar + 8) + win)), sh(hr + 8, u16(h(hr + 8) + loss));
        } else {
            sb(hr + 4, b(hr + 4) + 1), sb(ar + 6, b(ar + 6) + 1);
            sh(hr + 8, u16(h(hr + 8) + win)), sh(ar + 8, u16(h(ar + 8) + loss));
        }
        sb(hr + 3, b(hr + 3) + 1), sb(ar + 3, b(ar + 3) + 1);
        sh(hr + 10, u16(h(hr + 10) + hg)), sh(ar + 10, u16(h(ar + 10) + ag));
        sh(hr + 0xC, u16(h(hr + 0xC) + ag)), sh(ar + 0xC, u16(h(ar + 0xC) + hg));
        sh(hr + 0xE, u16(h(hr + 0xE) + hg)), sh(ar + 0x10, u16(h(ar + 0x10) + ag));
    }
    void swapRows(A x, A y) {
        u8 t[0x12];
        std::memcpy(t, at(x, 0x12), 0x12);
        copy(x, y, 0x12);
        std::memcpy(wat(y, 0x12), t, 0x12);
    }
    // 0x4CA5A0: index of a human team in the stage list (0xFFFF when not human).
    u32 humanIndex(A st, u16 team) const {
        for (u32 i = 0; (i & 0xFFFF) < b(st + 8); ++i)
            if (h(st + 0x10 + (i & 0xFFFF) * 2) == team) return i;
        return 0xFFFF;
    }
    // 0x4CA030: order by points, then the phase's tie-break list (phase +0x2BE, count +0x2A9).
    void sortTable(A st, A ph) {
        u8 n = b(ph);
        for (u8 i = 0; i < n; ++i)
            for (u8 j = u8(i + 1); j < n; ++j)
                if (h(ph + u32(i) * 0x12 + 0x6A) < h(ph + u32(j) * 0x12 + 0x6A)) swapRows(ph + u32(i) * 0x12 + 0x62, ph + u32(j) * 0x12 + 0x62);
        A rows = ph + 0x62;
        for (u32 i = 0; (i & 0xFFFF) < n; ++i) {
            for (u32 j = (i & 0xFFFF) + 1; (j & 0xFFFF) < n; ++j) {
                A x = rows + (i & 0xFFFF) * 0x12, y = rows + (j & 0xFFFF) * 0x12;
                if (h(x + 8) != h(y + 8)) continue;
                bool swap = false;
                u32 decided = 0;
                u32 k = 0;
                do {
                    auto cmp = [&](u32 a, u32 bb) { if (a < bb) decided = 1, swap = true; else if (bb < a) decided = 1; };
                    switch (b(ph + 0x2BE + (k & 0xFFFF))) {
                    case 0x16: cmp(h(x + 10), h(y + 10)); break;
                    case 0x17: cmp(h(x + 0xE), h(y + 0xE)); break;
                    case 0x18: cmp(h(x + 0x10), h(y + 0x10)); break;
                    case 0x19: cmp(u32(h(x + 0x10)) * 2, u32(h(y + 0x10)) * 2); break;
                    case 0x1B: {
                        s16 dx = s16(h(x + 10) - h(x + 0xC)), dy = s16(h(y + 10) - h(y + 0xC));
                        if (dx < dy) decided = 1, swap = true;
                        else if (dy < dx) decided = 1;
                        break;
                    }
                    case 0x1C: cmp(b(x + 4), b(y + 4)); break;
                    case 0x1D: cmp(b(x + 5), b(y + 5)); break;
                    case 0x1E: cmp(b(x + 2), b(y + 2)); break;
                    case 0x1F:
                        if ((humanIndex(st, h(y)) & 0xFFFF) < (humanIndex(st, h(x)) & 0xFFFF)) decided = 1, swap = true;
                        else decided = 1;
                        break;
                    default: break;
                    }
                    ++k;
                } while (decided == 0 && (k & 0xFFFF) < b(ph + 0x2A9));
                if (swap) swapRows(x, y);
            }
        }
    }
    // 0x4CA52C: rows tied (type 17: points; others: points, goal difference, goals for).
    bool tied(A obj, A x, A y) const {
        if (b(obj + 0x11444) == 0x11) return h(x + 8) == h(y + 8);
        return h(x + 8) == h(y + 8) && s16(h(x + 10) - h(x + 0xC)) == s16(h(y + 10) - h(y + 0xC)) && h(x + 10) == h(y + 10);
    }
    // 0x4CA354: head-to-head wins among tied rows into row +2.
    void headToHead(A obj, A ph) {
        for (u32 i = 0;; ++i) {
            u32 ii = i & 0xFFFF;
            if (int(b(ph)) - 1 <= int(ii)) return;
            u32 cnt = 0;
            for (u32 j = i + 1; (j & 0xFFFF) < b(ph); ++j) {
                if (!tied(obj, ph + ii * 0x12 + 0x62, ph + (j & 0xFFFF) * 0x12 + 0x62)) break;
                ++cnt;
            }
            if (u16(cnt) == 0) continue;
            u32 m = cnt + 1;
            for (u16 x = 0; x < (m & 0xFFFF); ++x) sb(ph + (u32(x) + ii) * 0x12 + 100, 0);
            A rec = d(ph + 0x2A4);
            for (u32 r = 0; (r & 0xFFFF) < h(ph + 0xE); ++r, rec += 0x14) {
                if ((b(rec + 8) & 2) == 0) continue;
                bool hin = false, ain = false;
                for (u32 x = 0; (x & 0xFFFF) < (m & 0xFFFF); ++x)
                    if (h(rec) == h(ph + ((x & 0xFFFF) + ii) * 0x12 + 0x62)) { hin = true; break; }
                for (u32 x = 0; (x & 0xFFFF) < (m & 0xFFFF); ++x)
                    if (h(ph + ((x & 0xFFFF) + ii) * 0x12 + 0x62) == h(rec + 2)) { ain = true; break; }
                if (!hin || !ain) continue;
                for (u32 x = 0; (x & 0xFFFF) < (m & 0xFFFF); ++x) {
                    A rw = ph + ((x & 0xFFFF) + ii) * 0x12 + 0x62;
                    if (h(rec) == h(rw) && b(rec + 7) < b(rec + 6)) sb(rw + 2, b(rw + 2) + 1);
                    else if (h(rec + 2) == h(rw) && b(rec + 7) > b(rec + 6)) sb(rw + 2, b(rw + 2) + 1);
                }
            }
        }
    }
    // 0x4C9F84: sort a phase table (marks cleared; head-to-head pass when criterion 0x1E is listed).
    void sortPhase(A st, A ph) {
        A obj = objOf(st);
        for (u8 i = 0; i < b(ph); ++i) sb(ph + u32(i) * 0x12 + 100, 0);
        sortTable(st, ph);
        for (u32 k = 0; (k & 0xFFFF) < b(ph + 0x2A9); ++k)
            if (b(ph + (k & 0xFFFF) + 0x2BE) == 0x1E) {
                headToHead(obj, ph);
                sortTable(st, ph);
                return;
            }
    }

    // ---- results ----------------------------------------------------------------------------------------
    // 0x4C6350: team strength (pairs at 0x589EA4, default 10).
    u16 strength(u16 team) const {
        for (u32 i = 0; i < 0x118; i += 2)
            if (h(0x589EA4 + i * 2) == team) return h(0x589EA6 + i * 2);
        return 10;
    }
    // 0x4C60F0: CPU result.
    void cpuResult(A obj, A rec) {
        A st = stageOf(obj, h(obj + 0x11448));
        A ph = phase(st, h(st + 0x11E));
        u32 drawBand = 0x14, homeBand = 0x23;
        u16 sh_ = strength(h(rec)), sa = strength(h(rec + 2));
        if (u16(sa - sh_) < 3) homeBand = 0x46, drawBand = 0x32;
        if (isHumanObj(obj, h(rec)) || isHumanObj(obj, h(rec + 2))) drawBand = 0x28, homeBand = 0x3C;
        u32 r = rng(obj) % 100;
        u16 v = u16(rng(obj));
        u8 lo = v & 1;
        if (v > 0xA000) lo = u8(v > 0xF000 ? lo * 2 + 1 : lo * 2);
        u8 hi = u8(lo + 1);
        if (v < 0x1000) ++hi;
        if (v < 0x400) ++hi;
        u16 outcome;
        if (u16(r) < (drawBand & 0xFFFF)) outcome = 1;
        else if (u16(r) > drawBand && u16(r) < homeBand) outcome = 0;
        else outcome = 2;
        if (int(h(ph + 0xE)) - 1 == int(h(ph + 0x10)) && outcome == 1) outcome = u16(r) < 10 ? 0 : 2;
        if (sa < sh_) {
            if (outcome == 0) sb(rec + 6, lo), sb(rec + 7, hi);
            else if (outcome == 1) sb(rec + 6, lo), sb(rec + 7, lo);
            else sb(rec + 6, hi), sb(rec + 7, lo);
        } else {
            if (outcome == 0) sb(rec + 7, lo), sb(rec + 6, hi);
            else if (outcome == 1) sb(rec + 7, lo), sb(rec + 6, lo);
            else sb(rec + 7, hi), sb(rec + 6, lo);
        }
        matchEvents(obj, true);
    }
    // 0x4C646C: scorers, cards and injuries of the current record (CPU: random; edx = 0 only draws).
    void matchEvents(A obj, bool cpu) {
        A st = stageOf(obj, h(obj + 0x11448));
        A rec = st + 0x68D4 + u32(h(st + 0x11C)) * 0x14;
        u16 teams[2] = {h(rec), h(rec + 2)};
        u16 goals[2] = {b(rec + 6), b(rec + 7)};
        if (d(obj + 0x11454) != 0) {
            for (int t = 0; t < 2; ++t) {
                rng(obj);
                for (u16 i = 0; i < goals[t]; ++i) rng(obj);
                rng(obj);
                for (int i = 0; i < 0x19; ++i) rng(obj);
            }
            return;
        }
        for (int t = 0; t < 2; ++t) {
            std::vector<u16> squadIds = squadOf(teams[t]);
            Lineup lu = lineupOf(teams[t]);
            u16 cand[17];
            u32 nc = 0;
            for (u16 slot = 0; slot < 0x11; ++slot)
                if (lu.flag[slot] != 0 && !(slot <= 6)) cand[nc++] = lu.player[slot];
            u16 booked = 0, scorers[64] = {};
            u16 injured = 0, injuryGames = 0;
            u32 injuries = 0;
            u16 rolls[0x19] = {};
            if (cpu) {
                u32 r = rng(obj);
                booked = nc == 0 ? 0 : cand[(r & 0xFFFF) % nc];
                for (u16 i = 0; i < goals[t]; ++i) {
                    u32 g_ = rng(obj);
                    scorers[i] = nc == 0 ? 0 : cand[(g_ & 0xFFFF) % nc];
                }
                u32 x = rng(obj);
                if (u16(x) < 0xCCC) {
                    if (nc != 0) {
                        injured = cand[(x & 0xFFFF) % nc];
                        u32 m = (x & 0xFFFF) % 3;
                        injuryGames = u16(m == 0 ? 1 : m);
                        ++injuries;
                    }
                } else {
                    injured = 0, injuryGames = 0;
                }
                for (int i = 0; i < 0x19; ++i) rolls[i] = u16(rng(obj));
                sd(obj + 0x114F0, rolls[0]);
            }
            for (std::size_t k = 0; k < squadIds.size(); ++k) {
                u16 p = squadIds[k];
                u32 nGoals = 0, yellow = 0, red = 0, inj = 0;
                if (cpu) {
                    if (p == booked) {
                        if (rolls[k] < 0xCCC) red = 1;
                        else yellow = 1;
                    }
                    if (injuries != 0 && injured == p) inj = injuryGames;
                    for (u16 i = 0; i < goals[t]; ++i)
                        if (p == scorers[i]) ++nGoals;
                }
                if (d(obj + 0x11454) == 0 || !teamFlagged(obj, teams[t])) statsUpdate(obj, p, teams[t], u16(nGoals), yellow, red, u8(inj));
            }
        }
    }

    // ---- qualification / pools ---------------------------------------------------------------------------
    // 0x4C60A8: qualification mark of a human team (stage +0x94 + i*4).
    u32 humanMark(A st, u16 team) const {
        for (int i = 0; i <= int(b(st + 8)) - 1; ++i)
            if (h(st + 0x10 + u32(i) * 2) == team) return d(st + 0x94 + u32(i) * 4);
        return 0;
    }
    bool carriedWinner(A obj, u16 team) { // 0x450EC8
        for (u16 s = 0; s < h(obj + 0x11446); ++s)
            if (h(stageOf(obj, s) + 0x120) == team) return true;
        return false;
    }
    bool inObjectList(A obj, u16 team) const { // 0x450F8C
        for (u16 i = 0; i < h(obj + 0x11492); ++i)
            if (team == h(obj + 0x11494 + u32(i) * 2)) return true;
        return false;
    }
    bool inAnyPhase(A obj, u16 team) { // 0x4C8418
        u16 n = h(obj + 0x11446);
        for (u16 s = 0; int(s) <= int(n) - 1; ++s) {
            A st = stageOf(obj, s);
            for (u32 p = 0; int(p & 0xFFFF) <= int(b(st + 0x34C)) - 1; ++p) {
                A ph = phase(st, p & 0xFFFF);
                for (u32 i = 0; int(i & 0xFFFF) <= int(b(ph)) - 1; ++i)
                    if (h(ph + (i & 0xFFFF) * 2 + 0x16) == team) return true;
            }
        }
        return false;
    }
    // 0x450C58: can `team` still be passed by the rank code(s) of a phase rule set (0 = no).
    bool ruleHolds(A st, A ph, u16 team, u8 which) {
        A q = ph + 0x2A8;
        u32 count = which == 0 ? b(q) : which == 1 ? b(ph + 0x2AB) : which == 2 ? (b(ph + 0x2AC) != 0 ? 1u : 0u) : 0u;
        if (!inAnyPhase(objOf(st), team)) return true;
        bool res = true;
        for (u32 k = 0; int(k & 0xFFFF) <= int(count & 0xFFFF) - 1; ++k) {
            u8 code = which == 0 ? b(q + (k & 0xFFFF) + 6) : which == 1 ? b(q + (k & 0xFFFF) + 0x21) : which == 2 ? b(q + 4) : 0;
            if (h(ph + 0xE) == h(ph + 0x10)) {
                u8 saved[0x20 * 0x12];
                std::memcpy(saved, at(ph + 0x62, sizeof saved), sizeof saved);
                sortPhase(st, ph);
                A r = row(ph, rankTeam(ph, code));
                if (h(r) == team) res = false;
                std::memcpy(wat(ph + 0x62, sizeof saved), saved, sizeof saved);
            } else {
                A leader = row(ph, rankTeam(ph, code));
                A me = row(ph, team);
                u32 remaining = u32(b(ph + 1)) * u32(int(b(ph)) - 1) - b(me + 3);
                if (u16(u16(s16(s8(b(ph + 2)))) * remaining + h(me + 8)) < h(leader + 8)) continue;
                res = false;
            }
        }
        return res;
    }
    // 0x450A78: mark a human team whose qualification is settled (stage +0x94).
    void settleHuman(A st, u16 team) {
        A obj = objOf(st);
        if (!isHuman(st, team) || !inObjectList(obj, team)) return;
        if (carriedWinner(obj, team) || humanMark(st, team) != 0) return;
        auto mark = [&] {
            for (int i = 0; i <= int(b(st + 8)) - 1; ++i)
                if (h(st + 0x10 + u32(i) * 2) == team) { sd(st + 0x94 + u32(i) * 4, 1); return; }
        };
        if (!inAnyPhase(obj, team)) {
            for (int i = 0; i <= int(b(st + 8)) - 1; ++i)
                if (h(st + 0x10 + u32(i) * 2) == team) { sd(st + 0x94 + u32(i) * 4, 1); return; }
        }
        if (carriedWinner(obj, team)) return;
        u16 pi = b(st + 0x34C);
        A ph = 0;
        do {
            --pi;
            ph = phase(st, pi);
            bool found = false;
            for (u32 i = 0; (i & 0xFFFF) < b(ph); ++i)
                if (h(ph + (i & 0xFFFF) * 2 + 0x16) == team) {
                    if (b(st + 0x34E) != 2 || b(ph + 0x5B) != 0) found = true;
                    break;
                }
            if (found) break;
        } while (pi != 0);
        bool ok = true;
        if (b(ph + 0x2A8) != 0 && !ruleHolds(st, ph, team, 0)) ok = false;
        if (b(ph + 0x2AB) != 0 && !ruleHolds(st, ph, team, 1)) ok = false;
        if (b(ph + 0x2AC) != 0 && !ruleHolds(st, ph, team, 2)) return;
        if (ok) mark();
    }
    void settleHumans(A obj) { // 0x450994
        for (u16 s = 0; s < h(obj + 0x11446); ++s) {
            A st = stageOf(obj, s);
            for (u32 i = 0; (i & 0xFFFF) < b(st + 8); ++i) settleHuman(st, h(st + (i & 0xFFFF) * 2 + 0x10));
        }
    }
    bool allHumansSettled(A obj) { // 0x4509F4
        bool open = false;
        for (u16 s = 0; s < h(obj + 0x11446); ++s) {
            A st = stageOf(obj, s);
            for (u32 i = 0; (i & 0xFFFF) < b(st + 8); ++i)
                if (humanMark(st, h(st + 0x10 + (i & 0xFFFF) * 2)) == 0) open = true;
        }
        return !open;
    }
    // 0x4C82B4 / 0x4C830C: human teams in the carried list (+0x11380).
    bool carried(A obj, u16 team) const {
        for (u32 i = 0; int(i & 0xFFFF) <= int(h(obj + 0x11440)) - 1; ++i)
            if (h((i & 0xFFFF) * 6 + obj + 0x11380) == team) return true;
        return false;
    }
    int carriedHumans(A obj) {
        int n = 0;
        for (u16 s = 0; int(s) <= int(h(obj + 0x11446)) - 1; ++s) {
            A st = stageOf(obj, s);
            for (u32 i = 0; int(i & 0xFFFF) <= int(b(st + 8)) - 1; ++i)
                if (carried(obj, h(st + 0x10 + (i & 0xFFFF) * 2))) ++n;
        }
        return n;
    }
    // 0x4C8384 / 0x4C83C8: is a human team in the next-stage pool.
    bool humanInPool(A st) const {
        for (u16 i = 0; i < b(st + 8); ++i) {
            u16 team = h(st + 0x10 + u32(i) * 2);
            for (u16 k = 0; k < h(st + 0x1C6); ++k)
                if (h(st + u32(k) * 0xC + 0x1CE) == team) return true;
        }
        return false;
    }
    // 0x4C84E4: flag the human teams' records of `target`.
    void flagHumansIn(A obj, A target) {
        for (u16 s = 0; int(s) <= int(h(obj + 0x11446)) - 1; ++s) {
            A st = stageOf(obj, s);
            for (u32 i = 0; int(i & 0xFFFF) <= int(b(st + 8)) - 1; ++i) flagTeamMatches(target, h(st + 0x10 + (i & 0xFFFF) * 2));
        }
    }
    // 0x4C6B70: next-stage pool from the phases' qualification rules (+0x2A8 entries).
    void buildPool(A st) {
        u8 np = b(st + 0x34C);
        if (b(st + 0x34E) == 2) return;
        sh(st + 0x1C6, 0);
        for (u32 p = 0; int(p & 0xFFFF) <= int(np) - 1; ++p) {
            A ph = phase(st, p & 0xFFFF);
            A q = ph + 0x2A8;
            u8 n = b(q);
            for (u32 k = 0; int(k & 0xFFFF) <= int(n) - 1; ++k) {
                A e = q + (k & 0xFFFF);
                u8 code = b(e + 6);
                u16 t = rankTeam(ph, code);
                A slot = u32(b(st + 0x1C6)) * 0xC + st + 0x1CC;
                sh(st + 0x1C6, u8(b(st + 0x1C6) + 1));
                zero(slot, 0xC);
                sh(slot + 2, t);
                sb(slot + 5, u8(code - 0xE));
                sb(slot, b(e + 0xE) == 0x2F ? u8('}') : u8(b(e + 0xE) + 0xA9));
            }
        }
    }
    void poolFromLeague(A st) { // 0x4C6C88 (type 17, first stage)
        A obj = objOf(st);
        queryLeague(0xE5);
        u32 r = rng(obj);
        for (u32 k = 0; (k & 0xFFFF) < list.size(); ++k) {
            u16 t = list[r & 7];
            A slot = st + u32(h(st + 0x1C6)) * 0xC + 0x1CC;
            sh(st + 0x1C6, u16(h(st + 0x1C6) + 1));
            zero(slot, 0xC);
            sh(slot + 2, t);
            r = (r & 7) + 1;
            sb(slot, u8((k & 0xFFFF) % 6));
        }
    }
    void poolRunnersUp(A st) { // 0x4C6D24 (type 17, second stage: two best second-placed teams)
        Frame fr(*this);
        A tmp = alloc(0x2D0);
        zero(tmp, 0x2D0);
        u32 p = 0;
        for (; (p & 0xFFFF) < b(st + 0x34C); ++p) {
            A ph = phase(st, p & 0xFFFF);
            sh(tmp + 0x16 + (p & 0xFFFF) * 2, rankTeam(ph, 0xF));
            copy(tmp + 0x62 + (p & 0xFFFF) * 0x12, ph + 0x74, 0x12);
        }
        sb(tmp, u8(p));
        sb(tmp + 0xC, 6);
        sb(tmp + 2, 0), sb(tmp + 4, 0), sb(tmp + 3, 0);
        sb(tmp + 0x2A9, 5);
        for (u32 i = 0; i < 5; ++i) sb(tmp + 0x2BE + i, b(0x4C6B60 + i * 2));
        sortPhase(st, tmp);
        for (u8 code = 0xE; code < 0x10; ++code) {
            u16 t = rankTeam(tmp, code);
            A slot = st + 0x1CC + u32(h(st + 0x1C6)) * 0xC;
            sh(st + 0x1C6, u16(h(st + 0x1C6) + 1));
            zero(slot, 0xC);
            sb(slot, '}');
            sh(slot + 2, t);
        }
    }
    void shufflePool(A st) { // 0x4C6E7C
        A obj = objOf(st);
        u32 n = h(st + 0x1C6);
        if (n == 0) return;
        for (int i = 0; i < 0x32; ++i) {
            u32 a = rng(obj) % n;
            u32 bb = (rng(obj) % n) & 0xFFFF;
            u8 t[0xC];
            std::memcpy(t, at(st + 0x1CC + a * 0xC, 0xC), 0xC);
            copy(st + 0x1CC + a * 0xC, st + 0x1CC + bb * 0xC, 0xC);
            std::memcpy(wat(st + 0x1CC + bb * 0xC, 0xC), t, 0xC);
        }
    }
    void seedPool(A st) { // 0x4C6F14: order by rank, then first plays last
        u16 n = h(st + 0x1C6);
        for (u32 i = 0; (i & 0xFFFF) < h(st + 0x1C6); ++i)
            for (u32 j = (i & 0xFFFF) + 1; (j & 0xFFFF) < h(st + 0x1C6); ++j) {
                A x = st + 0x1CC + (i & 0xFFFF) * 0xC, y = st + 0x1CC + (j & 0xFFFF) * 0xC;
                if (b(x + 5) < b(y + 5)) {
                    u8 t[0xC];
                    std::memcpy(t, at(x, 0xC), 0xC);
                    copy(x, y, 0xC);
                    std::memcpy(wat(y, 0xC), t, 0xC);
                }
            }
        u16 ids[32];
        for (u16 i = 0; i < n; ++i) ids[i] = h(st + u32(i) * 0xC + 0x1CE);
        u32 front = 0;
        u8 back = u8(b(st + 0x1C6) - 1);
        u16 w = 0;
        for (u16 i = 0; i < h(st + 0x1C6) / 2; ++i) {
            sh(st + u32(w) * 0xC + 0x1CE, ids[front++]);
            sh(st + 0x1CE + u32(w + 1) * 0xC, ids[back--]);
            w = u16(w + 2);
        }
    }
    void carryWinners(A obj, A st) { // 0x4C7060
        for (u32 p = 0; int(p & 0xFFFF) <= int(b(st + 0x34C)) - 1; ++p) {
            A ph = phase(st, p & 0xFFFF);
            if (b(ph + 0x2AC) == 0) continue;
            u16 t = rankTeam(ph, b(ph + 0x2AC));
            sh(stageOf(obj, b(ph + 0x2AD)) + 0x120, t);
        }
    }

    // ---- cup trees (0x44FEBC) -----------------------------------------------------------------------------
    A phaseList(u8 code, u32 k) const { // 0x44FE2C
        switch (code) {
        case 0x3B: return d(0x57F998 + k * 4);
        case 0x3C: return d(0x57F968 + k * 4);
        case 0x3D: return d(0x57F910 + k * 4);
        case 0x3E: return d(0x57F898 + k * 4);
        default: throw std::logic_error("competition engine: cup tree code");
        }
    }
    void flagHumanRecords(A st, A ph) {
        for (u16 i = 0; i < h(ph + 0xE); ++i) {
            A r = d(ph + 0x2A4) + u32(i) * 0x14;
            if (isHuman(st, h(r)) || isHuman(st, h(r + 2))) setUserBit(r, 1);
        }
    }
    u16 tieWinner(A ph) const {
        A r = d(ph + 0x2A4);
        return b(r + 7) < b(r + 6) ? h(r) : h(r + 2);
    }
    void cupTree(A st) {
        A obj = objOf(st);
        A cs = st + 0x34C;
        if (b(st + 0x34E) != 2 || b(cs) == b(st + 0x34D)) return;
        u8 code = b(st + 0x350);
        u8 cur = b(st + 0x11E);
        u8 type = b(obj + 0x11444);
        A pb = d(obj + 0x1137C);
        if (type == 0x10) {
            u8 src, dst;
            switch (code) {
            case ';': src = b(0x57F974 + u32(cur) * 2), dst = b(0x57F980 + u32(cur) * 2); break;
            case '<': src = b(0x57F920 + u32(cur) * 2), dst = b(0x57F93C + u32(cur) * 2); break;
            default: src = b(0x57F8AC + u32(cur) * 2), dst = b(0x57F8CC + u32(cur) * 2); break;
            }
            A curPh = phase(st, cur), other = phase(st, src), target = phase(st, dst);
            if (b(target + 0x5B) != 0 || h(curPh + 0x10) != h(curPh + 0xE)) return;
            sh(target + 0x16, tieWinner(curPh));
            if (h(other + 0x10) != h(other + 0xE)) return;
            sh(target + 0x18, tieWinner(other));
            sortPhase(st, curPh);
            sortPhase(st, other);
            sb(target + 0xC, 2);
            sh(target + 0x16, rankTeam(other, 0xE));
            sh(target + 0x18, rankTeam(curPh, 0xE));
            sb(target + 0xC, 2);
            buildTie(st, dst);
            flagHumanRecords(st, target);
            if (d(obj + 0x11454) != 0) restorePlayed(obj, 0);
            sh(pb + 0x80, b(target + 0x5C));
            sb(cs, b(cs) + 1);
            orderMatches(st, 2);
            return;
        }
        if (type < 0x11 || type > 0x14) return;
        u32 levels;
        switch (u8(code - 0x3A)) {
        case 1: levels = 2; break;
        case 2: levels = 3; break;
        case 3: levels = 4; break;
        case 4: levels = 5; break;
        default: return;
        }
        u32 k = 0;
        for (; (k & 0xFFFF) < levels; ++k) {
            bool found = false;
            for (A l = phaseList(code, k & 0xFFFF); h(l) != 0xFFFF; l += 2)
                if (u16(cur) == h(l)) { found = true; break; }
            if (found) break;
        }
        for (A l = phaseList(code, k & 0xFFFF); h(l) != 0xFFFF; l += 2) {
            A ph = phase(st, h(l));
            if (h(ph + 0xE) != h(ph + 0x10)) return;
        }
        u16 winners[64];
        u32 cnt = 0;
        for (A l = phaseList(code, k & 0xFFFF); h(l) != 0xFFFF; l += 2) {
            A ph = phase(st, h(l));
            sortPhase(st, ph);
            winners[cnt & 0xFFFF] = rankTeam(ph, 0xE);
            ++cnt;
        }
        for (int i = 0; i < 10; ++i) {
            u32 n = cnt & 0xFFFF;
            u32 x = rng(obj) % n, y = rng(obj) % n;
            std::swap(winners[x & 0xFFFF], winners[y & 0xFFFF]);
        }
        A next = phaseList(code, (k + 1) & 0xFFFF);
        advanceDate(obj, 0xE, true); // 0x4C7FF4
        u32 j = 0;
        A target = 0;
        for (A l = next; h(l) != 0xFFFF; l += 2) {
            u8 q = u8(h(l));
            target = phase(st, q);
            sh(target + 0x16, winners[j & 0xFFFF]);
            sh(target + 0x18, winners[(j + 1) & 0xFFFF]);
            sb(target + 0xC, 2);
            buildTie(st, q);
            j += 2;
            sb(cs, b(cs) + 1);
            flagHumanRecords(st, target);
        }
        if (d(obj + 0x11454) != 0) restorePlayed(obj, 0);
        sh(pb + 0x80, b(target + 0x5C));
        orderMatches(st, 2);
    }

    // ---- head-to-head matrices (0x450720) ------------------------------------------------------------------
    void headToHeadMatrix(A obj) {
        A st = stageOf(obj, h(obj + 0x11448));
        u16 p = h(st + 0x11E);
        u8 type = b(obj + 0x11444);
        if (type == 0x14 || b(st + 7) != 0 || !(type == 0x10 || b(st + 0x34E) == 4)) return;
        A rec = st + 0x68D4 + u32(h(st + 0x11C)) * 0x14;
        u16 away = h(rec + 2), home = h(rec);
        u8 hg = b(rec + 6), ag = b(rec + 7);
        u32 n;
        if (type == 0x10) {
            A ph = phase(stageOf(obj, 0), u8(p));
            list.clear();
            for (int i = 0; i < int(b(ph)); ++i) list.push_back(h(ph + 0x16 + u32(i) * 2));
            n = u32(list.size());
        } else {
            list.clear();
            for (int i = 0; i < int(h(kTeamListCount)); ++i) list.push_back(h(kTeamList + u32(i) * 2));
            n = u32(list.size());
        }
        sortListByName();
        u32 ai = 0, hi = 0;
        while (int(ai) <= int(n & 0xFFFF) - 1 && list[ai] != away) ++ai;
        while (int(hi) <= int(n & 0xFFFF) - 1 && list[hi] != home) ++hi;
        A e = ai * 3 + hi * 0x78 + obj;
        auto put = [&](A base) {
            if (b(e + base + 2) != 0) {
                sb(e + base + 0x12C2, 1), sb(e + base + 0x12C0, hg), sb(e + base + 0x12C1, ag);
                return;
            }
            sb(e + base + 2, 1), sb(e + base, hg), sb(e + base + 1, ag);
        };
        if (type == 0x10 && p != 0) put(0x13E4C);
        else put(0x118CC);
    }

    // ---- match day (0x44F6AC .. 0x44FD5C, 0x44F790) -------------------------------------------------------
    void findNext(A obj) { // 0x44F6AC
        u32 best = 0xFFFFFFFF;
        u16 n = h(obj + 0x11446);
        for (u32 s = 0; (s & 0xFFFF) < n; ++s) {
            A st = stageOf(obj, u16(s));
            if (d(st + 0x1AC) != 0) continue;
            u8 np = b(st + 0x34C);
            for (u16 p = 0; p < np; ++p) {
                A ph = st + u32(p) * 0x2D0 + 0xBF4;
                u16 played = h(ph + 0x10);
                if (h(ph + 0xE) == played) continue;
                sh(ph + 0x58, played);
                u16 rid = u16(h(ph + 0x56) + played);
                u32 key = dateKey(st + 0x68D4 + u32(rid) * 0x14);
                if (best <= key) continue;
                sh(obj + 0x11448, u16(s)), sh(st + 0x11E, p), sh(st + 0x11C, rid);
                best = key;
            }
        }
    }
    void checkFinished(A obj) { // 0x44FBA8
        for (u16 s = 0; s < h(obj + 0x11446); ++s)
            if (d(stageOf(obj, s) + 0x1AC) == 0) return;
        sd(obj + 0x163CC, 1);
    }
    void phasesDone(A cs) { // 0x44FC00
        for (u32 p = 0; (p & 0xFFFF) < b(cs); ++p)
            if (h(cs + (p & 0xFFFF) * 0x2D0 + 0x8B6) != h(cs + (p & 0xFFFF) * 0x2D0 + 0x8B8)) return;
        sd(cs + 8, 1);
    }
    // 0x44FC48: next stage of the season (script continues after its 0x28 terminator).
    void nextStage(A st, u16 s) {
        A obj = objOf(st);
        sh(obj + 0x1153E, 0);
        if (d(st + 0x1BC) != 0 && u16(carriedHumans(obj)) == 0) { sd(obj + 0x163CC, 1), sd(st + 0x1BC, 0); return; }
        if (d(st + 0x1C0) != 0 && allHumansSettled(obj)) { sd(obj + 0x163CC, 1), sd(st + 0x1C0, 0); return; }
        restartScript(st, d(st + 0x68C4));
        if (b(obj + 0x11444) != 0x14) shufflePool(st);
        buildStructure(st);
        flagHumansIn(obj, st);
        if (b(obj + 0x11490) == 1 || b(obj + 0x11490) == 2) flagHumansIn(obj, st);
        if (d(obj + 0x11454) == 0) return;
        restorePlayed(obj, s);
    }
    // 0x44FD5C: a record has been played.
    void recordPlayed(A st) {
        A obj = objOf(st);
        A ph = phase(st, h(st + 0x11E));
        A rec = st + 0x68D4 + u32(h(st + 0x11C)) * 0x14;
        sb(rec + 8, b(rec + 8) | 2);
        sh(ph + 0x10, u16(h(ph + 0x10) + 1));
        sh(obj + 0x1144E, u16(h(obj + 0x1144E) + 1));
        sh(st + 0x11A, u16(h(st + 0x11A) + 1)); // 0x450568
        tableAdd(phase(st, h(st + 0x11E)), st + 0x68D4 + u32(h(st + 0x11C)) * 0x14);
        sh(obj + 0x11522, u16(h(obj + 0x11522) + b(rec + 6) + b(rec + 7)));
        sortPhase(st, ph);
        settleHumans(obj);
        if (b(st + 0x34E) == 2) cupTree(st);
    }
    void storedResult(A obj, A pb, A rec) {
        u16 i = h(obj + 0x1148C);
        sh(obj + 0x1148E, u16(h(obj + 0x1148E) + 1));
        sh(obj + 0x1148C, u16(i + 1));
        sb(rec + 6, b(pb + 0x16A + u32(i) * 2));
        sb(rec + 7, b(pb + 0x16B + u32(i) * 2));
    }
    void stopReplayIfCaughtUp(A obj, A pb) {
        if (d(obj + 0x11454) != 0 && h(obj + 0x11524) >= h(pb + 0x9C)) sd(obj + 0x11454, 0);
    }
    // 0x44F790: play records in date order until a human match, the end of a round or of the season.
    void advanceDay(A obj) {
        if (!cupLikeObj(obj) || d(obj + 0x114EC) != 0 || d(obj + 0x163CC) != 0) return;
        A pb = d(obj + 0x1137C);
        u16 pending = h(obj + 0x114E4);
        if (pending != 0) {
            nextStage(stageOf(obj, 0), u16(pending - 1));
            sh(obj + 0x114E4, 0);
        }
        if (d(obj + 0x11454) == 0) sh(obj + 0x1145A, u16(h(obj + 0x1145A) + 1));
        for (;;) {
            findNext(obj);
            u16 s = h(obj + 0x11448);
            A st = stageOf(obj, s);
            A cs = st + 0x34C;
            u16 rid = h(st + 0x11C);
            A rec = st + 0x68D4 + u32(rid) * 0x14;
            u32 user = b(rec + 8) & 1;
            sd(obj, rec);
            u32 key = (u32(s) << 29) + (u32(b(st + 7)) << 25) + (u32(h(st + 0x11E)) << 18) + rid;
            if (key != d(obj + 0x11528)) {
                sd(obj + 0x11528, key);
                sh(obj + 0x11524, u16(h(obj + 0x11524) + 1));
                sh(obj + 0x1153E, u16(h(obj + 0x1153E) + 1));
            }
            bool play = false;
            if (!user) {
                cpuResult(obj, rec);
                play = true;
            } else {
                sd(st + 0x1B0, 1);
                if (d(obj + 0x11454) == 0) setLane(pb, h(obj + 0x1148E), 0);
                if (d(obj + 0x11454) != 0) {
                    u8 v = lane(pb, h(obj + 0x1148E));
                    if (v == 1) {
                        sh(obj + 0x1148E, u16(h(obj + 0x1148E) + 1));
                        cpuResult(obj, rec);
                        play = true;
                    } else if (v == 2) {
                        storedResult(obj, pb, rec);
                        play = true;
                    }
                }
            }
            if (play) {
                stopReplayIfCaughtUp(obj, pb);
                recordPlayed(st);
                headToHeadMatrix(obj);
                stopReplayIfCaughtUp(obj, pb);
            }
            phasesDone(cs);
            if (d(cs + 8) != 0) {
                buildPool(st);
                if (b(obj + 0x11444) == 0x11 && b(st + 7) == 0) poolFromLeague(st);
                if (b(obj + 0x11444) == 0x11 && b(st + 7) == 1) poolRunnersUp(st);
                carryWinners(obj, st);
                if (b(obj + 0x11444) == 0x14) shufflePool(st), seedPool(st);
                if (d(obj + 0x11454) == 0) savePlayed(obj, s);
                sb(st + 7, b(st + 7) + 1);
                if (b(obj + 0x11444) == 0x14) saveDateAdvance(obj);
                if (b(st + 5) == b(st + 7)) sd(st + 0x1AC, 1); // 0x44FBE8
                if (d(st + 0x1AC) == 0) {
                    checkFinished(obj);
                    if (d(obj + 0x163CC) == 0) {
                        if (h(st + 0x19E) == 2 && allHumansSettled(obj)) sd(obj + 0x163CC, 1), sd(st + 0x1C0, 0); // 0x44FD2C
                        sb(st + 0xB, 0);
                        sh(obj + 0x114E4, 1);
                        if (!humanInPool(st)) sd(obj + 0x163CC, 1);
                        if (d(obj + 0x11454) == 0) sd(obj + 0x114EC, 1);
                        return;
                    }
                }
            }
            checkFinished(obj);
            if (user || d(obj + 0x163CC) != 0 || b(st + 0xB) != 0) {
                sb(st + 0xB, 0);
                return;
            }
        }
    }
    // 0x4AAA24 + 0x4AAA00
    void advance(A obj) {
        if (!cupLikeObj(obj)) return;
        if (h(obj + 0x1145A) == 0 && b(obj + 0x11444) == 0x11) {
            A st = stageOf(obj, 0);
            bool playing = false;
            for (u16 i = 0; i < b(st + 8); ++i)
                if (inAnyPhase(obj, h(st + u32(i) * 2 + 0x10))) { playing = true; break; }
            if (!playing) advanceDay(obj), sd(obj + 0x114EC, 0);
        }
        advanceDay(obj);
    }

    // 0x4AB638: play every remaining round of stage 0, then 0x4AAA00.
    void finishRounds(A obj) {
        for (A st = stageOf(obj, 0); b(st + 7) != b(st + 5);) {
            st = stageOf(obj, 0);
            sh(obj + 0x114E4, 1);
            sd(obj + 0x114EC, 0);
            sd(obj + 0x163CC, 0);
            sd(st + 0x1AC, 0);
            advanceDay(obj);
        }
        advance(obj);
    }

    // ---- persistent block (0x4AA3E0, 0x4AA454, 0x4AA4C4, 0x4AA52C) -----------------------------------------
    void savePlayed(A obj, u16 s) {
        A st = stageOf(obj, s);
        A pb = d(obj + 0x1137C);
        u8 round = b(st + 7);
        for (int r = 0x7C0; r >= 0; --r)
            sb(pb + 0x135C + u32(s) * 0x1F04 + u32(round) * 0x7C1 + u32(r), b(st + 0x68D4 + u32(r) * 0x14 + 8) & 1);
    }
    void restorePlayed(A obj, u16 s) {
        A st = stageOf(obj, s);
        A pb = d(obj + 0x1137C);
        u8 round = b(st + 7);
        for (int r = 0x7C0; r >= 0; --r)
            setUserBit(st + 0x68D4 + u32(r) * 0x14, b(pb + 0x135C + u32(s) * 0x1F04 + u32(round) * 0x7C1 + u32(r)));
    }
    void setLane(A pb, u16 i, u8 v) {
        static constexpr u8 masks[4] = {0xFC, 0xF3, 0xCF, 0x3F}; // 0x4A9DA0
        A a = pb + 0x10EC + (i >> 2);
        sb(a, (b(a) & masks[i & 3]) | u8(v << ((i & 3) * 2)));
    }
    u8 lane(A pb, u16 i) const { return u8(b(pb + 0x10EC + (i >> 2)) >> ((i & 3) * 2) & 3); }
    // 0x451184 / 0x4510E4 / 0x451134: team bitmap at persistent block +0x12DD (index in the team list).
    u32 teamListIndex(u16 team) const {
        u32 i = 0;
        while (int(i & 0xFFFF) <= int(h(kTeamListCount)) - 1 && h(kTeamList + (i & 0xFFFF) * 2) != team) ++i;
        return i;
    }
    bool teamFlagged(A obj, u16 team) const {
        u32 i = teamListIndex(team) & 0xFF;
        return (b(d(obj + 0x1137C) + 0x12DD + (i >> 3)) & (1u << (i & 7))) != 0;
    }
    void flagTeam(A obj, u16 team) {
        u32 i = teamListIndex(team) & 0xFF;
        A a = d(obj + 0x1137C) + 0x12DD + (i >> 3);
        sb(a, b(a) | u8(1u << (i & 7)));
    }

    // ---- human match flow ---------------------------------------------------------------------------------
    // 0x4C6440: the human match's lane (value dl) and cursor.
    void laneNext(A obj, u8 v) {
        u16 i = h(obj + 0x1148E);
        setLane(d(obj + 0x1137C), i, v);
        sh(obj + 0x1148E, u16(i + 1));
    }
    // 0x4C6AD0: number of playing line-up players (first 17 entries).
    u32 available(u16 team) {
        Lineup lu = lineupOf(team);
        u32 n = 0;
        for (int i = 0; i < 0x11; ++i)
            if (lu.flag[std::size_t(i)] != 0) ++n;
        return n;
    }
    // 0x4C6A0C: a human side fielding fewer than 7 players loses 0-2 (both: 0-0).
    bool forfeit(A obj, A rec) {
        if (!isHumanObj(obj, h(rec)) && !isHumanObj(obj, h(rec + 2))) return false;
        u32 hn = available(h(rec)) & 0xFF, an = available(h(rec + 2)) & 0xFF;
        if (hn >= 7 && an >= 7) return false;
        if (hn < 7 && an < 7) sb(rec + 6, 0), sb(rec + 7, 0);
        else if (hn < 7) sb(rec + 6, 0), sb(rec + 7, 2);
        else sb(rec + 6, 2), sb(rec + 7, 0);
        laneNext(obj, 2);
        storeScore(obj, b(rec + 6), b(rec + 7));
        matchEvents(obj, false);
        return true;
    }
    // 0x52E600: append a human match score to the persistent block (+0x16A, cursor +0x166).
    void storeScore(A obj, u8 hg, u8 ag) {
        A pb = d(obj + 0x1137C);
        u16 i = h(pb + 0x166);
        sb(pb + 0x16A + u32(i) * 2, hg);
        sb(pb + 0x16B + u32(i) * 2, ag);
        sh(pb + 0x166, u16(i + 1));
    }
    // 0x4C63A8: CPU result for the human match.
    void simulateHuman(A obj) {
        if (d(obj + 0x163CC) != 0) return;
        A st = stageOf(obj, h(obj + 0x11448));
        A rec = st + 0x68D4 + u32(h(st + 0x11C)) * 0x14;
        if (forfeit(obj, rec)) {
            recordPlayed(st);
            headToHeadMatrix(obj);
            return;
        }
        cpuResult(obj, rec);
        recordPlayed(st);
        headToHeadMatrix(obj);
        laneNext(obj, 1);
    }
    u8 roundClass(A obj) { // 0x4AAFA4
        A st = stageOf(obj, h(obj + 0x11448));
        u8 c = u8(b(phase(st, h(st + 0x11E)) + 0x5C) - 0x33);
        static constexpr u8 map[7] = {0, 1, 2, 3, 4, 0, 5};
        return c > 6 ? 0 : map[c];
    }
    // 0x5545A0 in the form 0x554324 uses (no second team): with every other team of stage 0 phase 0 winning all
    // its remaining matches (0x5548B0: (count - 1) * legs - played, points += that * phase +2, played += that) and
    // `team` taking `result` (0 / 1 / 2: points += phase +2 / +3 / +4, played unchanged), the re-sorted table
    // (0x4C9F84) has `team` alone at `place` (0 first; 1 second, also clear of the third with more than 2 teams;
    // 2 last). The rows are restored afterwards.
    bool securedPlace(u16 team, u8 result, u8 place) {
        const A st = stageOf(kObj, 0), ph = phase(st, 0); // 0x4AAD44(obj, 0, 0)
        std::array<u8, 0x20 * 0x12> keep;
        std::copy_n(at(ph + 0x62, u32(keep.size())), keep.size(), keep.begin());
        auto restore = [&] { std::copy(keep.begin(), keep.end(), wat(ph + 0x62, u32(keep.size()))); };
        const u8 n = b(ph);
        for (u32 i = 0; i < n; ++i) {
            const A r = ph + 0x62 + i * 0x12;
            if (h(r) == team || h(r) == 0) continue; // the two named teams (the second is 0 here)
            const std::int32_t rem = (std::int32_t(n) - 1) * std::int32_t(b(ph + 1)) - std::int32_t(b(r + 3));
            sh(r + 8, u32(std::int32_t(h(r + 8)) + rem * std::int8_t(b(ph + 2))));
            sb(r + 3, u32(b(r + 3) + u32(rem)));
        }
        const A t = row(ph, team);
        if (!t) { // shortcut: the exe adds through a null row (0x554663); a team outside the table is never placed
            restore();
            return false;
        }
        if (result <= 2) sh(t + 8, u32(std::int32_t(h(t + 8)) + std::int8_t(b(ph + 2 + result))));
        sortPhase(st, ph);
        const A r0 = ph + 0x62, r1 = r0 + 0x12, r2 = r1 + 0x12;
        bool alone = false;
        if (place == 0) alone = h(r0) == team && h(r1 + 8) != h(r0 + 8);
        else if (place == 1) alone = h(r1) == team && h(r0 + 8) != h(r1 + 8) && (n <= 2 || h(r2 + 8) != h(r1 + 8));
        else if (place == 2) {
            const A last = r0 + (u32(n) - 1) * 0x12, prev = r0 + (u32(n) - 2) * 0x12;
            alone = h(last) == team && h(prev + 8) != h(last + 8);
        }
        restore();
        return alone;
    }
    // 0x4AB5CC: fixtures screen "simulate".
    void simulate(A obj) {
        if (d(obj + 0x114EC) != 0) return;
        A rec = d(obj);
        u8 cls = roundClass(obj);
        if ((b(rec + 8) & 1) == 0) advance(obj);
        if (d(obj + 0x114EC) != 0) return;
        if (structureKind(obj, 0) == 1) {
            if (roundClass(obj) != cls) return;
        }
        simulateHuman(obj);
    }

    // ---- table 8: player season stats (0x587658, 6-byte records sorted by player id) ----------------------
    // record: w0 bits 0..9 team, 10..12 suspension (7 = flag +9), 13..15 goals >> 8; w1 bits 0..7 goals,
    // 8..11 yellow cards, 12..15 red cards; w2 bits 0..1 injury games, 2..15 player id.
    struct Stats { u16 player = 0, team = 0, goals = 0; u8 points = 0, yellow = 0, red = 0, flag = 0, suspended = 0, injured = 0; };
    static u16 w(const std::array<u8, 6>& r, int i) { return u16(r[std::size_t(i) * 2] | r[std::size_t(i) * 2 + 1] << 8); }
    static void setw(std::array<u8, 6>& r, int i, u16 v) { r[std::size_t(i) * 2] = u8(v), r[std::size_t(i) * 2 + 1] = u8(v >> 8); }
    // 0x4A7A84: binary search by player id (the exe's own termination rule).
    int statsFind(u32 id) const {
        int n = int(c.stats.size()), lo = 0, hi = n - 1, mid = hi >> 1, it = 0;
        while (it < n) {
            u32 k = w(c.stats[std::size_t(mid)], 2) >> 2;
            if (k == id) return mid;
            if ((mid == hi || mid == lo) && (n >> 1) <= it) return -1;
            if (id < k) hi = mid, mid = (mid + lo) >> 1;
            else if (k < id) lo = mid, mid = (mid + hi + 1) >> 1;
            ++it;
        }
        return -1;
    }
    // 0x4A8A48 (type 8 key): binary search with insertion position.
    int statsSearch(u32 id, int* pos) const {
        int n = int(c.stats.size()), lo = 0, hi = n - 1, mid = hi >> 1, it = 0;
        int limit = std::min(n >> 1, 0xF);
        if (pos) *pos = 0;
        u32 k = 0;
        while (it < n) {
            k = w(c.stats[std::size_t(mid)], 2) >> 2;
            if (k == id) return mid;
            if ((mid == hi || mid == lo) && (hi == lo || it >= limit)) {
                if (pos) *pos = k < id ? mid + 1 : mid;
                return -1;
            }
            if (k > id) hi = mid, mid = (mid + lo) >> 1;
            else lo = mid, mid = (mid + hi + 1) >> 1;
            ++it;
        }
        return -1;
    }
    int statsInsert(u32 id) { // 0x4A8E0C (capacity 0x1194)
        if (c.stats.size() == 0x1194) return -1;
        int pos = 0, f = statsSearch(id, &pos);
        if (f >= 0) return f;
        c.stats.insert(c.stats.begin() + pos, std::array<u8, 6>{});
        return pos;
    }
    void statsDelete(u32 id) { // 0x4A8D18
        if (c.stats.empty()) return;
        int f = statsSearch(id, nullptr);
        if (f != -1) c.stats.erase(c.stats.begin() + f);
    }
    Stats statsGet(u16 id, int& idx) const { // 0x4A7B10
        Stats s;
        idx = statsFind(id);
        if (idx < 0) { s.player = id; return s; }
        const auto& r = c.stats[std::size_t(idx)];
        u16 w0 = w(r, 0), w1 = w(r, 1), w2 = w(r, 2);
        s.player = u16(w2 >> 2);
        s.team = w0 & 0x3FF;
        s.goals = u16((w0 >> 13) * 0x100 + (w1 & 0xFF));
        u8 hb = u8(w1 >> 8);
        s.points = u8((hb >> 4) * 2 + (hb & 0xF));
        s.yellow = u8((w1 >> 8) & 0xF);
        s.red = u8(w1 >> 12);
        s.flag = ((w0 >> 8) & 0x1C) == 0x1C;
        s.suspended = u8((w0 >> 10) & 7);
        s.injured = u8(w2 & 3);
        return s;
    }
    void statsPut(Stats s, u16 id, int idx) { // 0x4A7C10
        bool any = !(s.goals == 0 && s.yellow == 0 && s.red == 0 && s.flag == 0 && s.suspended == 0 && s.injured == 0);
        if (idx < 0) {
            if (!any) return;
            idx = statsInsert(id);
            if (idx < 0) return;
        } else if (!any) {
            statsDelete(id);
            return;
        }
        auto& r = c.stats[std::size_t(idx)];
        s.goals = std::min<u16>(s.goals, 0x7FF);
        s.yellow = std::min<u8>(s.yellow, 0xF), s.red = std::min<u8>(s.red, 0xF);
        s.suspended = std::min<u8>(s.suspended, 7), s.injured = std::min<u8>(s.injured, 3);
        u16 w0 = u16((w(r, 0) & 0xFC00) | (s.team & 0x3FF));
        u16 w2 = u16((w(r, 2) & 3) | ((id & 0x3FFF) << 2));
        u16 w1 = u16((w(r, 1) & 0xFF00) | (s.goals & 0xFF));
        w1 = u16(w1 & 0x1FFF);
        w0 = u16(w0 | (s.goals >> 8) << 13);
        w1 = u16((w1 & 0xF0FF) | (s.yellow & 0xF) << 8);
        w1 = u16((w1 & 0x0FFF) | s.red << 12);
        u8 susp = s.flag ? 7 : s.suspended;
        w0 = u16((w0 & 0xE3FF) | (susp & 7) << 10);
        w2 = u16((w2 & 0xFFFC) | (s.injured & 3));
        setw(r, 0, w0), setw(r, 1, w1), setw(r, 2, w2);
    }
    // 0x4CA6A8: fold one match into a player's season stats (suspensions per competition type).
    void statsUpdate(A obj, u16 player, u16 team, u16 goals, u32 yellow, u32 red, u8 injury) {
        int idx;
        Stats s = statsGet(player, idx);
        if (s.flag) return;
        s.team = team;
        if (s.suspended != 0 || s.injured != 0) {
            if (s.suspended) --s.suspended;
            if (s.injured) --s.injured;
            statsPut(s, player, idx);
            return;
        }
        s.injured = injury;
        s.goals = u16(s.goals + goals);
        u8 before = s.yellow;
        bool susp = false;
        switch (b(obj + 0x11444)) {
        case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 15: case 0x10: case 0x15:
            susp = red != 0 || yellow == 2;
            break;
        case 0x11: case 0x12: case 0x13: case 0x14:
            susp = yellow == 2 || red != 0;
            if (yellow != 0 && ((before + yellow) & 1) == 0 && before != 0) susp = true;
            break;
        default: break;
        }
        s.yellow = u8(before + yellow);
        s.red = u8(s.red + red);
        s.suspended = susp;
        statsPut(s, player, idx);
    }

    // ---- squads and line-ups (0x4ABD90, 0x524F14) -----------------------------------------------------------
    struct Lineup { std::array<u8, 17> flag{}; std::array<u16, 17> player{}; };
    // 0x524F14 -> 0x52168C. With a tmmng.db record the line-up is block 0 of the saved tactics (tactics.cpp). Default
    // line-up path (no record): block 0 of the
    // line-up = the team's formation (0x592C4C) shrunk to the available players (0x524DD4), entry flags by
    // 0x524C8C, players chosen by 0x5246EC / 0x524630 / 0x5244CC with the slot table 0x592CC4.
    struct Pick { u16 id = 0; u8 overall = 0, pos = 0, s10 = 0, s11 = 0, flag = 0, out = 0, taken = 0, inLineup = 0, slotPos = 0, pref = 0; };
    Lineup lineupOf(u16 team) const {
        Lineup lu;
        auto ti = g.data.teamIndex(team);
        if (ti == std::size_t(-1)) return lu;
        if (findTmmng(g, team)) {
            auto b = buildTacticsBlock(g, ti);
            for (std::size_t e = 0; e < 17; ++e) {
                const std::size_t o = kFormationRecord + kSlotsOffset + e * 6;
                lu.flag[e] = b[o], lu.player[e] = u16(b[o + 4] | b[o + 5] << 8);
            }
            return lu;
        }
        const auto& t = g.data.db.teams[ti];
        bool club = t.isClub;
        u32 formation = (t.raw[5] << 0x11) >> 0x1B; // team unpack 0x4ABD90 +0x6F (w5 bits 10..14)
        u8 f[7];
        std::memcpy(f, at(0x592C4C + formation * 7, 7), 7);
        std::vector<Pick> list;
        int avail = 0;
        for (u16 id : squadOf(team)) { // 0x524890
            Pick pk;
            pk.id = id;
            auto pi = g.data.playerIndex(id);
            if (pi != std::size_t(-1)) {
                const auto& pl = g.data.db.players[pi];
                u32 w0 = pl.raw[0], w4 = pl.raw[4];
                pk.overall = u8(w0 >> 25);
                pk.pos = u8(club ? (w4 << 12) >> 27 : (w4 << 17) >> 27);
                pk.s10 = pl.attributes[10], pk.s11 = pl.attributes[11];
                pk.pref = u8(club ? (w4 << 2) >> 31 : (w4 << 3) >> 31);
            }
            int idx;
            Stats st = statsGet(id, idx);
            pk.flag = st.injured != 0;                          // entry +8
            pk.out = (st.flag != 0 || st.suspended != 0) ? 1 : 0; // entry +9
            if (pk.out == 0 && pk.flag == 0) ++avail;
            list.push_back(pk);
        }
        int deficit = int(f[0] + f[1] + f[2] + f[3] + f[4]) - avail;
        for (int i = 0; i < deficit; ++i) { // 0x524DD4 (block 0 only matters here)
            int line;
            if (f[1] != 0) line = 1;
            else if (f[4] < 2) {
                if (f[3] > 1) line = 3;
                else if (f[2] > 2) line = 2;
                else if (f[4] == 0) line = f[3] ? 3 : f[2] ? 2 : f[0] ? 0 : -1;
                else line = 4;
            } else line = 4;
            if (line >= 0) --f[line];
        }
        // 0x524C8C
        lu.flag = {u8(f[0] != 0), u8(f[1] != 0), u8(f[2] > 3), u8(f[2] > 1), u8(f[2] & 1), u8(f[2] > 1), u8(f[2] > 3),
                   u8(f[3] > 3), u8(f[3] > 1), u8(f[3] & 1), u8(f[3] > 1), u8(f[3] > 3), u8(f[4] > 3), u8(f[4] > 1),
                   u8(f[4] & 1), u8(f[4] > 1), u8(f[4] > 3)};
        if (f[0] + f[1] + f[2] + f[3] + f[4] == 0) return lu;
        // 0x5246EC (mode 1)
        int need = 0;
        for (int e = 0; e < 17; ++e)
            if (lu.flag[std::size_t(e)] && lu.player[std::size_t(e)] == 0) ++need;
        for (auto& pk : list) {
            int fpos = -1;
            for (int e = 0; e < 17; ++e)
                if ((lu.flag[std::size_t(e)] ? lu.player[std::size_t(e)] : 0) == pk.id) { fpos = e; break; }
            pk.inLineup = fpos >= 0;
            pk.taken = (pk.out || pk.flag || fpos >= 0) ? 1 : 0;
            pk.slotPos = pk.pos;
        }
        auto choose = [&](u32 mask) -> int { // 0x5244CC
            std::vector<int> c1, c2;
            for (int i = 0; i < int(list.size()); ++i)
                if (list[std::size_t(i)].taken == 0 && (mask & (1u << (list[std::size_t(i)].slotPos & 0x1F)))) c1.push_back(i);
            if (c1.size() == 1) return c1[0];
            if (c1.empty()) return -1;
            for (int i : c1)
                if (list[std::size_t(i)].pref != 0) c2.push_back(i);
            if (c2.size() == 1) return c2[0];
            if (c2.empty()) c2 = c1;
            int best = c2[0];
            u8 bo = list[std::size_t(best)].overall;
            for (std::size_t k = 1; k < c2.size(); ++k)
                if (bo < list[std::size_t(c2[k])].overall) best = c2[k], bo = list[std::size_t(best)].overall;
            return best;
        };
        auto pass = [&](int p, int assigned) -> int { // 0x524630 (mode 1 masks: row[p + 1])
            if (assigned >= need) return assigned;
            for (int r = 0; r < 17; ++r) {
                A row = 0x592CC4 + u32(r) * 44;
                int e = int(d(row));
                if (lu.flag[std::size_t(e)] == 0 || lu.player[std::size_t(e)] != 0) continue;
                u32 mask = p < 5 ? d(row + u32(p + 1) * 4) : 0xFFFFFFFF;
                int k = choose(mask);
                if (k < 0) continue;
                lu.player[std::size_t(e)] = list[std::size_t(k)].id;
                list[std::size_t(k)].taken = 1;
                list[std::size_t(k)].inLineup = 1;
                if (++assigned >= need) return assigned;
            }
            return assigned;
        };
        int assigned = 0;
        if (need > 0)
            for (int p = 0; p <= 5 && assigned < need; ++p) assigned = pass(p, assigned);
        if (assigned != need) {
            for (auto& pk : list) pk.taken = u8((pk.flag == 0) | pk.out | pk.inLineup);
            for (int p = 0; p < 6 && assigned < need; ++p) assigned = pass(p, assigned);
        }
        return lu;
    }
    std::vector<u16> squadOf(u16 team) const {
        auto i = g.data.teamIndex(team);
        return i == std::size_t(-1) ? std::vector<u16>{} : squad(g, i);
    }


    // ---- Dream League "RANDOMISE" and its replay (0x4ABB24 / 0x4ABCA4) ------------------------------------
    void randomiseGroups(A obj) {
        A pb = d(obj + 0x1137C);
        sh(obj + 0x1152C, u16(h(obj + 0x1152C) + 1));
        u32 groups = b(stageOf(obj, 0) + 0x34C), size = b(phase(stageOf(obj, 0), 0));
        for (u16 i = 0; i < 0x14; ++i) {
            u16 g1 = u16(rng(obj) % (groups & 0xFFFF)), g2 = u16(rng(obj) % (groups & 0xFFFF));
            u32 s1 = rng(obj) % (size & 0xFFFF), s2 = rng(obj) % (size & 0xFFFF);
            A x = phase(stageOf(obj, 0), u8(g1)) + (s1 & 0xFFFF) * 2, y = phase(stageOf(obj, 0), u8(g2)) + (s2 & 0xFFFF) * 2;
            u16 t = h(x + 0x16);
            sh(x + 0x16, h(y + 0x16));
            sh(y + 0x16, t);
        }
        if (d(obj + 0x11454) == 0)
            for (u32 i = 0; i < 6; ++i) sd(pb + 0x68 + i * 4, d(obj + 0x11474 + i * 4));
        collectTeams(obj);
        for (u16 i = 0; i < h(kTeamListCount); ++i) sh(pb + 0x18 + u32(i) * 2, h(kTeamList + u32(i) * 2));
        buildStructure(stageOf(obj, 0));
        flagAllHumanMatches(obj);
        collectTeams(obj);
        if (b(obj + 0x11444) == 0x10) copyGroupsToObject(obj);
    }
    void restoreGroups(A obj) {
        A pb = d(obj + 0x1137C);
        A st = stageOf(obj, 0);
        u32 n = 0;
        for (u32 p = 0; (p & 0xFFFF) < b(st + 0x34C); ++p) {
            A ph = phase(st, p & 0xFFFF);
            for (u16 i = 0; i < b(ph); ++i, ++n) sh(ph + u32(i) * 2 + 0x16, h(pb + 0x18 + (n & 0xFFFF) * 2));
        }
        for (u32 i = 0; i < 6; ++i) sd(obj + i * 4 + 0x11474, d(i * 4 + pb + 0x68));
        buildStructure(stageOf(obj, 0));
        flagAllHumanMatches(obj);
        collectTeams(obj);
        if (b(obj + 0x11444) == 0x10) copyGroupsToObject(obj);
    }

    // ---- persistent block sync (0x4AA010) and restore (0x4AA248) -------------------------------------------
    // 0x4CA8E4: flagged teams (bitmap +0x12DD) in team-list order.
    void flaggedTeams(A obj) {
        list.clear();
        A pb = d(obj + 0x1137C);
        for (u32 i = 0; i < h(kTeamListCount); ++i)
            if (b(pb + 0x12DD + (i >> 3)) & (1u << (i & 7))) list.push_back(h(kTeamList + i * 2));
    }
    // 0x4A746C: season stats of the listed teams' squads: u16 team count, per team {team, mask lo, mask hi}
    // then 3 bytes per masked player {goals lo, goals hi | suspension << 3 | injury << 6, yellow | red << 4}.
    u32 packStats(A dst) {
        u16 header = 0;
        A p = dst + 2;
        for (u16 team : list) {
            std::vector<u16> sq = squadOf(team);
            A teamAt = p;
            header = u16((header & 0xFE00) | (((header & 0x1FF) + 1) & 0x1FF));
            u16 lo = 0, hi = 0;
            p += 6;
            for (std::size_t k = 0; k < sq.size(); ++k) {
                int idx = statsSearch(sq[k], nullptr);
                if (idx < 0) continue;
                if (k < 0x10) lo = u16(lo | 1u << k);
                else hi = u16(hi | 1u << (k - 16));
                const auto& r = c.stats[std::size_t(idx)];
                u16 w0 = w(r, 0), w1 = w(r, 1), w2 = w(r, 2);
                sb(p, w1 & 0xFF);
                sb(p + 1, u8((w0 >> 13) | ((w0 >> 10) & 7) << 3 | (w2 & 3) << 6));
                sb(p + 2, u8(((w1 >> 8) & 0xF) | ((w1 >> 12) & 0xF) << 4));
                p += 3;
            }
            sh(teamAt, team), sh(teamAt + 2, lo), sh(teamAt + 4, hi);
        }
        sh(dst, header);
        u32 size = p - dst;
        if (size & 3) size += 4 - (size & 3);
        return size;
    }
    // 0x4A77C8: restore those stats (records of masked players are created / overwritten).
    void unpackStats(A src) {
        A p = src + 2;
        for (u16 team : list) {
            u16 lo = h(p + 2), hi = h(p + 4);
            p += 6;
            std::vector<u16> sq = squadOf(team);
            for (std::size_t k = 0; k < sq.size(); ++k) {
                u16 mask = k < 0x10 ? lo : hi;
                u32 bit = k < 0x10 ? u32(k) : u32(k - 16);
                if (((1u << bit) & mask) == 0) continue;
                int idx = statsInsert(sq[k]);
                if (idx < 0) continue;
                auto& r = c.stats[std::size_t(idx)];
                u8 b0 = b(p), b1 = b(p + 1), b2 = b(p + 2);
                p += 3;
                u16 w0 = u16((team & 0x3FF) | (b1 & 7) << 13 | ((b1 & 0x3F) >> 3) << 10);
                u16 w1 = u16(b0 | (b2 & 0xF) << 8 | (b2 >> 4) << 12);
                u16 w2 = u16((b1 >> 6) | (sq[k] << 2));
                setw(r, 0, w0), setw(r, 1, w1), setw(r, 2, w2);
            }
        }
    }
    // 0x4A6B04 / 0x4A6C1C: a database table section {u32 count | id << 24, records}. The native state keeps
    // table 5 (xfer.db) only; tables 3, 4, 6 (custom teams / players, tmmng) have no native records yet.
    u32 tableCount(int id) const { return id == 5 ? u32(g.teamManagement.transfers.size()) : 0; }
    u32 dumpTable(int id, A dst) {
        u32 n = tableCount(id);
        sd(dst, (n & 0xFFFFFF) | u32(id & 0x3F) << 24);
        if (id == 5)
            for (u32 i = 0; i < n; ++i) sd(dst + 4 + i * 4, g.teamManagement.transfers[i].pack());
        return n * 4 + 4;
    }
    std::vector<Transfer> loadedTransfers;
    bool transfersLoaded = false;
    void loadTable(int id, A src) {
        u32 n = d(src) & 0xFFFFFF;
        if (id != 5) return; // see dumpTable
        loadedTransfers.clear();
        for (u32 i = 0; i < n; ++i) loadedTransfers.push_back(Transfer::unpack(d(src + 4 + i * 4)));
        transfersLoaded = true;
    }
    void sync(A obj) {
        A pb = d(obj + 0x1137C);
        A st = stageOf(obj, 0);
        sh(pb + 0xA8, h(obj + 0x1152C));
        sh(pb + 0xAA, h(obj + 0x1152E));
        sh(pb + 0x164, h(obj + 0x1145A));
        sb(pb + 0xA6, b(obj + 0x11444));
        sh(pb + 0x168, h(obj + 0x1148E));
        sh(pb + 0x9C, h(obj + 0x11524));
        sh(pb + 0x82, b(st + 7));
        copy(pb + 0xAC, obj + 0x11814, 0xB8);
        sh(pb + 0xA0, tableCount(3));
        sh(pb + 0x9E, tableCount(4));
        sh(pb + 0xA2, tableCount(6));
        sh(pb + 0xA4, tableCount(5));
        u32 off = 0; // 0x4AA010 leaves EDI unset for non-cup types; only cup-like competitions are saved
        if (cupLikeObj(obj) || h(obj + 0x114E6) != 0) {
            for (u32 i = 0; i < h(kTeamListCount); ++i) flagTeam(obj, h(kTeamList + i * 2));
            sd(pb + 0xC, 0);
            std::vector<u16> saved = list;
            flaggedTeams(obj);
            u32 size = packStats(pb + 0x3260);
            list = saved;
            off = (4 - (size & 3)) + size;
        }
        sd(pb + 4, off);
        u32 n = tableCount(6) ? dumpTable(6, pb + 0x3260 + off) : 0;
        off = off + n + (4 - (n & 3));
        sd(pb + 8, off);
        n = tableCount(5) ? dumpTable(5, pb + 0x3260 + off) : 0;
        off = off + n + (4 - (n & 3));
        sd(pb + 0x14, off);
        n = tableCount(4) ? dumpTable(4, pb + 0x3260 + off) : 0;
        off = off + n + (4 - (n & 3));
        sd(pb + 0x10, off);
        if (tableCount(3)) dumpTable(3, pb + 0x3260 + off);
        if (cupLikeObj(obj))
            for (u16 s = 0; s < b(obj + 0x11446); ++s) savePlayed(obj, s);
    }
    void restore(A obj) {
        A pb = d(obj + 0x1137C);
        sd(obj + 0x11454, 1);
        u16 days = h(pb + 0x164);
        sh(obj + 0x1145A, days);
        stageOf(obj, 0);
        sh(obj + 0x1152C, h(pb + 0xA8));
        sh(obj + 0x1152E, h(pb + 0xAA));
        if (h(obj + 0x1152C) != 0) restoreGroups(obj);
        if (h(pb + 0xA2) != 0) loadTable(6, pb + 0x3260 + d(pb + 4));
        if (h(pb + 0xA4) != 0) loadTable(5, pb + 0x3260 + d(pb + 8));
        if (h(pb + 0x9E) != 0) loadTable(4, pb + 0x3260 + d(pb + 0x14));
        if (h(pb + 0xA0) != 0) loadTable(3, pb + 0x3260 + d(pb + 0x10));
        if (!cupLikeObj(obj)) return;
        for (u16 s = 0; int(s) <= int(h(obj + 0x11446)) - 1; ++s) restorePlayed(obj, s);
        u32 i = 0;
        for (; i < days && d(obj + 0x11454) != 0; ++i) advanceDay(obj);
        std::vector<u16> saved = list;
        flaggedTeams(obj);
        unpackStats(pb + 0x3260 + d(pb + 0xC));
        list = saved;
        sd(obj + 0x11454, 0);
        orderMatches(stageOf(obj, 0), 3);
    }
    // 0x4A9E10: rebuild from the persistent block (fromFile: block replaced first; else post-match).
    void rebuild(std::span<const u8> file, bool fromFile, bool abandoned, int homeGoals, int awayGoals, std::span<u8> options) {
        A pb = kPB;
        c.stats.clear(); // 0x4A7390; the custom tables 3..6 are reset too and restored below from the block
        loadedTransfers.clear(), transfersLoaded = true;
        CompetitionSetup s;
        std::memcpy(s.raw.data(), fromFile ? file.data() + 0xAC : at(pb + 0xAC, 0xB8), 0xB8);
        s.raw[0] = fromFile ? 0 : 1;
        u16 keep80 = fromFile ? u16(file[0x80] | file[0x81] << 8) : h(pb + 0x80);
        u16 keep82 = fromFile ? u16(file[0x82] | file[0x83] << 8) : h(pb + 0x82);
        create(s);
        if (!fromFile) sh(pb + 0x82, keep82), sh(pb + 0x80, keep80);
        if (fromFile) std::memcpy(wat(pb, Competition::kPersistSize), file.data(), Competition::kPersistSize);
        if (!fromFile) {
            if (!abandoned) storeScore(kObj, u8(homeGoals), u8(awayGoals)); // 0x52E600
            else sb(kObj + 0x11458, 1), setLane(pb, h(pb + 0x168), 0);
        }
        restore(kObj);
        if (!options.empty()) std::memcpy(options.data(), at(pb + 0x12F4, u32(options.size())), options.size());
        if (cupLikeObj(kObj)) settleHumans(kObj);
    }

    // 0x52E3DC: the human match's player stats (both squads in squad order; absent players get zeros).
    void humanMatchStats(A obj, std::span<const Competition::PlayerMatchStats> stats) {
        if (b(obj + 0x11458) != 0) return;
        u8 type = b(obj + 0x11444);
        if (type == 0 || type == 1 || type == 2) return;
        A st = stageOf(obj, h(obj + 0x11448));
        A rec = st + 0x68D4 + u32(h(st + 0x11C)) * 0x14;
        for (u16 team : {h(rec), h(rec + 2)}) {
            for (u16 p : squadOf(team)) {
                u16 goals = 0;
                u32 yellow = 0, red = 0;
                u8 injury = 0;
                for (const auto& m : stats)
                    if (m.player == p) {
                        goals = m.goals, yellow = m.yellow, red = m.red;
                        if (m.injured) injury = u8(((p + d(obj + 0x114F0)) & 1) + 1);
                        break;
                    }
                statsUpdate(obj, p, team, goals, yellow, red, injury);
            }
        }
    }
    // 0x4A9DA4 (+ 0x52D530 competition part): sync before a human match, lane 2 = played.
    void preMatch(A obj, std::span<const u8> options) {
        A pb = d(obj + 0x1137C);
        std::memcpy(wat(pb + 0x12F4, u32(options.size())), options.data(), options.size());
        sync(obj);
        A st = stageOf(obj, h(obj + 0x11448));
        u8 kind = b(st + 0x34E);
        sb(obj + 0x11458, 0);
        if (kind < 5 || kind > 10) {
            A rec = st + 0x68D4 + u32(h(st + 0x11C)) * 0x14;
            laneNext(obj, 2);
            flagTeam(obj, h(rec));
            flagTeam(obj, h(rec + 2));
        }
    }

    void resetStats() { c.stats.clear(); } // 0x4A7390 -> 0x4A8F3C (count = 0)
};

void Competition::create(const Game& g, const CompetitionSetup& s) {
    CompetitionEngine e(*this, g);
    e.create(s);
    active_ = true;
}

void Competition::advance(const Game& g) {
    CompetitionEngine e(*this, g);
    e.advance(kObj);
}

void Competition::simulateUserMatch(const Game& g) {
    CompetitionEngine e(*this, g);
    e.simulate(kObj);
}

void Competition::continueAfterTable(const Game& g) {
    CompetitionEngine e(*this, g);
    e.sd(kObj + 0x114EC, 0); // standings screen 0x4F15C5
    e.advance(kObj);
}

void Competition::beforeUserMatch(const Game& g) {
    CompetitionEngine e(*this, g);
    e.preMatch(kObj, g.options.raw);
}

void Competition::abandonUserMatch(const Game& g) {
    CompetitionEngine e(*this, g);
    e.rebuild({}, false, true, 0, 0, {});
}

void Competition::afterUserMatch(Game& g, std::uint8_t homeGoals, std::uint8_t awayGoals, std::span<const PlayerMatchStats> stats) {
    CompetitionEngine e(*this, g);
    e.rebuild({}, false, false, homeGoals, awayGoals, {});
    e.humanMatchStats(kObj, stats);
}

std::vector<std::uint8_t> Competition::save(const Game& g) const {
    Competition copy = *this;
    CompetitionEngine e(copy, g);
    std::memcpy(e.wat(kPB + 0x12F4, kOptionsBlockSize), g.options.raw.data(), kOptionsBlockSize);
    e.sync(kObj);
    const auto* p = e.at(kPB, kPersistSize);
    return {p, p + kPersistSize};
}

void Competition::load(Game& g, std::span<const std::uint8_t> persist) {
    if (persist.size() != kPersistSize) throw std::runtime_error("competition: persistent block must be 0x25EE0 bytes");
    std::uint8_t type = persist[0xAC + 1];
    if (!(type >= 4 && type <= 0x15)) throw std::runtime_error("competition: not a season competition");
    // Table 5 (xfer.db) is restored before the replay (0x4AA248 order) so squads match the saved season.
    auto rd32 = [&](std::size_t o) { return std::uint32_t(persist[o] | persist[o + 1] << 8 | persist[o + 2] << 16 | std::uint32_t(persist[o + 3]) << 24); };
    TeamManagementState tm;
    if ((persist[0xA4] | persist[0xA5]) != 0) {
        std::size_t at = 0x3260 + rd32(8);
        std::uint32_t n = rd32(at) & 0xFFFFFF;
        if (at + 4 + std::size_t(n) * 4 > persist.size()) throw std::runtime_error("competition: bad xfer section");
        for (std::uint32_t i = 0; i < n; ++i) tm.transfers.push_back(Transfer::unpack(rd32(at + 4 + i * 4)));
    }
    Game work = g;
    work.teamManagement = tm;
    Competition c;
    CompetitionEngine e(c, work);
    e.rebuild(persist, true, false, 0, 0, work.options.raw);
    c.active_ = true;
    g.teamManagement = std::move(tm);
    g.options = work.options;
    *this = std::move(c);
}

bool Competition::waitingForTable() const { return (object[0x114EC] | object[0x114ED] | object[0x114EE] | object[0x114EF]) != 0; }

bool Competition::finished() const { return active_ && (object[0x163CC] | object[0x163CD] | object[0x163CE] | object[0x163CF]) != 0; }
std::uint8_t Competition::type() const { return object[0x11444]; }

// Front-end queries (stage reads write the stage back-pointer, so they run on a copy).
std::uint8_t Competition::structureKind() const {
    Competition copy = *this;
    Game dummy{};
    CompetitionEngine e(copy, dummy);
    return e.structureKind(kObj, 0);
}
std::uint8_t Competition::roundClass() const {
    Competition copy = *this;
    Game dummy{};
    CompetitionEngine e(copy, dummy);
    return e.roundClass(kObj);
}
bool Competition::humansOut() const { // 0x4509F4 (called through 0x4AAE30)
    Competition copy = *this;
    Game dummy{};
    CompetitionEngine e(copy, dummy);
    for (std::uint16_t s = 0; s < e.h(kObj + 0x11446); ++s) {
        A st = e.stageOf(kObj, s);
        for (std::uint16_t i = 0; i < e.b(st + 8); ++i)
            if (e.humanMark(st, e.h(st + 0x10 + std::uint32_t(i) * 2))) return false;
    }
    return true;
}
void Competition::randomiseGroups(const Game& g) { // EGROUP RND1 -> 0x4EF380 -> 0x4ABB24
    CompetitionEngine e(*this, g);
    e.randomiseGroups(kObj);
}
void Competition::setUserMatch(const Game& g, std::uint16_t index, bool user) { // fixtures CKnn -> 0x4AEFF0 -> 0x4CA620
    CompetitionEngine e(*this, g);
    e.setUserBit(kObj + 4 + 0x68D4 + std::uint32_t(index) * 0x14, user); // stage 0 (0x4C6090 = object +4)
}
bool Competition::trophyCheck(Game& g) { // 0x4AF7C0
    if (g.trophyState == 0 || g.trophyState == 3) return false;
    g.trophyState = 0;
    const auto md = std::uint8_t(g.mode); // 0x63302B
    if (md != 8 && md != 9 && md != 10 && md != 11 && md != 3) return false;
    if (!finished()) return false; // 0x4AA7C8
    CompetitionEngine e(*this, g);
    e.finishRounds(kObj);
    const std::uint16_t champ = e.finalTeam(kObj, 0, 0), runner = e.finalTeam(kObj, 0, 1); // 0x4AAE38 / 0x4AAE98
    const bool champHuman = e.isHumanObj(kObj, champ), runnerHuman = e.isHumanObj(kObj, runner);
    // a human runner-up gets the presentation too in cups (8, 10, Dream League 3) with structure kind 1 (0x4AACAC)
    const bool runnerScene = (md == 8 || md == 10 || md == 3) && e.structureKind(kObj, 0) == 1;
    if (champHuman) g.trophyState = 2, g.trophySide = 0, g.trophyTeam = champ;
    else if (runnerScene && runnerHuman) g.trophyState = 2, g.trophySide = 1, g.trophyTeam = runner;
    else return false;
    // 0x4AAAA8 (side 0x66F917, team 0x66F918)
    const A st = e.stageOf(kObj, 0);
    g.simCompetitionStage = e.b(st + 0x34E) == 4 ? 1 : 8; // 0x52E3C0
    competitionSimMode(g, type());                        // 0x52E280 (0x52E154 0x65EF2C is not a sim input here)
    e.sb(st + 0x34E, 7);
    e.sb(kObj + 0x11444, 0x17);
    e.sh(kObj + 0x114E8, g.trophySide);
    e.sh(kObj + 0x114E6, g.trophyTeam);
    // 0x4AAB07: the team's squad (0x4ABD90) loses its flag / suspension / injury; records with goals or cards stay
    if (const std::size_t ti = g.data.teamIndex(g.trophyTeam); ti != std::size_t(-1))
        for (std::uint16_t id : squad(g, ti)) {
            int idx = 0;
            auto s = e.statsGet(id, idx);
            s.flag = s.suspended = s.injured = 0;
            if (s.goals != 0 || s.yellow != 0 || s.red != 0) e.statsPut(s, id, idx);
        }
    return true;
}

std::uint16_t Competition::randomiseCount() const { return std::uint16_t(object[0x1152C] | object[0x1152D] << 8); }

namespace {
std::uint16_t rd16(const std::vector<std::uint8_t>& m, std::uint32_t o) { return std::uint16_t(m[o] | m[o + 1] << 8); }
std::uint32_t rd32(const std::vector<std::uint8_t>& m, std::uint32_t o) { return rd16(m, o) | std::uint32_t(rd16(m, o + 2)) << 16; }
constexpr std::uint32_t kStage0 = 4; // 0x4C6090 stage 0 = object +4
} // namespace

// Accessors read stage 0 of the object (screens only show the main stage).
std::vector<std::uint16_t> Competition::humanTeams() const {
    std::vector<std::uint16_t> v;
    for (std::uint32_t i = 0; i < object[kStage0 + 8]; ++i) v.push_back(rd16(object, kStage0 + 0x10 + i * 2));
    return v;
}
std::uint8_t Competition::currentPhase() const { return std::uint8_t(rd16(object, kStage0 + 0x11E)); }
std::uint16_t Competition::matchDay() const { return rd16(object, 0x1145A); }
Bracket Competition::bracket(Game& g) { // 0x51B85C (data half; the painter 0x51C24C does the geometry)
    // pair slot -> pair id (0x4AB158: tables 0x587822..0x58785A) and pair id -> phase (0x4AB0C4: 0x5877B0..0x5877E4)
    // per size class [stage +0x350] - 0x3A; other classes give 0.
    static constexpr std::array<std::array<u8, 31>, 5> kSlotPair{{
        {0},
        {0, 2, 1},
        {0, 1, 5, 6, 2, 4, 3},
        {0, 1, 2, 3, 11, 12, 13, 14, 4, 5, 9, 10, 6, 8, 7},
        {0, 1, 2, 3, 4, 5, 6, 7, 23, 24, 25, 26, 27, 28, 29, 30, 8, 9, 10, 11, 19, 20, 21, 22, 12, 13, 17, 18, 14, 16, 15},
    }};
    static constexpr std::array<std::array<u8, 31>, 5> kPairPhase{{
        {0},
        {0, 2, 1},
        {0, 1, 4, 6, 5, 2, 3},
        {0, 1, 2, 3, 8, 9, 12, 14, 13, 10, 11, 4, 5, 6, 7},
        {0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 24, 25, 28, 30, 29, 26, 27, 20, 21, 22, 23, 8, 9, 10, 11, 12, 13, 14, 15},
    }};
    CompetitionEngine e(*this, g);
    const A st = e.stageOf(kObj, 0);
    const bool ko = e.structureKind(kObj, 0) == 1;           // 0x4AACAC
    const u8 raw = u8(e.b(st + 0x350) - 0x3A);
    const u8 cls = ko && raw <= 5 ? raw : 0;                 // 0x4AB058
    Bracket out;
    // brackets per round: 0x592B96 + 6 * cls rows 2^cls, 2^(cls-1), ..., 1
    const int rounds = cls + 1;                              // 0x592B90 + cls
    // one 0x14-byte match record per leg; a later leg's teams are swapped (+6 goals belong to the leg-1 away team)
    auto fill = [&](BracketTie& t, A rec, int leg) {
        if (leg == 0) {
            t.home = e.h(rec), t.away = e.h(rec + 2);
            t.homeHuman = e.isHumanObj(kObj, u16(t.home)), t.awayHuman = e.isHumanObj(kObj, u16(t.away)); // 0x4AAF6C
        }
        const bool played = e.b(rec + 8) & 2;
        (leg ? t.awayScore : t.homeScore)[leg] = played ? e.b(rec + 6) : -1;
        (leg ? t.homeScore : t.awayScore)[leg] = played ? e.b(rec + 7) : -1;
    };
    int slot = 0;
    for (int r = 0; r < rounds; ++r) {
        auto& ties = out.rounds.emplace_back(std::size_t(ko ? 1 << (cls - r) : 16)); // non-knockout stages: 16 brackets
        for (int i = 0; i < int(ties.size()); ++i) {
            BracketTie& t = ties[std::size_t(i)];
            if (!ko) { // 0x51BA9E: phase i, its first two records
                const A ph = CompetitionEngine::phase(st, u32(i));
                // shortcut: the exe dereferences an unused phase's null record pointer; such phases stay undrawn
                if (e.d(ph + 0x2A4) == 0) continue;
                for (int l = 0; l < 2; ++l) fill(t, e.d(ph + 0x2A4) + u32(l) * 0x14, l);
                continue;
            }
            const u8 pair = raw <= 4 ? kSlotPair[raw][std::size_t(slot)] : 0;
            ++slot;
            const A ph = CompetitionEngine::phase(st, raw <= 4 ? kPairPhase[raw][pair] : 0u);
            if (e.b(ph + 0x5B) == 0) continue; // 0x4AB1EC: not drawn yet (home / away -1)
            // legs from phase +0xE (0x4AB23C); the exe's entry has room for two (a third would overwrite +0xC / +0x1C)
            const int legs = std::min<int>(e.h(ph + 0xE), 2);
            for (int l = 0; l < legs; ++l) fill(t, e.d(ph + 0x2A4) + u32(l) * 0x14, l); // 0x4AB264 -> 0x4AADC0
        }
    }
    if (finished() && e.structureKind(kObj, 0) != 2) { // 0x51BFD4
        e.finishRounds(kObj);
        out.winner = e.finalTeam(kObj, 0, 0);
        out.winnerHuman = e.isHumanObj(kObj, u16(out.winner));
    }
    return out;
}

CompetitionMatch Competition::match(std::uint16_t index) const { // record layout as unpacked by 0x4AF34C
    std::uint32_t r = kStage0 + 0x68D4 + std::uint32_t(index) * 0x14;
    CompetitionMatch m;
    m.index = index;
    m.home = rd16(object, r), m.away = rd16(object, r + 2);
    m.homeGoals = object[r + 6], m.awayGoals = object[r + 7];
    m.user = object[r + 8] & 1, m.played = object[r + 8] >> 1 & 1;
    m.minutes = std::uint8_t(object[r + 8] >> 2);
    m.phase = object[r + 0xB] & 0x3F, m.light = object[r + 0xB] >> 6;
    m.day = std::uint8_t((object[r + 9] << 1 & 0xFF) >> 3), m.year = object[r + 9] & 3;
    m.month = std::uint8_t(rd16(object, r + 4) >> 12);
    m.weekday = object[r + 0xA] >> 5, m.kickoff = object[r + 0xA] & 0x1F;
    return m;
}
const CompetitionMatch* Competition::currentMatch() const { // 0x4AAD78: stage(+0x11448) record +0x11C (one stage fits)
    static thread_local CompetitionMatch cur;
    if (!active_) return nullptr;
    cur = match(rd16(object, kStage0 + 0x11C));
    return &cur;
}
std::array<std::uint16_t, 2> Competition::matchTeamIds() const { // 0x52D530 (0x52D55E..0x52DC38)
    const std::uint8_t kind = object[kStage0 + 0x34E];
    std::array<std::uint16_t, 2> ids{};
    if (kind >= 5 && kind <= 10) { // 0x52D5AE: 0x4C6090(obj, 0) +0x10 / +0x12
        ids = {rd16(object, kStage0 + 0x10), rd16(object, kStage0 + 0x12)};
        if (kind == 8) ids[1] = ids[0]; // 0x52D5D8
    } else { // 0x52DBF6: stage + 0x68D4 + 0x14 * [+0x11C]
        const std::uint32_t r = kStage0 + 0x68D4 + std::uint32_t(rd16(object, kStage0 + 0x11C)) * 0x14;
        ids = {rd16(object, r), rd16(object, r + 2)};
    }
    if (const std::uint16_t t = rd16(object, 0x114E6)) ids = {t, t}; // 0x52DC2F
    return ids;
}
void Competition::matchIntroGlobals(Game& g, MatchSetup& setup) const {
    Competition copy = *this; // stage reads write the stage back-pointer
    CompetitionEngine e(copy, g);
    const u8 type = e.b(kObj + 0x11444);
    const A st = e.stageOf(kObj, e.h(kObj + 0x11448)); // 0x52D549
    const u8 kind = e.b(st + 0x34E);
    const bool fixed = kind >= 5 && kind <= 10; // 0x52D59E / 0x52DBCE: teams from stage 0 (+0x10 / +0x12), no record
    const auto ids = matchTeamIds();
    // the current record (0x52DC21: stage + 0x68D4 + 0x14 * [+0x11C]) and the phase 0x52D57D / 0x52D5C5
    A rec = st + 0x68D4 + u32(e.h(st + 0x11C)) * 0x14;
    const A ph = CompetitionEngine::phase(st, fixed ? 0 : e.h(st + 0x11E));
    // 0x52D760..0x52D7A9: 0x65EF4C bit 1 when a team's rival (team buffer +0x48 = FCDB t6 bits 11..21) is the other
    g.simIntroEf4c &= ~2;
    for (int s = 0; s < 2; ++s)
        if (const std::size_t ti = g.data.teamIndex(ids[std::size_t(s)]); ti != std::size_t(-1) && g.data.db.teams[ti].rivalTeamId == ids[std::size_t(1 - s)])
            g.simIntroEf4c |= 2;
    auto& options = setup.options;
    options.tieBreak = kind == 5 ? 3 : 0; // match decider 0x65EEEC (0x52D7F9, 0x52DDC9)
    if (!fixed) {
        setup.timeOfDay = e.b(rec + 0xB) >> 6; // 0x52D7E5: 0x65EF10 from the fixture
        // 0x52D85C: only the last fixture of a phase uses its script's decider code.
        const auto played = e.h(ph + 0x10), count = e.h(ph + 0xE);
        if (played == count - 1) {
            switch (e.b(ph + 0x2C4)) {
            case 0x21: options.tieBreak = 1; break;
            case 0x23: options.tieBreak = 2; break;
            case 0x22:
                options.tieBreak = 4;
                rec -= 0x14; // 0x52D89D: reverse the first leg's sides; the intro also uses its date.
                options.firstLegGoals[0] = e.b(rec + 7);
                options.firstLegGoals[1] = e.b(rec + 6);
                break;
            }
        }
    }
    // 0x52D8B6 .. 0x52D955 (table 0x52D4A0): setup +0xC0 = the phase's team count, flag 0x200 = the team's last
    // league match ((count - 1) * legs - 1 played); types 16..20 and the rest clear the flag (0x52DED5)
    for (int s = 0; s < 2; ++s) {
        std::uint16_t& f = g.simSetupFlags[std::size_t(s)];
        if ((type >= 4 && type <= 15) || type == 21) {
            g.simSetupC0[std::size_t(s)] = e.b(ph);
            const A r = e.row(ph, ids[std::size_t(s)]); // shortcut: absent (the exe reads a null row): no flag
            const bool last = r && std::int32_t(e.b(r + 3)) == std::int32_t(std::uint16_t((e.b(ph) - 1) * e.b(ph + 1))) - 1;
            f = std::uint16_t(last ? f | 0x200 : f & ~0x200);
        } else f &= std::uint16_t(~0x200);
    }
    // 0x52E154: types 4..15 -> 0x65EF2C (table 0x52E114), 17 / 18 / 19 -> 0x65EF30 = 0 / 1 / 2
    static constexpr std::int8_t kRow[12] = {0, 9, 1, 4, 3, 6, 11, 5, 2, 7, 8, 10};
    if (type >= 4 && type <= 15) g.simIntroEf2c = kRow[type - 4];
    else if (type >= 17 && type <= 19) g.simLeagueResult = type - 17;
    // 0x52D98E (table 0x52D4E8) -> 0x65EF34; 0x52E388: round class 1..5 -> 4..8
    auto late = [&] {
        // shortcut: round class 0 returns the caller's stale DL (0x52E3A2); kept as the previous value here
        if (const u8 c = e.roundClass(kObj); c >= 1 && c <= 5) g.simCompetitionStage = c + 3;
    };
    if ((type >= 4 && type <= 15) || type == 21) g.simCompetitionStage = 1;
    else if (type == 16 || type == 20) { if (kind == 1) g.simCompetitionStage = 1; else if (kind == 2) late(); } // 0x52DFD3
    else if (type == 17) { if (kind == 1) g.simCompetitionStage = 1; else if (kind == 2) late(); else if (kind == 3) g.simCompetitionStage = 0; } // 0x52DF45
    else if (type == 18 || type == 19) { if (kind == 2) late(); } // 0x52DF89 / 0x52DFAE
    if (type >= 4 && type <= 0x15 && e.h(kObj + 0x1148E) == 0) g.simIntroEf48 = g.simCompetitionStage; // 0x52D9B0 (0x4AAC74)
    // 0x52D9CF: stage kind < 2 -> 2; 2 / 3 -> current phase (+0x11E) word +0x10 != 0; else 2
    g.simIntroEf38 = kind == 2 || kind == 3 ? (e.h(CompetitionEngine::phase(st, e.h(st + 0x11E)) + 0x10) != 0 ? 1 : 0) : 2;
    // 0x52D9E8..0x52DABE / 0x52E034..0x52E0B0: 0x65EF3C = 0 / 2 / 1 when the record has the date of the first /
    // last match of stage 0 in date order (0x4AB2A4; byte +9 bits 2..6, word +4 bits 12..15, byte +9 bits 0..1)
    if (!fixed) {
        const u16 count = e.h(e.stageOf(kObj, 0) + 0x1CA); // 0x4AB290
        auto dated = [&](u16 i) { const A s0 = e.stageOf(kObj, 0); return s0 + 0x68D4 + u32(e.h(s0 + 0x103E8 + u32(i) * 2)) * 0x14; };
        auto sameDate = [&](A a, A b) {
            return ((e.b(a + 9) & 0x7F) >> 2) == ((e.b(b + 9) & 0x7F) >> 2) && (e.h(a + 4) >> 12) == (e.h(b + 4) >> 12) && (e.b(a + 9) & 3) == (e.b(b + 9) & 3);
        };
        g.simIntroEf3c = sameDate(rec, dated(0)) ? 0 : sameDate(rec, dated(u16(count - 1))) ? 2 : 1;
    }
    // 0x52DB63 -> 0x554324 (types 4..15, 21): setup flags bits 0..8 per side for the current fixture's team
    // (0x4AAD78 record +0 / +2): alone first after a win / loss / draw (bits 0 / 1 / 2), alone last (3 / 4 / 5),
    // alone second (6 / 7 / 8), the others winning all their remaining matches (0x5545A0)
    if ((type >= 4 && type <= 15) || type == 21) {
        const A cs = e.stageOf(kObj, e.h(kObj + 0x11448));
        const A cur = cs + 0x68D4 + u32(e.h(cs + 0x11C)) * 0x14;
        static constexpr u8 kCheck[9][2] = {{0, 0}, {2, 0}, {1, 0}, {0, 2}, {2, 2}, {1, 2}, {0, 1}, {2, 1}, {1, 1}}; // result, place
        for (int s = 0; s < 2; ++s) {
            const u16 team = e.h(cur + u32(s) * 2);
            std::uint16_t f = std::uint16_t(g.simSetupFlags[std::size_t(s)] & ~0x1FF);
            for (int bit = 0; bit < 9; ++bit)
                if (e.securedPlace(team, kCheck[bit][0], kCheck[bit][1])) f = std::uint16_t(f | 1u << bit);
            g.simSetupFlags[std::size_t(s)] = f;
        }
    }
}
std::vector<CompetitionMatch> Competition::matchesInDateOrder() const { // stage +0x103E8, count +0x1CA (0x4C9C48)
    std::vector<CompetitionMatch> v;
    for (std::uint32_t i = 0; i < rd16(object, kStage0 + 0x1CA); ++i) v.push_back(match(rd16(object, kStage0 + 0x103E8 + i * 2)));
    return v;
}
std::vector<CompetitionPhase> Competition::phases() const { // phase records 0x2D0 bytes at stage +0xBF4 (0x4AAD44)
    std::vector<CompetitionPhase> out;
    for (std::uint32_t p = 0; p < object[kStage0 + 0x34C]; ++p) {
        std::uint32_t ph = kStage0 + 0xBF4 + p * 0x2D0;
        CompetitionPhase c;
        c.index = std::uint8_t(p);
        c.teamCount = object[ph], c.legs = object[ph + 1];
        c.pointsWin = object[ph + 2], c.pointsDraw = object[ph + 3], c.pointsLoss = object[ph + 4];
        c.code = object[ph + 0x5C];
        c.knockout = rd32(object, ph + 8) != 0;
        c.matchCount = rd16(object, ph + 0xE);
        for (std::uint32_t t = 0; t < c.teamCount; ++t) c.teams.push_back(rd16(object, ph + 0x16 + t * 2));
        for (std::uint32_t t = 0; t < c.teamCount; ++t) { // rows +0x62 + i*0x12 (painter 0x4F1D28 field order)
            std::uint32_t r = ph + 0x62 + t * 0x12;
            CompetitionRow row;
            row.team = rd16(object, r), row.mark = object[r + 2], row.played = object[r + 3], row.won = object[r + 4];
            row.wonAway = object[r + 5], row.lost = object[r + 6], row.drawn = object[r + 7];
            row.points = std::int16_t(rd16(object, r + 8));
            row.goalsFor = rd16(object, r + 0xA), row.goalsAgainst = rd16(object, r + 0xC);
            row.homeGoals = rd16(object, r + 0xE), row.awayGoals = rd16(object, r + 0x10);
            c.table.push_back(row);
        }
        for (std::uint16_t i = 0; i < c.matchCount; ++i) {
            c.matches.push_back(match(std::uint16_t(rd16(object, ph + 0x56) + i)));
            c.playedCount = std::uint16_t(c.playedCount + c.matches.back().played);
        }
        out.push_back(std::move(c));
    }
    return out;
}
std::vector<PlayerSeasonStats> Competition::playerStats() const { // table 8 records, unpacked as 0x4A7B10
    std::vector<PlayerSeasonStats> v;
    for (const auto& r : stats) {
        auto w = [&](int i) { return std::uint16_t(r[std::size_t(i * 2)] | r[std::size_t(i * 2 + 1)] << 8); };
        PlayerSeasonStats s;
        s.player = std::uint16_t(w(2) >> 2), s.team = w(0) & 0x3FF;
        s.goals = std::uint16_t((w(0) >> 13) * 0x100 + (w(1) & 0xFF));
        s.yellow = std::uint8_t(w(1) >> 8 & 0xF), s.redCards = std::uint8_t(w(1) >> 12);
        s.suspended = std::uint8_t(w(0) >> 10 & 7), s.injuryGames = std::uint8_t(w(2) & 3), s.injured = s.injuryGames != 0;
        v.push_back(s);
    }
    return v;
}
PlayerSeasonStats Competition::playerStats(std::uint16_t player) const {
    for (const auto& s : playerStats())
        if (s.player == player) return s;
    return {.player = player};
}

Competition::ResultsTable Competition::resultsTable(const Game& g, int group) const {
    Competition copy = *this; // stage reads write the stage back-pointer
    CompetitionEngine e(copy, g);
    ResultsTable t;
    const bool dream = e.b(kObj + 0x11444) == 0x10;
    // 0x4AB2DC: 2 in the Dream League, else phase 0's byte +1 / 2 (at least 1)
    t.legs = dream ? 2 : std::max(1, e.b(CompetitionEngine::phase(e.stageOf(kObj, 0), 0) + 1) / 2);
    // 0x4AB31C: league 0xC5's team count / 2 in the Dream League, else the stage list count (0x4CA8A4)
    e.list.clear();
    if (dream) t.count = int(e.queryLeague(0xC5) / 2);
    else t.count = e.h(0x65A176);
    e.list.clear();
    if (dream) // 0x4AB7E0: the group's 10 team slots
        for (u32 i = 0; i < 10; ++i) e.list.push_back(e.h(kObj + 0x114F8 + u32(group) * 0x14 + i * 2));
    else // 0x4CA8A4
        for (u32 i = 0; i < e.h(0x65A176); ++i) e.list.push_back(e.h(0x65A178 + i * 2));
    e.sortListByName();
    for (int r = 0; r < t.count; ++r) {
        const u16 team = std::size_t(r) < e.list.size() ? e.list[std::size_t(r)] : 0;
        t.teams.push_back(team);
        t.human.push_back(e.isHumanObj(kObj, team));
    }
    for (int leg = 0; leg < t.legs; ++leg) {
        const u32 k = u32(leg + (dream ? 2 * group : 0));
        for (int r = 0; r < t.count; ++r)
            for (int c = 0; c < t.count; ++c) {
                const A cell = kObj + 0x118CC + k * 0x12C0 + u32(c) * 0x78 + u32(r) * 3;
                t.cells.push_back({e.b(cell + 2) != 0, e.b(cell), e.b(cell + 1)});
            }
    }
    return t;
}

std::vector<std::uint16_t> Competition::chartPlayers(const Game& g, int team, bool dreamLeague, bool cards) const {
    Competition copy = *this;
    CompetitionEngine e(copy, g);
    std::vector<u16> ids;
    auto addSquad = [&](u16 t) { for (u16 p : e.squadOf(t)) ids.push_back(p); }; // record +0x8A count, +0x8C ids
    if (team >= 0) addSquad(u16(team)); // 0x520DCC
    else if (dreamLeague) { // 0x520D58(0xC5): sub-leagues recursively, else each team's squad
        e.queryLeague(0xC5);
        const auto teams = e.list;
        for (u16 t : teams) addSquad(t);
    } else // 0x4CA7D8: the stage list 0x65A176
        for (u32 i = 0; i < e.h(0x65A176); ++i) addSquad(e.h(0x65A178 + i * 2));
    // 0x4A9098 (table 8 type, binary search 0x4A8A48 by player id)
    auto key = [&](u16 id) -> int {
        const auto s = playerStats(id);
        if (std::ranges::none_of(stats, [&](const auto& r) { return std::uint16_t((r[4] | r[5] << 8) >> 2) == id; })) return 0;
        return cards ? -(int(s.yellow) + 2 * int(s.redCards)) : -int(s.goals);
    };
    // 0x4A943C(list, lo, hi, field): pivot = middle element's key; ascending
    auto sort = [&](auto& self, int lo, int hi) -> void {
        while (lo < hi) {
            const int pivot = key(ids[std::size_t((lo + hi) >> 1)]);
            int i = lo, j = hi;
            while (j >= i) {
                while (key(ids[std::size_t(i)]) < pivot && i < hi) ++i;
                while (key(ids[std::size_t(j)]) > pivot && j > lo) --j;
                if (j >= i) std::swap(ids[std::size_t(i)], ids[std::size_t(j)]), --j, ++i;
            }
            if (j > lo) self(self, lo, j);
            lo = i;
        }
    };
    if (!ids.empty()) sort(sort, 0, int(ids.size()) - 1);
    return ids;
}

std::vector<std::uint16_t> Competition::chartTeams(const Game& g, bool dreamLeague) const {
    Competition copy = *this;
    CompetitionEngine e(copy, g);
    if (dreamLeague) e.queryLeague(0xC5);
    else {
        e.list.clear();
        for (u32 i = 0; i < e.h(0x65A176); ++i) e.list.push_back(e.h(0x65A178 + i * 2));
    }
    e.sortListByName();
    return e.list;
}

bool Competition::isHuman(const Game& g, std::uint16_t team) const {
    Competition copy = *this;
    CompetitionEngine e(copy, g);
    return e.isHumanObj(kObj, team);
}

} // namespace f99::gameplay
