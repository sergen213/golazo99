#pragma once
// In-match audio director reconstructed from FIFA99.EXE v1.1 (see docs/MATCH_AUDIO.md): the AIAUD
// commentary rules (0x5042F8 family), the speech player and its name stitching (0x434980), crowd
// excitement (0x4A1AF8) and crowd events, ball/whistle sounds. Input is the simulation's event
// stream (f99/sim/events.hpp) plus a small state snapshot; output is a timeline of audio cues in
// sim frames (60 Hz, DAT_0065F1D4) that a Player turns into f99_audio voices, live or offline.
#include "f99/formats/bnk.hpp"
#include "f99/formats/crd.hpp"
#include "f99/formats/schl.hpp"
#include "f99/formats/speech.hpp"
#include "f99/sim/events.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <random>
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
    // Duration of untimed fragments (synthetic data without .STR files).
    std::uint32_t fallbackFrames = 60;

    // `gameDir` contains DATA/. `sfxSet` picks GAME0x/PLRS0x (the exe draws it at random, 0x433D0C).
    static AudioData load(const std::filesystem::path& gameDir, int sfxSet = 0);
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

enum class Cue : std::uint8_t { Speech, SpeechStop, Crowd, CrowdEvent, Duck, Sfx, Whistle };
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
};

// Lineups of the two teams in FCDB ids (Speech_loadNames 0x4341C8 / 0x434390 read the same).
struct Teams {
    std::array<std::uint32_t, 2> team{};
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
};

// AIAUD rule of a speech group (exe table 0x58E984; AUDSPC.WB layout).
struct Rule { std::uint8_t cooldownClass = 0, mode = 0, percent = 0; };
Rule rule(int group);
std::uint32_t cooldownFrames(int cls); // 0x503EF0
// Every group constant the detectors request (for data validation).
std::span<const int> requestedGroups();

struct Options {
    std::uint32_t seed = 1;
    std::int32_t halfWidth = 1800, halfLength = 2760; // 0x65F368 / 0x65F36C (75 x 115 yd)
    bool cupFinalAltClips = false;  // DAT_0065EF40 (0x52D530): TEAMS.OFF clips 2/3 and group remap
    bool cupFinalAltGroups = false; // DAT_0065EF44 (0x52D530): alternate group set (0x504648)
};

// The commentary state machine of the AIAUD library (0x5042F8 .. 0x505268) plus the game-side
// speech player (0x434980). Pure: produces timeline entries, no audio API.
class Director {
public:
    Director(const AudioData& data, Teams teams, Options opt = {});

    // Advances to `frame` (non-decreasing) and processes one event raised at that frame.
    void onEvent(const MatchEvent& e);
    // Per-tick update (crowd ramps, ambience, deferred speech); call at least once per sim tick.
    void update(std::uint32_t frame);

    [[nodiscard]] const std::vector<Entry>& timeline() const { return timeline_; }
    [[nodiscard]] std::uint32_t speechBusyUntil() const { return speechEnd_; }
    [[nodiscard]] int crowdLevel() const { return level_ >> 16; }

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

    std::uint32_t rnd(std::uint32_t n) { return n ? std::uint32_t(rng_() % n) : 0; } // rand 0x49715C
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
    void crowdUpdate();                                 // 0x4A16E0 / 0x4A19D8 / 0x4A1AF8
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
    std::minstd_rand rng_;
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
    std::array<std::uint32_t, 46> hitLast_{};           // per ball-sound kind, 0x667380 table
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
