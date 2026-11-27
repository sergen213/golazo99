#pragma once
// In-match audio director reconstructed from FIFA99.EXE v1.1 (see docs/MATCH_AUDIO.md): the AIAUD
// commentary rules (0x5042F8 family), the speech player and its name stitching (0x434980), crowd
// excitement (0x4A1AF8) and crowd events, ball/whistle sounds. Input is the simulation's event
// stream (f99/sim/events.hpp) plus a small state snapshot; output is a timeline of audio cues in
// sim frames (60 Hz, DAT_0065F1D4) that a Player turns into f99_audio voices, live or offline.
#include "f99/audio/rand.hpp"
#include "f99/formats/bnk.hpp"
#include "f99/formats/crd.hpp"
#include "f99/formats/schl.hpp"
#include "f99/formats/speech.hpp"
#include "f99/sim/events.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace f99::audio {
class Mixer;
}

namespace f99::audio::match {

inline constexpr int kGroups = 1100;    // 0x44C speech groups the AIAUD library tracks
inline constexpr std::uint16_t kNoFollow = 0x8000;
inline constexpr std::uint32_t kFps = 60; // sim frames per second

// Speech, name, crowd and SFX data of an original install (DATA/AUDIO, DATA/CMN/AIAUD).
struct AudioData {
    using Bytes = std::shared_ptr<const std::vector<std::uint8_t>>;
    formats::SpeechInf inf;
    Bytes speech, players, teams, stitched;            // .STR files (empty in synthetic tests)
    formats::SpeechOffIndex playersOff, teamsOff, stitchedOff;
    std::vector<std::uint8_t> audsfx;                  // AUDSFX.W, loaded over 0x58F688 by 0x46A38C
    Bytes game, plrs, crowdBnk;                        // SFXS/GAME0x.BNK, PLRS0x.BNK, CRWD/CROWD.BNK
    std::optional<formats::Bnk> gameBnk, plrsBnk, crowdBank;
    std::optional<formats::Crd> crowdCrd;
    // DATA/AUDIO/CHANTS: lowercase 8-char bank names in directory order (0x4320B8 findfirst "*.bnk", <= 300),
    // CHANT.EAM (the MIDx sequence every chant bank plays, 0x4326B0). Banks are read when a chant starts.
    std::filesystem::path chantDir;
    std::vector<std::string> chantBanks;
    Bytes chantEam;
    // DATA/AUDIO/CRWD crowd sequences (loader 0x4331A8): CMIDI.BNK patches (SND bank 0x62BF9C), MIDx sequences of
    // CRWD.BIG (0x62BFA0: nested archive per crowd event 0..15) and COMO.BIG (0x62BFA4, index 16 here).
    Bytes cmidi, crwdBig, comoBig;
    std::optional<formats::Bnk> cmidiBnk;
    std::vector<std::vector<std::span<const std::uint8_t>>> crowdSeqs; // into crwdBig / comoBig
    // Duration of untimed fragments (synthetic data without .STR files).
    std::uint32_t fallbackFrames = 60;

    // `gameDir` contains DATA/. 0x433D0C: GAME00 for pitch surface 0x65EED4 0/1 else GAME01 (`gameSet`);
    // PLRS01 when a rand 0x49715C draw is even, else PLRS00 (`plrsSet`).
    static AudioData load(const std::filesystem::path& gameDir, int gameSet = 0, int plrsSet = 0);
    [[nodiscard]] std::uint32_t variants(int group) const; // Speech callback 0x434F18
    [[nodiscard]] std::uint8_t streamFlags(int group, int variant) const;
};

enum class Src : std::uint8_t { Phrase, TeamName, PlayerName, Stitched };
const char* srcName(Src s);

// One commentary fragment of the speech queue (node 0x62C1F4 pool, filled by 0x434F30..0x434FB0).
struct Fragment {
    Src src = Src::Phrase;
    std::uint32_t id = 0;   // Phrase: SPEECH.STR stream; TeamName: FCDB team id; Player/Stitched: FCDB player id
    std::uint8_t clip = 0;  // TEAMS.OFF clip (0..4) or PLAYERS.OFF clip (0..1)
    std::int32_t group = -1, variant = -1;
};

// CrowdStart: SNDcrowdstart volume `value` (0..127) of the crowd mixer (0x433030 -> 0x49CEBC).
enum class Cue : std::uint8_t { Speech, SpeechStop, Crowd, CrowdEvent, Duck, Sfx, Whistle, ChantStart, ChantVolume, ChantStop, CrowdSeq, CrowdStart };
const char* cueName(Cue c);

struct Entry {
    std::uint32_t frame = 0;    // start, sim frames
    Cue cue = Cue::Speech;
    std::uint32_t frames = 0;   // duration (Speech; Duck: fade-in frames)
    Fragment frag;              // Speech
    std::int32_t value = 0;     // Crowd: level 0..100; CrowdEvent: event 0..15; Duck: crowd cut %;
                                // Sfx/Whistle: bank patch
    std::uint8_t bank = 0;      // Sfx: 0 GAME0x, 1 PLRS0x
    float gain = 1, pan = 0;    // Sfx
    std::string why;            // exe routine that produced the cue
    bool cancelled = false;     // Speech flushed by an interrupting phrase before it started
    // Chant cues (0x4326B0): `chant` = request id, `tick` = SND timer 0x65FAA4 (100 Hz) of the call;
    // ChantStart: `name` = CHANTS bank; ChantVolume: SNDseqautovol 0x49AC60 target `value` (-1..127) over
    // `frames` timer ticks.
    std::int32_t chant = -1;
    std::uint32_t tick = 0;
    std::string name;
    // CrowdSeq (0x432D9C): sequence `chant` of AudioData::crowdSeqs[bank] on CMIDI.BNK, started at SND tick `tick`
    // at volume 0 and SNDseqautovol'd to `value` over `frames` (0x10) ticks.
};

inline constexpr std::uint32_t kSndHz = 100; // SND timer 0x65FAA4 and MIDx sequencer tick (0x45D510(100))
inline constexpr std::uint32_t sndTick(std::uint32_t frame) { return frame * kSndHz / kFps; }

// Sequence volume of the SND sequencer: seq slot +0x10 (16.16 current), +0x14 step, +0x18 target.
struct SeqVolume {
    std::int32_t cur = 0, step = 0, target = 0;
    void autovol(std::int32_t ticks, std::int32_t vol) { // SNDseqautovol 0x49AC60 (time <= 0 -> 1)
        target = vol << 16;
        step = (target - cur) / std::max<std::int32_t>(1, ticks);
    }
    bool tick() { // 0x49BBD4, once per sequencer tick while step != 0; false = fell below 0, seq stopped (0x49C890)
        cur += step;
        if (step >= 0 ? cur >= target : cur <= target) step = 0, cur = target;
        return cur >= 0;
    }
    [[nodiscard]] int level() const { return cur >> 16; }
};

// Lineups of the two teams in FCDB ids (Speech_loadNames 0x4341C8 / 0x434390 read the same).
struct Teams {
    std::array<std::uint32_t, 2> team{};
    std::array<std::uint32_t, 2> league{};  // FCDB league id per side (0x48D610: the selection's league)
    std::array<std::uint32_t, 22> player{}; // sim player id t*11+i -> FCDB player id (0 = none)
};

// Director input: a sim event with the world values the exe detectors read at that point.
struct MatchEvent {
    sim::SimEvent ev;
    std::int32_t ballX = 0, ballY = 0, ballZ = 0; // ball posI (0x669148)
    std::int32_t ballSpeed = 0;     // 16.16, 0x668460
    std::int32_t apexHeight = 0;    // 0x668470
    std::int32_t shotDistance = 0;  // goal: shooter -> goal octagonal distance (0x4D7FE8 local_18)
    std::int32_t shotLateral = 0;   // goal: |x| of the shot (local_30)
    std::int32_t kickPower = 0;     // kicks: player +0x198 kick power (0x4A2F20)
    std::int32_t outcome = -1;      // Save/Catch: keeper outcome code 0..10 (0x4D7218 EDX)
    std::int32_t slot = -1;         // ev.player's formation slot (player +0x008, 0 = goalkeeper; 0x505188)
};

// AIAUD rule of a speech group (exe table 0x58E984; AUDSPC.WB layout).
struct Rule { std::uint8_t cooldownClass = 0, mode = 0, percent = 0; };
Rule rule(int group);
std::uint32_t cooldownFrames(int cls); // 0x503EF0
// Every group constant the detectors request (for data validation).
std::span<const int> requestedGroups();

struct Options {
    std::uint32_t seed = 1;         // without `rand`: the stream is seeded 0x4971C2(seed << 25) [no front-end history]
    // State of the exe's rand 0x49715C when the match audio starts loading (after 0x433D0C's draw).
    std::optional<Rand49715c::State> rand;
    bool chants = true;             // 0x40A600: no chant init in training (game mode 0x65EEC8 == 1)
    std::int32_t halfWidth = 1800, halfLength = 2760; // 0x65F368 / 0x65F36C (75 x 115 yd)
    bool cupFinalAltClips = false;  // DAT_0065EF40 (0x52D530): TEAMS.OFF clips 2/3 and group remap
    bool cupFinalAltGroups = false; // DAT_0065EF44 (0x52D530): alternate group set (0x504648)
    std::int32_t sfxVolume = 80;    // options +0x1E (default 0x50) -> audio channels 0, 1, 2 via 0x43AFA4
    std::int32_t gameMode = 0;      // 0x65EEC8 (player shouts 0x4A171C skip modes 1 and 3)
};

// The commentary state machine of the AIAUD library (0x5042F8 .. 0x505268) plus the game-side
// speech player (0x434980). Pure: produces timeline entries, no audio API.
class Director {
public:
    Director(const AudioData& data, Teams teams, Options opt = {});

    // Advances to `frame` (non-decreasing) and processes one event raised at that frame.
    void onEvent(const MatchEvent& e);
    // World values the crowd mode machine / chants read each frame (phase 0x65F22C, ball posI 0x669148,
    // ball flags 0x669250, period type 0x65F220).
    // Possession: holder 0x669254 / previous 0x669258 (-1 none), holder is a keeper (+0x008 == 0), holder's
    // (posI.z >= 0) equals his team's side (+0xDC vs team +0x004, 0x4A1B29), goal marker still in the ball
    // forecast (stamp 0x669070, 0x4760B4).
    struct Live {
        int phase = 0; std::int32_t ballX = 0, ballZ = 0; std::uint32_t ballFlags = 0; std::int32_t periodType = 0;
        int possessor = -1, prevPossessor = -1; bool possKeeper = false, possSide = false, goalAhead = false;
    };
    // Per-tick update (crowd ramps, chants, ambience, deferred speech); call at least once per sim tick.
    // Without `live` the phase / ball tracked from events are used.
    void update(std::uint32_t frame);
    void update(std::uint32_t frame, const Live& live);

    [[nodiscard]] const std::vector<Entry>& timeline() const { return timeline_; }
    [[nodiscard]] std::uint32_t speechBusyUntil() const { return speechEnd_; }
    [[nodiscard]] int crowdLevel() const { return level_ >> 16; }
    // The rand 0x49715C stream after the match audio (the front end continues from it).
    [[nodiscard]] const Rand49715c::State& randState() const { return rng_.state(); }

    // ---- AIAUD primitives (public for rule tests) ----
    enum class Check : std::uint8_t { Ok = 0, NoVariants = 1, Refused = 3 };
    Check check(int group);                             // 0x5044CC (draws rand like the exe)
    bool say(int group, int pid = -1);                  // 0x5042F8: rule-checked request
    void candidate(int group, std::uint16_t follow, int pid = -1); // 0x503FEC
    void pick();                                        // 0x504128
    void clearCandidates() { cand_.clear(); }           // 0x503FB8
    bool sayFallback(int group);                        // 0x50459C
    bool sayName(int pid, int kind);                    // 0x434A04: 0/1 name clip, 2 stitched
    [[nodiscard]] int remap(int group) const;           // 0x504648
    [[nodiscard]] std::uint32_t lastPlayed(int group) const { return groups_[group].last; }
    [[nodiscard]] std::uint16_t playCount(int group) const { return groups_[group].count; }
    void setFrame(std::uint32_t frame);

private:
    struct GroupState { std::uint32_t last = 0; std::uint16_t count = 0; std::uint8_t cursor = 0; };
    struct Cand { std::uint16_t group, follow; int pid; };

    std::uint32_t rnd(std::uint32_t n) { return n ? rng_.next() % n : 0; } // rand 0x49715C (unsigned div)
    int variant(int group);                             // 0x4A11C0 permutation walk
    bool playGroup(int group, int variant, int pid, std::uint8_t mode); // Speech_playGroup 0x434980
    bool enqueue(const std::vector<Fragment>& frags, std::uint8_t mode, const char* why);
    void playCandidate(const Cand& c);                  // 0x504234
    std::uint32_t fragmentFrames(const Fragment& f) const;
    void duck();                                        // 0x4A38F8 -> 0x43506C
    void crowdRamp(std::int32_t target16, std::int32_t frames); // 0x4A1F00
    void crowdEvent(int code);                          // 0x4A2BC4
    void ballSound(int kind, const MatchEvent& e);      // 0x4A2818
    void whistle(int patch, const char* why);           // 0x4A273C
    void crowdFn();                                     // 0x6673A4: 0x4A1954 / 0x4A19A4 / 0x4A19D8 per mode
    void crowdExcitement();                             // 0x4A1AF8
    void crowdCallback();                               // 0x6673C4: 0x4A2598 / 0x4A2624 / 0x4A2680 per mode
    void crowdSfx(int raw);                             // p4 0x432F88: random COMO.BIG sequence
    void crowdSeq(int group, int raw);                  // 0x432D9C
    void shout();                                       // 0x4A171C
    void crowdJump();                                   // 0x4A19D8 possession jump
    bool preRoar(int exc);                              // 0x4A1CE4
    void ringWrite(int pid, int kind, int slot);        // 0x505084 (kind -1: append only, 0x505188)
    [[nodiscard]] bool ringHas(int pid, int kind) const; // 0x50510C(1, pid, kind)
    // chants
    void initChants();                                  // 0x431F78 patterns + 0x4320B8 bank lists
    void setCrowdMode(int mode);                        // 0x4A12D8 setters (chant part)
    void chantUpdate(const Live& l);                    // 0x4A18F8 + chant callback 0x6673B4
    void chantTrigger(std::uint32_t hold);              // 0x4A2374
    bool chantRequest(int type, std::uint32_t fadeIn, std::uint32_t fadeOut, std::uint32_t hold, int vol); // 0x4323B8
    void chantFade(std::uint32_t frames);               // 0x432580
    void chantService();                                // 0x4326A0 (0x43279C load + 0x4326B0)
    std::uint32_t sfxRange(std::size_t lo);             // AUDSFX u32 [lo], [lo+4]: lo + rand % (hi - lo + 1)
    void emit(Entry e) { e.frame = frame_; timeline_.push_back(std::move(e)); }
    [[nodiscard]] int teamOf(int pid) const { return pid < 0 ? -1 : pid / 11; }
    [[nodiscard]] std::uint32_t fcdb(int pid) const { return pid >= 0 && pid < 22 ? teams_.player[std::size_t(pid)] : 0; }

    // detectors
    void goal(const MatchEvent& e);                     // 0x4D7FE8 / 0x4A2CD4
    bool goalName(int pid);                             // 0x4D9000
    void keeper(const MatchEvent& e, int code);         // 0x4D7218
    void foul(const MatchEvent& e);                     // 0x4D9D20
    void woodwork(const MatchEvent& e, bool bar);       // 0x4D930C / 0x4D9564
    void possession(const MatchEvent& e);               // 0x505268
    void kick(const MatchEvent& e);                     // 0x4A2F20

    const AudioData& data_;
    Teams teams_;
    Options opt_;
    Rand49715c rng_;
    std::uint32_t frame_ = 0;
    std::vector<Entry> timeline_;

    std::array<GroupState, kGroups> groups_{};
    std::vector<std::uint8_t> perm_;                    // 0x6673DC
    std::vector<Cand> cand_;                            // 0x66734C (20) sorted via 0x667348
    std::int32_t lastGroup_ = -1;                       // 0x667354
    std::uint32_t lastSpeech_ = 0;                      // 0x667358
    std::uint32_t lastName_ = 0;                        // 0x6673F4
    int namePid_ = -1, nameLast_ = -1;                  // 0x6673FC / 0x667400
    bool nameAttack_ = false;                           // 0x6673F8

    // speech player (0x62C210 queue + 0x62C22C playing)
    std::uint32_t speechEnd_ = 0;

    // crowd
    std::int32_t level_ = 0x140000, target_ = 0x140000, step_ = 0; // 0x667388 / 0x667384 / 0x66738C
    int levelOut_ = -1;                                 // 0x667390 last level sent to SNDcrowdcontrol
    int phase_ = 0;                                     // DAT_0065F22C as tracked from events
    std::array<int, 2> score_{};
    std::array<int, 22> goals_{};                       // per player, this match
    std::int32_t ballX_ = 0, ballZ_ = 0;
    int possessor_ = -1;
    std::uint32_t nextAmbient_ = 0, ambientWindow_ = 0;  // 0x6673CC / 0x6673D0
    std::uint8_t crowdState_ = 1;                       // 0x667398 (0x4A1498: 1; ramps set 0, reached -> 1)
    std::uint8_t cbState_ = 0;                          // 0x6673B8 (mode A callback)
    std::uint32_t cbSince_ = 0, cbWait_ = 0;            // 0x6673BC / 0x6673C0
    std::array<std::uint32_t, 16> eventLast_{};         // 0x6673D4 per crowd event (class gap 0x4A2C7C)
    std::uint32_t ballFlags_ = 0;                       // 0x669250
    std::int32_t periodType_ = 0;                       // 0x65F220
    Live live_;                                         // last per-frame world values
    struct RingEntry { std::uint16_t kind = 0; int pid = -1; };
    std::array<RingEntry, 5> ring_{};                   // 0x666FE8 action history, index 0x667010
    std::uint16_t ringIdx_ = 0;
    bool jumped_ = false;                               // 0x66739C (cleared by an outfield append 0x505188)
    std::uint8_t preRoar_ = 2;                          // 0x667399 (0x4A1498: 2; save jump 0x4A2D66: 0)
    std::uint32_t preRoarAt_ = 0;                       // 0x667394
    std::array<std::uint32_t, 46> hitLast_{};           // per ball-sound kind, 0x667380 table

    // chants: bank records (0x4320B8, 0x2C bytes), lists 0x62BF04 + i * 0x1C (1 generic, 2 home, 3 away)
    struct ChantBank { std::string name; int type = 2; std::uint32_t count = 0; std::int64_t next = -1; };
    struct ChantReq {                                    // pool 0x62BEAC (3 nodes)
        int id = 0, bank = 0, state = 0;                 // +0x08: 0 requested, 1 loaded, 2 playing, 3 fading
        std::int64_t fadeIn = 0, fadeOut = 0, hold = 0, vol = 0, deadline = 0, end = 0;
        SeqVolume seq;
        bool stopped = false;
    };
    std::vector<ChantBank> chantBanks_;
    std::array<std::vector<int>, 4> chantLists_;
    std::int64_t genericCursor_ = 0;                    // 0x62BD98
    std::vector<ChantReq> chantPending_, chantActive_;  // 0x62BEC8 / 0x62BEE4
    int nextChant_ = 0;
    std::uint32_t chantNow_ = 0;                        // last SND tick the sequencer was stepped to
    int crowdMode_ = 0;                                 // 0x6673D8
    std::uint16_t chantState_ = 0, chantType_ = 2;      // 0x6673A8 / 0x6673AA
    std::uint32_t chantTimer_ = 0;                      // 0x6673AC
    std::uint8_t chantFlags_ = 0;                       // 0x6673D9 (bit 0 trigger 0x23, bit 1 trigger 0x24)
    std::array<bool, 2> chantHooks_{};                  // one-shot handlers 0x4A1698 / 0x4A16BC registered
    std::uint32_t fadeAcc_ = 0;                         // 0x5872E4
    bool fadeSent_ = false;                             // 0x5872E8
    std::uint32_t lastUpdate_ = 0;
};

// Turns timeline entries into f99_audio voices (commentary streamed block by block from the .STR
// files; crowd as looping CROWD.BNK layers weighted by the CRD curves).
class Player {
public:
    Player(Mixer& mixer, const AudioData& data);
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;
    // Starts every entry whose frame <= `frame` not started yet; updates crowd gains.
    void advance(const std::vector<Entry>& timeline, std::uint32_t frame);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Offline mixdown of a timeline (OpenAL-soft loopback) to interleaved stereo at `rate`.
formats::Pcm renderOffline(const AudioData& data, const std::vector<Entry>& timeline,
                           std::uint32_t endFrame, std::uint32_t rate = 44100);

} // namespace f99::audio::match
