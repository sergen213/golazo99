#pragma once
// Commentary detectors that the exe runs inside the simulation (Kick_execute 0x4D0A17, player states,
// Ball_takePossession, Match_onFoul, the per-frame service 0x46A7DC from Sim_frame 0x4552F8): the
// action-history ring 0x666FE8, the kick detector tree 0x4D54F8 with its deferred check 0x6672C0, the
// touch detectors 0x4D6054 / 0x4D61BC, the possession tracker 0x46A9C4 / 0x4D9968, the player statistics
// table 0x667044 and the delayed-callback queue 0x6673E4. Speech, crowd events and the audio frame are called
// synchronously through CommentarySink in exe order; the detectors and the audio engine draw from the one
// rand stream 0x49715C (World::rand2). Player references are player ids (-1 = null pointer).
#include <array>
#include <cstdint>

namespace f99::sim {

struct World;

// 0x49715C: six-word add-with-carry generator, state 0x586860..0x586874 (seed 0x4971C2). Same algorithm
// as f99::audio::Rand49715c; the World owns the stream so sim-side draws and audio draws stay in exe order.
struct Rand49715c {
    std::array<std::uint32_t, 6> s{};
    static Rand49715c seeded(std::uint32_t seed) { // 0x4971C2
        constexpr std::uint32_t k[6] = {0xF22D0E56, 0x96041893, 0x3DF3B646, 0x40DDE76D, 0x97327AE1, 0xD1A9FBE7};
        Rand49715c r;
        std::uint32_t a = seed;
        for (int i = 0; i < 6; ++i) r.s[std::size_t(i)] = a += k[i];
        return r;
    }
    std::uint32_t next() { // 0x49715C
        std::uint64_t t = std::uint64_t(s[5]) + s[4];
        std::uint32_t a = s[4] = std::uint32_t(t);
        for (int i = 3; i >= 1; --i)
            t = std::uint64_t(a) + s[std::size_t(i)] + (t >> 32), a = s[std::size_t(i)] = std::uint32_t(t);
        t = std::uint64_t(a) + s[0] + (t >> 32), a = std::uint32_t(t);
        if (++s[5] == 0 && ++s[4] == 0 && ++s[3] == 0 && ++s[2] == 0 && ++s[1] == 0) ++a;
        return s[0] = a;
    }
};

struct ActionRingEntry {
    std::uint16_t kind = 0;   // u16 0x666FE8 + 8*i
    std::uint16_t pad = 0;    // never written by the exe
    std::int32_t player = -1; // player pointer 0x666FEC + 8*i
};

// Delayed-callback node (0x14 bytes, pool *0x6673E4): next, prev, start frame, gap, callback.
struct CommentaryNode {
    std::int32_t next = -1, prev = -1; // node pointers -> pool index (-1 null)
    std::int32_t time = 0, gap = 0;
    std::uint32_t fn = 0;              // exe callback address
};

struct CommentaryState {
    std::array<ActionRingEntry, 5> ring{}; // 0x666FE8 action history (oracle rows per entry, gen_layout.py)
    std::uint16_t ringIndex = 0;           // 0x667010 newest entry
    std::uint16_t pad012 = 0;
    std::uint8_t f014 = 0;                 // 0x667014 (1 at match load; no traced reader)
    std::uint8_t ringFresh = 0;            // 0x667015 cleared by every ring write
    std::uint16_t pad016 = 0;
    std::int32_t maxApex = 0;              // 0x667018 highest ball apex / height seen (0x46A8D0)
    std::int32_t looseFrames = 0;          // 0x66701C frames without a holder (0 while the ball is high)
    std::int32_t looseFlag = 0;            // 0x667020
    std::uint8_t zone = 0;                 // 0x667024 ball zone 0..7 (0x46A914)
    std::uint8_t pad025[3] = {};
    std::int32_t zoneX = 0;                // 0x667028 halfWidth/2
    std::int32_t zoneZ = 0;                // 0x66702C halfLength/2
    std::int32_t zoneZ4 = 0;               // 0x667030 halfLength/4
    std::int32_t zoneZ34 = 0;              // 0x667034 halfLength*3/4
    std::uint16_t periodTh[3] = {};        // 0x667038 duration/4, /2, *3/4 (0x46A790)
    std::uint16_t periodClass = 0;         // 0x66703E 0..3 by elapsed time, 4 shoot-out (0x46A850)
    std::int32_t heldFrames = 0;           // 0x667040 frames with a holder
    // 0x667044 + team*0x114 + squad*0xC (0x46AB24): [0] / [1] rating points, [2] flag set by 0x4D90D8;
    // row 22 = 0x66714C team block (cleared by 0x46A6B4, no traced writer).
    std::int32_t stats[2][23][3] = {};     // 0x667044
    std::int32_t trackHolder = -1;         // 0x66726C holder seen last by 0x46A9C4
    std::int32_t lastDribbler = -1;        // 0x667270 last player named by the run detector 0x4D9968
    // 0x667274 is MatchState::skillPlayer.
    std::int32_t f278 = 0;                 // 0x667278
    std::int32_t f27c = 0;                 // 0x66727C
    std::int32_t f280 = 0;                 // 0x667280
    std::int32_t f284 = 0;                 // 0x667284
    std::int32_t runFrames = 0;            // 0x667288 frames of the current forward run (0x4D9968)
    std::int32_t f28c = 0;                 // 0x66728C
    std::uint8_t f290 = 0;                 // 0x667290
    std::uint8_t pad291[3] = {};
    std::int32_t kicker = -1;              // 0x667294 last kicker (0x4D54F8)
    std::int32_t prevKicker = -1;          // 0x667298
    std::int32_t aim[3] = {};              // 0x66729C kick end point; [1] is a never-written stack word in the exe
    std::int32_t kickPos[3] = {};          // 0x6672A8 kicker posI at the kick
    std::int32_t reach = 0;                // 0x6672B4 power/2 -+ 0x30
    std::int32_t pendingStart = 0;         // 0x6672B8 deferred check: frame armed / last tried
    std::int32_t pendingGap = 0;           // 0x6672BC frames between tries (2 * sim frames)
    std::uint32_t pending = 0;             // 0x6672C0 deferred check (exe address, 0 = none)
    std::int32_t laneX0 = 0;               // 0x6672C4 shot lane (0x4D5DF0)
    std::int32_t laneX1 = 0;               // 0x6672C8
    std::int32_t laneZ1 = 0;               // 0x6672CC
    std::int32_t laneZ0 = 0;               // 0x6672D0
    std::uint8_t kickKind = 0;             // 0x6672D4
    std::uint8_t pad2d5[3] = {};
    // Tackle / foul report (0x4D6A40 starts it, 0x4D6BA0 speaks it).
    std::int32_t tkTouch = 0;              // 0x6672D8 tackle anim with contact flag (0x4D6AE4)
    std::uint8_t tkStage = 0;              // 0x6672DC 0 missed, 1 fell, 2 foul, 3 injury (0x4D6AAC)
    std::uint8_t pad2dd[3] = {};
    std::int32_t tkFoul = 0;               // 0x6672E0 tackle row class 2 (0x4D6AD0)
    std::uint8_t tkWin = 0;                // 0x6672E4 ball won 1 poked / 2 taken (0x4D6ADC)
    std::uint8_t pad2e5[3] = {};
    std::int32_t tkInjured = 0;            // 0x6672E8 victim already injured at the start
    std::uint8_t tkRef = 0;                // 0x6672EC referee verdict (0x4D6AF0, first one kept)
    std::uint8_t tkCall = 0;               // 0x6672ED foul decision: 0 none, card + 1 (0x4D6B00)
    std::uint16_t pad2ee = 0;
    std::int32_t tkBusy = 0;               // 0x6672F0 report pending (blocks a new 0x4D6A40)
    std::int32_t tkBooked = 0;             // 0x6672F4 second booking
    std::uint8_t tkFouls = 0;              // 0x6672F8 fouls with stage >= 2 this match
    std::uint8_t pad2f9[3] = {};
    std::int32_t tkLastSaid = 0;           // 0x6672FC totalFrames of the last report
    std::int32_t tkPlayer = -1;            // 0x667300 tackler
    std::int32_t tkVictim = -1;            // 0x667304 tackled player
    std::int32_t f308 = 0;                 // 0x667308 commentary ducked (score-line speech 0x4806EC clears it)
    std::int32_t f30c = 0;                 // 0x66730C
    std::int32_t f310 = 0;                 // 0x667310
    std::int32_t f314 = 0;                 // 0x667314
    std::int32_t f318 = 0;                 // 0x667318 1 when 0x4D6BA0 left a decided foul unsaid (no reader)
    std::int32_t subLinePlayer = -1;       // 0x66731C substitute awaiting the delayed substitution line
    std::int32_t f320 = 0;                 // 0x667320 set-piece goal from distance (read by the camera, 0x4698A7)
    std::uint8_t f32c = 0;                 // 0x66732C 3 = shoot-out decided at 0x4D50E0 (no reader)
    std::uint8_t pad32d[3] = {};
    std::int32_t f334 = 0;                 // 0x667334
    std::int32_t f33c = 0;                 // 0x66733C rand2 % 0x169 + 0xF0 at match load
    std::int32_t f340 = 0;                 // 0x667340 rand2 % 0xB5 + 0xB4 at match load
    std::int32_t f368 = 0;                 // 0x667368
    std::int32_t f39c = 0;                 // 0x66739C crowd possession-jump latch (0x4A19D8 sets, 0x505188 clears)
    std::uint16_t timer58f864 = 0;         // 0x58F864 Rng & 0xF (0x46A704)
    std::uint16_t contestStage = 0;        // 0x58B674 run-past-defender stage (0x4D9C48)
    std::int32_t contestDefender = -1;     // 0x58B670
    std::int32_t saveLine = 0;             // 0x58B66C last keeper-touch report said the saves-count line
    // Delayed-callback queue (pool 0x6673E4 of 5 nodes, free stack 0x6673E8 with a null sentinel at [0],
    // stack pointer 0x6673EC, list head 0x6673F0). Heap pointers in the exe: not oracle-mapped.
    std::array<CommentaryNode, 5> nodes{};
    std::int32_t freeStack[6] = {-1, -1, -1, -1, -1, -1};
    std::int32_t freeSp = 0;
    std::int32_t head = -1;
};

// Synchronous calls from the sim detectors into the commentary/audio engine, in exe order. A null
// World::commentarySink makes every call a no-op (lastGroup 0, call 1).
class CommentarySink {
public:
    virtual ~CommentarySink() = default;
    virtual void attach(World&) {} // SimRunner, before Match_init: the World whose rand2/commentary the sink uses
    virtual void clear() = 0;                                      // 0x503FB8 drop the candidates
    virtual void candidate(int group, int follow, int player) = 0; // 0x503FEC (EAX, EDX, EBX)
    virtual void pick() = 0;                                       // 0x504128 say one candidate
    virtual void say(int group, int player) = 0;                   // 0x5042F8 (EAX, EDX)
    virtual void crowdEvent(int e) = 0;                            // 0x4A2BC4 (EDX is overwritten unread)
    virtual void nameCarrier(int player) = 0;                      // 0x505268
    virtual int lastGroup() = 0;                                   // u16 0x667354 last speech group
    virtual int candidateCount() { return 0; }                     // u8 0x667344 candidates since clear()
    virtual void frame() = 0;                                      // 0x4A16E0
    // Audio-side exe functions the sim calls by address, with EAX = player id (-1 none) where it has one:
    // 0x4806EC / 0x48082C score-line and clock speech (0x504FE4), 0x4803E0 shoot-out kick, the period-end
    // table 0x46B010 (0x46C5B8), match init 0x46A704, match load 0x46A4F4 and period start 0x46A760 (after the sim's own resets:
    // the Director resets its globals of 0x46A534 / 0x504F54 there), and queue callbacks the sim does not own
    // (0x46C7DC, 0x4805A8...). Returns EAX (queue callbacks: 0 = keep).
    virtual int call(std::uint32_t fn, int player) = 0;
};

// Hooks (exe call sites in the comments of commentary.cpp).
void Commentary_matchLoad(World& w);             // 0x46A4F4 (Match_run 0x40A4A1)
void Commentary_matchInit(World& w);             // 0x46A704 (Match_init 0x454847)
void Commentary_periodInit(World& w);            // 0x46A760 (Match_startPeriod 0x454CC2)
void Commentary_periodEnd(World& w);             // 0x46A7D4 (period-end sequence 0x472482)
void Commentary_frame(World& w);                 // 0x46A7DC (Sim_frame 0x4552F8)
void Commentary_kick(World& w, int pid, int kind); // 0x4D54F8 (Kick_execute 0x4D0A17)
void Commentary_firstTouch(World& w, int pid);   // 0x4D6054 (0x53FCA9)
void Commentary_touch(World& w, int pid);        // 0x4D61BC (0x53FF2F)
void Commentary_ringWrite(World& w, int pid, int kind); // 0x505084
void Commentary_ringAppend(World& w, int pid);   // 0x505188
void Commentary_4D4400(World& w, int pid);      // 0x4D4400 (0x53694A): ring kind 7
void Commentary_4D458C(World& w, int pid);      // 0x4D458C (0x537F8C): ring kind 6
void Commentary_4D539C(World& w, int pid);      // 0x4D539C (0x537A45): ring kind 5
void Commentary_foul(World& w, int pid);        // 0x4D45A0 (0x473730): ring kind 8
void Commentary_schedule(World& w, std::uint32_t fn, int gap); // 0x46AC74
void Commentary_ringClear(World& w);             // 0x504FBC (kick-off State180 0x535E29, send-off 0x47361F)
// CommentarySink::call (1 with no sink) for audio functions called from sim code (0x46C4E4 at 0x535E24...).
int Commentary_audioCall(World& w, std::uint32_t fn, int pid = -1);
// Tackle / foul report chain (state tk* above).
void Commentary_4D6A40(World& w, int tackler, int victim); // 0x534281, 0x5349EE
void Commentary_4D6AAC(World& w, int stage);    // 0x471D7E.., 0x5355F4, 0x5356A2, 0x535734
void Commentary_4D6AD0(World& w);               // 0x5356B2
void Commentary_4D6ADC(World& w, int won);      // 0x5352D1, 0x535337
void Commentary_4D6AF0(World& w, int verdict);  // Rules_registerFoul / Rules_resolveFoul
void Commentary_4D6B00(World& w, int call);     // Rules_resolveFoul 0x471A27 / 0x471A91
void Commentary_4D6BA0(World& w);               // 0x53442A, 0x53514E, 0x5351E0
void Commentary_4D9D20(World& w);               // script sound 30 (0x463122)
void Commentary_4D90D8(World& w, int pid);      // 0x453519 wall player: stats [2] flag
void Commentary_4D444C(World& w, int pid);      // 0x53782D free-kick taker line
void Commentary_4D53B0(World& w, int pid);      // 0x538356 goal-kick line
void Commentary_4D5250(World& w, int pid);      // 0x452FCA.. set-piece taker cue
void Commentary_4D4624(World& w);               // 0x475CDE ball over a line / shot ended
void Commentary_woodwork(World& w, int which);  // 1 post 0x4D930C (0x4759F4), 2 bar 0x4D9564 (0x475A3B)
void Commentary_4D9150(World& w, int keeper);   // 0x484E24, 0x4BF6A1 keeper parried a shot
void Commentary_4D7218(World& w, int keeper, int kind, int flag); // keeper touch (0x5390D9, 0x53A59B, 0x53AE24..)
void Commentary_480570(World& w, int player); // 0x472052 substitution (player = the one walking off)
void Commentary_4D7FE8(World& w, int keeper, int scorer); // goal (0x47122A, 0x4718E9; keeper of the conceding team)

} // namespace f99::sim
