// Match audio director: see match_audio.hpp and docs/MATCH_AUDIO.md (addresses refer to FIFA99.EXE v1.1).
#include "f99/audio/match_audio.hpp"
#include "f99/formats/big.hpp"
#include "f99/sim/ball.hpp"
#include "f99/sim/data.hpp"
#include "f99/sim/rules.hpp"
#include "f99/sim/aiscript.hpp"
#include "f99/sim/world.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <thread>
#if defined(__unix__)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace f99::audio::match {

namespace {
enum class CrowdAction : std::uint8_t { Calm, Hold, InPlay, Peak15, Follow60, Low5, Peak6 };
#include "aiaud_tables.inc"

constexpr int kFallbackGroup = 0x433; // queued after every 0x50459C phrase (0x43496A)

// Whole file, or null when it is missing / unreadable (the caller keeps that table empty).
AudioData::Bytes readFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return nullptr;
    return std::make_shared<const std::vector<std::uint8_t>>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}
template <class F> auto tryParse(const AudioData::Bytes& b, F&& parse) -> std::optional<decltype(parse(*b))> {
    if (!b) return std::nullopt;
    try { return parse(*b); } catch (const std::exception&) { return std::nullopt; }
}

// Sim frames of the SCHl stream at `off` from its header alone (numSamples / sampleRate rounded up), or none.
std::optional<std::uint32_t> schlFrames(std::ifstream& f, std::uint64_t off) {
    f.clear();
    f.seekg(std::streamoff(off));
    std::uint8_t h[8];
    if (!f.read(reinterpret_cast<char*>(h), 8) || std::memcmp(h, "SCHl", 4) != 0) return std::nullopt;
    const std::uint32_t size = h[4] | h[5] << 8 | h[6] << 16 | std::uint32_t(h[7]) << 24;
    if (size < 12 || size > 0x10000) return std::nullopt;
    std::vector<std::uint8_t> b(size);
    std::memcpy(b.data(), h, 8);
    if (!f.read(reinterpret_cast<char*>(b.data() + 8), std::streamsize(size - 8))) return std::nullopt;
    try {
        auto pt = formats::PtHeader::parse(b, 8);
        const auto rate = pt.sampleRate ? pt.sampleRate : 22050;
        return std::uint32_t((std::uint64_t(pt.numSamples) * kFps + rate - 1) / rate);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// AUDSFX.W fields (offsets = exe address - 0x58F688).
std::uint32_t sfxU8(const std::vector<std::uint8_t>& a, std::size_t o) { return o < a.size() ? a[o] : 0; }
std::uint32_t sfxU16(const std::vector<std::uint8_t>& a, std::size_t o) { return sfxU8(a, o) | sfxU8(a, o + 1) << 8; }
std::uint32_t sfxU32(const std::vector<std::uint8_t>& a, std::size_t o) { return sfxU16(a, o) | sfxU16(a, o + 2) << 16; }

Entry mk(Cue c, std::int32_t value, const char* why, std::uint32_t frames = 0) {
    Entry e;
    e.cue = c, e.value = value, e.why = why, e.frames = frames;
    return e;
}
} // namespace

const char* srcName(Src s) {
    constexpr const char* k[] = {"phrase", "team", "player", "stitched"};
    return k[int(s)];
}
const char* cueName(Cue c) {
    constexpr const char* k[] = {"speech", "speech_stop", "crowd", "crowd_event", "crowd_volume", "sfx", "whistle",
                                 "chant_start", "chant_volume", "chant_stop", "crowd_seq", "crowd_start",
                                 "speech_volume", "crowd_seq_volume"};
    return k[int(c)];
}

// ---- data ---------------------------------------------------------------------------------------

AudioData AudioData::load(const std::filesystem::path& gameDir, int gameSet, int plrsSet, bool samples) {
    AudioData d;
    d.gameDir = gameDir, d.gameSet = gameSet, d.plrsSet = plrsSet;
    auto a = gameDir / "DATA" / "AUDIO";
    if (auto v = tryParse(readFile(a / "SPEECH" / "SPEECH.INF"), formats::SpeechInf::parse)) d.inf = std::move(*v);
    auto off = [&](const char* n) { return tryParse(readFile(a / "SPEECH" / n), formats::SpeechOffIndex::parse).value_or(formats::SpeechOffIndex{}); };
    d.playersOff = off("PLAYERS.OFF"), d.teamsOff = off("TEAMS.OFF"), d.stitchedOff = off("STITCHED.OFF");
    if (auto b = readFile(gameDir / "DATA" / "CMN" / "AIAUD" / "AUDSFX.W")) d.audsfx = *b;
    // Stream lengths: the speech player's busy state (stream status 0x49E660) gates later requests, so the
    // lengths are decision data; only the SCHl headers are read.
    auto lengths = [&](Src src, const char* file, std::span<const std::uint32_t> offsets) {
        std::ifstream f(a / "SPEECH" / file, std::ios::binary);
        auto& v = d.streamFrames[std::size_t(src)];
        for (auto o : offsets)
            if (auto n = f ? schlFrames(f, o) : std::nullopt) v.emplace_back(o, *n);
        std::ranges::sort(v);
    };
    lengths(Src::Phrase, "SPEECH.STR", d.inf.offsets);
    lengths(Src::TeamName, "TEAMS.STR", d.teamsOff.offsets);
    lengths(Src::PlayerName, "PLAYERS.STR", d.playersOff.offsets);
    lengths(Src::Stitched, "STITCHED.STR", d.stitchedOff.offsets);
    // 0x4320B8: findfirst "<chants>\*.bnk" (ISO 9660 directory order = sorted), at most 300 banks.
    d.chantDir = a / "CHANTS";
    std::error_code ec;
    for (const auto& f : std::filesystem::directory_iterator(d.chantDir, ec)) {
        auto n = f.path().filename().string();
        std::ranges::transform(n, n.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (n.size() > 4 && n.ends_with(".bnk")) d.chantBanks.push_back(n.substr(0, std::min<std::size_t>(8, n.size() - 4)));
    }
    std::ranges::sort(d.chantBanks);
    if (d.chantBanks.size() > 300) d.chantBanks.resize(300);
    // 0x4331A8: CRWD.BIG / COMO.BIG (table 0x57E734) via 0x432C54.
    d.crwdBig = readFile(a / "CRWD" / "CRWD.BIG");
    d.comoBig = readFile(a / "CRWD" / "COMO.BIG");
    auto entries = [](std::span<const std::uint8_t> b) { // 0x462040 count / 0x461F60 entry i
        std::vector<std::span<const std::uint8_t>> v;
        try {
            for (const auto& e : formats::BigArchive::parse(b).entries) v.push_back(formats::BigArchive::payload(b, e));
        } catch (const std::exception&) {
            v.clear();
        }
        return v;
    };
    if (d.crwdBig && d.comoBig) {
        for (auto g : entries(*d.crwdBig)) d.crowdSeqs.push_back(entries(g));
        d.crowdSeqs.push_back(entries(*d.comoBig));
    }
    if (samples) d.loadSamples();
    return d;
}

void AudioData::loadSamples() {
    auto a = gameDir / "DATA" / "AUDIO";
    speech = readFile(a / "SPEECH" / "SPEECH.STR");
    players = readFile(a / "SPEECH" / "PLAYERS.STR");
    teams = readFile(a / "SPEECH" / "TEAMS.STR");
    stitched = readFile(a / "SPEECH" / "STITCHED.STR");
    game = readFile(a / "SFXS" / (std::string("GAME0") + (gameSet ? '1' : '0') + ".BNK"));
    plrs = readFile(a / "SFXS" / (std::string("PLRS0") + (plrsSet ? '1' : '0') + ".BNK"));
    crowdBnk = readFile(a / "CRWD" / "CROWD.BNK");
    gameBnk = tryParse(game, formats::Bnk::parse);
    plrsBnk = tryParse(plrs, formats::Bnk::parse);
    crowdBank = tryParse(crowdBnk, formats::Bnk::parse);
    crowdCrd = tryParse(readFile(a / "CRWD" / "CROWD.CRD"), formats::Crd::parse);
    if (!chantBanks.empty()) chantEam = readFile(chantDir / "CHANT.EAM");
#if defined(__unix__)
    // The Player reads a chant bank when the chant starts, on the match thread: from a cold rotating disk that took
    // 10-40 ms per bank (a visible hitch, docs/PERFORMANCE.md). Have the kernel read them ahead, off this thread;
    // the bytes and the moment they are used do not change.
    std::thread([dir = chantDir, banks = chantBanks] {
        for (std::string n : banks) {
            std::ranges::transform(n, n.begin(), [](unsigned char c) { return char(std::toupper(c)); });
            if (const int fd = ::open((dir / (n + ".BNK")).c_str(), O_RDONLY | O_CLOEXEC); fd >= 0) {
                ::posix_fadvise(fd, 0, 0, POSIX_FADV_WILLNEED);
                ::close(fd);
            }
        }
    }).detach();
#else
    // No fadvise: reading the banks once on a thread puts them in the file cache the same way.
    std::thread([dir = chantDir, banks = chantBanks] {
        std::vector<char> buf(1 << 16);
        for (std::string n : banks) {
            std::ranges::transform(n, n.begin(), [](unsigned char c) { return char(std::toupper(c)); });
            for (std::ifstream f(dir / (n + ".BNK"), std::ios::binary); f.read(buf.data(), std::streamsize(buf.size()));) {}
        }
    }).detach();
#endif
    cmidi = readFile(a / "CRWD" / "CMIDI.BNK");
    cmidiBnk = tryParse(cmidi, formats::Bnk::parse);
}

std::uint32_t AudioData::frames(Src src, std::uint32_t offset) const {
    const auto& v = streamFrames[std::size_t(src)];
    auto it = std::ranges::lower_bound(v, std::pair{offset, 0u});
    return it != v.end() && it->first == offset ? it->second : fallbackFrames;
}

std::uint32_t AudioData::variants(int group) const {
    if (group < 0 || std::size_t(group) >= inf.groupStart.size()) return 0;
    auto [b, e] = inf.groupRange(std::size_t(group));
    return std::uint8_t(e - b); // al = start[g+1] - start[g] (0x434F2A)
}

std::uint8_t AudioData::streamFlags(int group, int variant) const {
    auto s = std::size_t(inf.groupStart[std::size_t(group)]) + std::size_t(variant);
    return s < inf.flags.size() ? inf.flags[s] : 0;
}

// ---- director -----------------------------------------------------------------------------------

Rule rule(int group) {
    if (group < 0 || group >= int(std::size(kAudspc))) return {};
    return {kAudspc[group][0], kAudspc[group][1], kAudspc[group][2]};
}
std::uint32_t cooldownFrames(int cls) { return cls >= 0 && cls < 15 ? kCooldownFrames[cls] : 0; }

std::span<const int> requestedGroups() {
    static constexpr int g[] = {0xF, 0x1A, 0x29, 0x34, 0x19C, 0x19E, 0x19F, 0x1A0, 0x1A1, 0x1EC, 0x1ED, 0x1EE,
                                0x1F3, 0x1F7, 0x1F8, 0x37F, 0x383, 0x3E0, 0x3E1, 0x3E2, 0x3E3, 0x3E4, 0x3E5, 0x3E9,
                                0x3EB, 0x3EE, 0x3EF, 0x3F2, 0x3F4, 0x3F8, 0x3F9, 0x430, kFallbackGroup,
                                // follow-ups
                                0x1B, 0x20, 0x24, 0x25, 0x33, 0x37, 0x38, 0x3C, 0x3D};
    return g;
}

Director::Director(const AudioData& data, Teams teams, Options opt)
    : data_(data), teams_(teams), opt_(opt), rng_(opt.rand ? Rand49715c(*opt.rand) : Rand49715c(opt.seed << 25)) {
    // Match load 0x40A5D4 order of rand draws (after 0x433D0C's PLRS draw, done by the caller): chants
    // 0x431E68 (patterns 0x431F78, bank sort 0x4320B8; skipped in training), then the loader's 0x46A4F4: 0x46A534
    // draws the commentary timers 0x66733C = 0xF0 + rand % 0x169 and 0x667340 = 0xB4 + rand % 0xB5 (sim
    // CommentaryState f33c / f340, redrawn by the second 0x46A4F4 at 0x40A4A1), then 0x4A1114.
    if (opt_.chants) initChants();
    rnd(0x169), rnd(0xB5);
    shuffleVariants();
    // The commentary stream opens at speech init (0x433EAA) with volume 0x435450(3).
    if (opt_.chants) emit(mk(Cue::SpeechVolume, speechVol_ = chan(3, 100, false), "0x433EAA speech stream"));
    setCrowdMode(0); // 0x4A1498 at the period-0 start (0x454CC2): mode table 0x4A12D0[0x65F224 = 0] = 0
}

void Director::shuffleVariants() {
    // 0x4A1114: 0x4A115C shuffles the variant permutation (largest variant count, 0x4A10EC), 0x4A111C puts every
    // group's cursor at a random position.
    std::uint8_t maxV = 0;
    for (int g = 0; g < kGroups; ++g) maxV = std::max<std::uint8_t>(maxV, std::uint8_t(data_.variants(g)));
    perm_.resize(maxV);
    for (std::uint8_t i = 0; i < maxV; ++i) perm_[i] = i;
    for (std::size_t i = 0; i < perm_.size(); ++i) std::swap(perm_[i], perm_[rnd(maxV)]);
    for (auto& g : groups_) g.cursor = maxV ? std::uint8_t(rnd(maxV)) : 0;
}

void Director::intro() {
    // Match intro 0x46B0BC (Match_run 0x40A4AB): with 0x65F1C4 (seconds played) = 0 and a side short of
    // players (0x4D03A4) nothing at all; else crowd start callback 0x433030(AUDSFX u16 0xC0) ->
    // SNDcrowdstart(0x4354D0(2, v)), base kept in 0x62BF88; say(0x433) (0x5042F8); with presentation mode
    // 0x65EF00 crowd event 0xD and done; else the intro group (introGroup) via 0x50459C, 0x2B2 when that fails,
    // then 0x20C, the duck 0x4A38F8 and callback 0x5872B8 (no-op 0x4A10E8).
    // Sink mode: 0x4D03A4 on the world; else Options::Intro::tooFewPlayers.
    const bool few = world_ ? sim::Team_tooFewPlayers(*world_, 0) || sim::Team_tooFewPlayers(*world_, 1) : opt_.intro.tooFewPlayers;
    if (data_.audsfx.empty() || few) return;
    crowdBase_ = int(sfxU16(data_.audsfx, 0xC0));
    emit(mk(Cue::CrowdStart, chan(2, crowdBase_, true), "0x46B0FE crowd start"));
    say(0x433);
    if (opt_.intro.presentationMode) {
        crowdEvent(0xD);
    } else if (int g = introGroup(opt_, int(data_.inf.languageIndex)); g != kIntroNone) {
        bool ok = g == kIntroSkip;
        if (g >= 0) ok = sayFallback(g);
        if (!ok) sayFallback(0x2B2);
        sayFallback(0x20C);
        duck();
    }
}

std::uint32_t Director::draw() { return world_ ? world_->rand2.next() : rng_.next(); }
const Rand49715c::State& Director::randState() const { return world_ ? world_->rand2.s : rng_.state(); }

void Director::attachWorld(sim::World& w) {
    // SimRunner seeds w.rand2 with the stream after the loader (randState() before this call).
    world_ = &w;
}

void Director::loadReset() {
    // 0x46A4F4 after the sim's 0x46A534 / 0x504FBC: 0x4A1114; 0x46A557 / 0x46A625: 0x667330 = 0x667324 = 0;
    // 0x503F2C: last group 0x667354 = 0xFFFF, last speech 0x667358 = 0, deferral slots 0x66736C / 0x667374 =
    // 0xFFFF (players 0), score-line time 0x667364 = 0, 0x667368 = 0; 0x4A1418: crowd level / target 0x667388 /
    // 0x667384 = 20 %, step 0, 0x66739C = 0, 0x6673D9 = 0, last level 0x667390 = 0xFFFF, ball-sound times
    // 0x667380[0x35] and crowd-event times 0x6673D4[16] = 0; 0x505240: carrier naming 0x6673F8 / 0x6673FC /
    // 0x667400 / 0x6673F4 = 0.
    shuffleVariants();
    if (world_) opt_.halfWidth = world_->pitch.halfWidth, opt_.halfLength = world_->pitch.halfLength; // 0x65F368 / 0x65F36C (Match_init)
    f330_ = 0, deferOff_ = false;
    lastGroup_ = 0xFFFF, lastSpeech_ = 0;
    defer_ = {};
    scoreLineAt_ = 0;
    if (world_) world_->commentary.f368 = 0;
    level_ = target_ = 0x140000, step_ = 0;
    setJumped(false);
    chantFlags_ = 0;
    levelOut_ = 0xFFFF;
    hitLast_.fill(0);
    eventLast_.fill(0);
    nameAttack_ = false, namePid_ = nameLast_ = -1, lastName_ = 0;
}

void Director::initReset() { shuffleVariants(); } // 0x46A704 -> 0x4A1114

void Director::periodStart(int index) {
    // 0x46A760 -> 0x4A1498: crowd mode = table 0x4A12D0[0x65F224] = {0, 1, 1, 1, 2} via the setter table
    // 0x4A12D8, 0x6673CC / 0x6673D0 (shout timer) = 0, 0x667394 = 0, pre-roar 0x667399 = 2, crowd state
    // 0x667398 = 1, then 0x4A24A0. 0x504F54: deferral slots free, 0x667324 = 0x667330 = 0 here; its 0x667368 /
    // 0x667334 / 0x6672FC / 0x6672B8.. and the 0x46C544 schedule are the sim's (Commentary_periodInit).
    defer_ = {};
    deferOff_ = false, f330_ = 0;
    static constexpr int kMode[] = {0, 1, 1, 1, 2};
    int m = index >= 0 && index < 5 ? kMode[index] : 0;
    setCrowdMode(m);
    nextAmbient_ = ambientWindow_ = 0;
    preRoarAt_ = 0;
    preRoar_ = 2;
    crowdState_ = 1;
    chantWaits();
}

void Director::chantWaits() {
    // 0x4A24A0: chant callback A's second wait (AUDSFX u32 0x08 / 0x0C) = (a + 15) * 60 / (b + 15) * 60 frames
    // by 0x4A2570(a, b): game mode 5 with competition 0x65EF28 0 / 2 -> (10, 18) when either team's setup flags
    // 0x65F070 have bit 0x40 or bit 0, else (12, 20); mode 4, or 5 with competition 1 / 3 -> by stage 0x65EF34:
    // 6 or 7 -> (12, 18), 8 -> (10, 15), else (12, 20); other modes (12, 25).
    auto set = [&](int a, int b) { wait08_ = std::array<std::uint32_t, 2>{std::uint32_t((a + 15) * 60), std::uint32_t((b + 15) * 60)}; };
    const int gm = opt_.gameMode, ck = opt_.intro.competitionKind, st = opt_.intro.stage;
    auto byStage = [&] { st == 6 || st == 7 ? set(0xC, 0x12) : st == 8 ? set(0xA, 0xF) : set(0xC, 0x14); };
    if (gm == 5 && (ck == 0 || ck == 2)) {
        const auto f0 = opt_.setupFlags[0], f1 = opt_.setupFlags[1];
        if ((f0 & 0x40) || (f1 & 0x40) || (f0 & 1) || (f1 & 1)) set(0xA, 0x12);
        else set(0xC, 0x14);
    } else if (gm == 4 || (gm == 5 && (ck == 1 || ck == 3))) {
        byStage();
    } else {
        set(0xC, 0x19);
    }
}

void Director::simFrame(const Live& l) {
    // 0x4A16E0 from 0x46A7DC (Sim_frame): mode transition 0x4A18F8, crowd function 0x6673A4, chant function
    // 0x6673B4, callback 0x6673C4, player shouts 0x4A171C.
    phase_ = l.phase, ballX_ = l.ballX, ballZ_ = l.ballZ, ballFlags_ = l.ballFlags, periodType_ = l.periodType;
    possessor_ = l.possessor;
    live_ = l;
    setFrame(std::uint32_t(world_->time.totalFrames));
    if (data_.audsfx.empty()) return;
    if (crowdMode_ == 0 && phase_ == 9) setCrowdMode(1);
    else if ((crowdMode_ == 1 || crowdMode_ == 2) && (phase_ == 0x10 || phase_ == 0x11)) setCrowdMode(3);
    crowdFn();
    chantUpdate(l);
    crowdCallback();
    shout();
}

int Director::levelOf(std::int32_t v, std::size_t row) const {
    // 0x4A3140: 0 above AUDSFX u32 [0x134 + 4 * row], else count the following thresholds v stays <= (max 3).
    int l = 0;
    if (v > std::int32_t(sfxU32(data_.audsfx, 0x134 + row * 4))) return 0;
    do ++l; while (l < 3 && v <= std::int32_t(sfxU32(data_.audsfx, 0x134 + (row + std::size_t(l)) * 4)));
    return l;
}

void Director::thud(const MatchEvent& at, std::int32_t maxApex) {
    // 0x4A2ED4 (Ball code 0x475xxx): apex 0x667018 above 4 -> ball sound table 0x4A1298[0x4A3140(apex, 6)] at the
    // ball (0x669148); the sim clears 0x667018.
    if (std::uint32_t(maxApex) <= 4) return;
    ballSound(kBallKinds[levelOf(maxApex, 6)], at);
}

void Director::kickSound(int pid) {
    // 0x4A2F20(player): kick request +0x190: header animations 0xB8 / 0xBA / 0xBB (+0x40) or kinds 9 / 10 (+0x50)
    // -> 0x2B. Kind 4 -> 0x4A12C6[0x4A3140(0x72, 9)]; kind 2, or power (+0x198) < 0x1E0 -> 0x4A12C0[0x4A3140(power,
    // 0)]; else inside a penalty area (0x455D98) with ball flag 4 and power > 0x240 -> sound 0 plus 0x4A3128 (0x24)
    // 20 frames later (0x46AC74), else 0x4A12CA[0x4A3140(power, 3)]. 0x13 -> 0x2C at rand & 1. Kind 3 (cross)
    // with (z + third line 0x65F3EC[side] >= 0) != side: crowd event 9. Sounds 0x13 / 0x2C: rand % 100 <
    // AUDSFX u16 [0x164 + 2 * (ring 0x50510C(1, kicker, 0xD) ? 2 : 1)] adds 0x4A12A6[rand % 7].
    if (!world_ || pid < 0 || pid >= sim::kPlayers) return;
    sim::World& w = *world_;
    const auto& p = w.players[std::size_t(pid)];
    const int kind = p.kick.kind, anim = p.kick.animId, power = p.kick.vec.dist;
    MatchEvent at = matchEvent(w, sim::SimEvent{});
    if (anim == 0xB8 || anim == 0xBA || anim == 0xBB || kind == 9 || kind == 10) {
        ballSound(0x2B, at);
        return;
    }
    int s = 0;
    if (kind == 4) s = kBallKinds[23 + levelOf(0x72, 9)];
    else if (kind == 2 || power < 0x1E0) s = kBallKinds[20 + levelOf(power, 0)];
    else if (sim::Pitch_inPenaltyArea(w, p.posI) && (w.ball.flags & 4) && power > 0x240) sim::Commentary_schedule(w, 0x4A3128, 0x14);
    else s = kBallKinds[25 + levelOf(power, 3)];
    if (s == 0x13 && (draw() & 1)) s = 0x2C;
    ballSound(s, at);
    if (kind == 3) {
        const int side = w.teams[std::size_t(p.team)].side;
        if (int(p.posI.z + w.pitch.thirdLineZ[side] >= 0) != side) crowdEvent(9);
    }
    if (s != 0x13 && s != 0x2C) return;
    const int si = ringHas(pid, 0xD) ? 2 : 1;
    if (rnd(100) < sfxU16(data_.audsfx, 0x164 + 2 * std::size_t(si))) ballSound(kBallKinds[7 + rnd(7)], at);
}

void Director::playerThud(std::uint32_t fn, int pid) {
    // At the player's posI (+0xD4); the height factor still reads the ball. 0x4A2DB0: 0x4A129E[rand % 3], then at
    // rand % 100 < AUDSFX u16 0x164 0x4A12A6[rand % 7]. 0x4A2E20: the same, then 0x25 either way. 0x4A2EA8:
    // 0x4A12B6[rand % 5].
    if (!world_ || pid < 0 || pid >= sim::kPlayers) return;
    MatchEvent at = matchEvent(*world_, sim::SimEvent{});
    const auto& q = world_->players[std::size_t(pid)].posI;
    at.ballX = q.x, at.ballZ = q.z;
    if (fn == 0x4A2EA8) {
        ballSound(kBallKinds[15 + rnd(5)], at); // 0x4A12B6 = 0x4A1298 + 2 * 15
        return;
    }
    ballSound(kBallKinds[3 + rnd(3)], at); // 0x4A129E = 0x4A1298 + 2 * 3
    if (rnd(100) < sfxU16(data_.audsfx, 0x164)) ballSound(kBallKinds[7 + rnd(7)], at);
    if (fn == 0x4A2E20) ballSound(0x25, at);
}

void Director::substitution(int pid) {
    // 0x480570(player): team block 0x66714C + team * 0x114 (stats row 22, field 0) += 1; with no pending
    // substitution (0x66731C) it becomes this player and 0x4805B0 is queued 0xB4 frames later (0x46AC74).
    if (!world_ || pid < 0 || pid >= sim::kPlayers) return;
    sim::World& w = *world_;
    ++w.commentary.stats[w.players[std::size_t(pid)].team][22][0];
    if (subPid_ >= 0) return;
    subPid_ = pid;
    sim::Commentary_schedule(w, 0x4805B0, 0xB4);
}

int Director::subSpeech() {
    // 0x4805B0: nothing while the last group 0x667354 is 0x434..0x438. Candidates: an outfield player with n =
    // team substitutions < 3, or n == 3 == 0x65EEE8 (allowed), gets group 0x48033E[n] = {0, 0x435, 0x437, 0x438};
    // a keeper 0x436; then 0x434 for everyone, pick (0x504128); 0x66731C = null. Returns 1 (node done).
    if (subPid_ < 0 || !world_) return 1;
    const int g = lastGroup();
    if (g >= 0x434 && g <= 0x438) return 1;
    const sim::World& w = *world_;
    const auto& p = w.players[std::size_t(subPid_)];
    clearCandidates();
    static constexpr int kSubGroup[4] = {0, 0x435, 0x437, 0x438}; // 0x48033E
    if (p.slot == 0) {
        candidate(0x436, 0x8000, subPid_);
    } else {
        const int n = w.commentary.stats[p.team][22][0];
        if (n < 3 || (n == 3 && w.opt.maxSubs == 3)) candidate(kSubGroup[n], 0x8000, subPid_);
    }
    candidate(0x434, 0x8000, subPid_);
    pick();
    subPid_ = -1;
    return 1;
}
void Director::nameCarrier(int pid) {
    // 0x505268(player): a new player resets the attack flag 0x6673F8 and the last player 0x6673FC. Nothing for a
    // keeper (+0x008 == 0), with 0x667308 set, in the first 5 of 2700 (0xA8C) period-time units (0x65F1C8 *
    // 0xA8C / 0x65F1C0, when the duration is set), or < 300 frames after the last speech 0x667358. Flag: for the
    // same player (posI.z + third line 0x65F3EC[side] >= 0) != side; else (z - third line >= 0) != side inside a
    // penalty area (0x455D98); else none when in a penalty area, flag 0 otherwise. Same flag and the same
    // player as 0x667400: nothing; flag 0 needs 180 frames since the last name 0x6673F4; the same player too
    // (flag restored); a new player with flag 0 only at rand % 100 < 0x55. Then duck 0x4A38F8 and name kind =
    // flag (0x5872A4 -> 0x434A04); on success 0x6673FC = 0x667400 = player, 0x6673F4 = now; else flag restored.
    if (!world_ || pid < 0 || pid >= sim::kPlayers) return;
    const sim::World& w = *world_;
    setFrame(std::uint32_t(w.time.totalFrames));
    if (pid != namePid_) nameAttack_ = false, namePid_ = -1;
    const auto& p = w.players[std::size_t(pid)];
    if (p.slot == 0 || w.commentary.f308) return;
    if (w.match.durationSec && std::uint32_t(w.match.elapsedSec * 0xA8C) / std::uint32_t(w.match.durationSec) < 5) return;
    if (frame_ - lastSpeech_ < 300) return;
    const bool prev = nameAttack_;
    const int side = w.teams[std::size_t(p.team)].side, third = w.pitch.thirdLineZ[side];
    const bool inArea = sim::Pitch_inPenaltyArea(w, p.posI);
    bool flag;
    if (pid == namePid_ && int(p.posI.z + third >= 0) != side) flag = true;
    else if (int(p.posI.z - third >= 0) != side && inArea) flag = true;
    else if (inArea) return;
    else flag = false;
    nameAttack_ = flag;
    if (prev == flag && pid == nameLast_) return;
    if (!flag && frame_ - lastName_ < 0xB4) return;
    if (pid == namePid_ && frame_ - lastName_ < 0xB4) { nameAttack_ = prev; return; }
    if (pid != namePid_ && !flag && rnd(100) >= 0x55) return;
    duck();
    if (!sayName(pid, flag ? 1 : 0)) { nameAttack_ = prev; return; }
    namePid_ = nameLast_ = pid;
    lastName_ = frame_;
}

int Director::introGroup(const Options& o, int lang) {
    // 0x46B10E..0x46B772 (jump tables 0x46B024 / 0x46B044 / 0x46B060 / 0x46B07C / 0x46B098, group table 0x46AE80).
    const auto& c = o.intro;
    const int s = c.stage, r = c.ef38, l = c.ef3c;
    const bool l3 = lang == 3;
    const int m = o.gameMode;
    if (m == 0 || m == 2) return 0x276;
    if (m == 4) {
        if (s < 7) {
            if (s != 1) return kIntroSkip;
            if (l3) return 0x277;
            return l == 0 ? 0x2A8 : l == 1 ? 0x2AA : l == 2 ? 0x2A9 : kIntroSkip;
        }
        if (s == 7) return r == 1 ? (l3 ? 0x2B8 : 0x2AC) : (l3 ? 0x2B7 : 0x2AB);
        return s == 8 ? (l3 ? 0x2B0 : 0x2A7) : kIntroSkip;
    }
    if (m == 5 && c.competitionKind == 0) return l == 0 ? 0x275 : l == 1 ? 0x277 : l == 2 ? 0x274 : kIntroSkip;
    if (m == 5 && c.competitionKind == 1) {
        if (s == c.ef48 && s != 1 && s != 8) return 0x276;
        switch (s) {
        case 1: return l == 0 ? 0x276 : l == 1 || l == 2 ? 0x277 : kIntroSkip;
        case 2: case 4: return l3 ? 0x276 : 0x2B5;
        case 3: case 5: return lang == 1 ? 0x276 : 0x2B6;
        case 6: return r == 1 ? 0x2B4 : 0x2B3;
        case 7: return r == 1 ? 0x2B8 : 0x2B7;
        case 8: return 0x2B0;
        default: return kIntroSkip;
        }
    }
    if (m == 5 && c.competitionKind == 2) { // 0x46B3DE: u16 table [ef2c * 3 + ef3c]
        static constexpr std::uint16_t t[30] = {675, 677, 676, 697, 699, 698, 712, 714, 713, 703, 705, 704, 685, 687, 686,
                                                709, 711, 710, 700, 702, 701, 715, 717, 716, 625, 627, 626, 635, 637, 636};
        int i = c.ef2c * 3 + l;
        return i >= 0 && i < 30 ? t[i] : kIntroSkip; // indices outside the table only on corrupt competition state
    }
    if (m == 5 && c.competitionKind == 3 && c.leagueResult == 1) {
        if (lang == 1 || lang == 4) {
            switch (s) {
            case 2: case 4: return 0x2B5;
            case 3: case 5: return 0x276;
            case 6: return r == 1 ? 0x2B4 : 0x2B3;
            case 7: return r == 1 ? 0x2B8 : 0x2B7;
            case 8: return 0x2B0;
            default: return kIntroSkip;
            }
        }
        switch (s) {
        case 2: case 4: return r == 1 ? 0x28F : 0x28E;
        case 3: case 5: return r == 1 ? 0x291 : 0x290;
        case 6: return r == 1 ? 0x28B : 0x28A;
        case 7: return r == 1 ? 0x293 : 0x292;
        case 8: return 0x289;
        default: return kIntroSkip;
        }
    }
    if (m == 5 && c.competitionKind == 3 && c.leagueResult == 2) {
        switch (s) {
        case 2: case 4: return r == 1 ? 0x29C : r == 0 && lang == 2 ? 0x276 : 0x29B;
        case 3: case 5: return r == 1 ? 0x29E : lang == 1 ? 0x276 : 0x2B6;
        case 6: return r == 1 ? (lang == 2 ? 0x2B4 : 0x298) : 0x2B3;
        case 7: return r == 1 ? 0x2B8 : 0x2B7;
        case 8: return 0x2B0;
        default: return kIntroSkip;
        }
    }
    if (m == 5 && c.competitionKind == 3 && c.leagueResult == 0) {
        if (s == c.ef48 && s != 0) return 0x276;
        switch (s) {
        case 0: return l3 ? 0x276 : r == 1 ? 0x286 : 0x285;
        case 1: return l3 ? 0x277 : 0x280;
        case 6: return r == 1 ? (l3 ? 0x2B4 : 0x284) : (l3 ? 0x2B3 : 0x283);
        case 7: return r == 1 ? (l3 ? 0x2B8 : 0x288) : (l3 ? 0x2B7 : 0x287);
        case 8: return l3 ? 0x2B0 : 0x27E;
        default: return kIntroSkip;
        }
    }
    if (m == 6) return kIntroNone;
    return kIntroGeneric;
}

void Director::setFrame(std::uint32_t frame) {
    if (frame <= frame_) return;
    // Crowd ramp integration 0x4A1F9E: equal integer parts snap to the target 0x667384, else 0x66738C is added
    // and clamped at the target.
    for (; frame_ < frame; ++frame_) {
        if (level_ == target_) continue;
        if ((level_ >> 16) == (target_ >> 16)) { level_ = target_; continue; }
        level_ += step_;
        if ((step_ > 0 && level_ > target_) || (step_ < 0 && level_ < target_) || step_ == 0) level_ = target_;
    }
    int l = level_ >> 16;
    if (l != levelOut_) { // 0x4A2004: SNDcrowdcontrol(level * 511 / 100) via 0x432FE0
        levelOut_ = l;
        emit(mk(Cue::Crowd, l, "0x4A1F2F crowd level"));
    }
}

int Director::remap(int g) const {
    // 0x504648, English speech (SPEECH.INF+0x10 == 0, DAT_0065EF08).
    unsigned v = unsigned(g) & 0xFFFF;
    if (v == 0x275 && opt_.cupFinalAltClips) v = 0x276;
    if (opt_.cupFinalAltGroups) {
        if (v < 0x44) v += 0x46;
        else if (v >= 0x11D && v <= 0x157) v -= 0x3B;
        else if (v >= 0xCC && v <= 0xE1) v -= 0x16;
        else if (v > 0x9F && v < 0xB6) v -= 0x16;
        if (v == 0x20C) ++v;
        if (v >= 0x183 && v <= 0x198) v -= 0x16;
        else if (v > 0x340 && v < 0x37B) v -= 0x46;
    }
    if (opt_.cupFinalAltClips) {
        if (v >= 0x271 && v <= 0x2D3) v -= 99;
        else if (v > 0x20B && v < 0x20E) v -= 2;
        else if (v > 0x205 && v < 0x20A) v -= 4;
    }
    return int(v & 0xFFFF);
}

Director::Check Director::check(int g) {
    // 0x5044CC
    if (g < 0 || g >= kGroups || data_.variants(g) == 0) return Check::NoVariants;
    const auto* r = kAudspc[g];
    if (rnd(100) >= r[2]) return Check::Refused;
    if (r[1] == 0 && (frame_ - lastName_ < kGapAfterName || frame_ - lastSpeech_ < kGapAfterSpeech)) return Check::Refused;
    const auto& s = groups_[std::size_t(g)];
    if (s.count && (r[0] == 0xE || frame_ - s.last < kCooldownFrames[r[0]])) return Check::Refused;
    return Check::Ok;
}

int Director::variant(int g) {
    // 0x4A11C0: walk the shared permutation from the group's cursor, skipping values >= count.
    std::uint8_t n = std::uint8_t(data_.variants(g));
    if (!n || perm_.empty()) return 0;
    auto& c = groups_[std::size_t(g)].cursor;
    std::uint8_t v;
    do {
        if (c >= perm_.size()) c = 0;
        v = perm_[c++];
    } while (v >= n);
    return v;
}

std::uint32_t Director::fragmentFrames(const Fragment& f) const {
    std::optional<std::uint32_t> off;
    switch (f.src) {
    case Src::Phrase:
        if (f.id < data_.inf.offsets.size()) off = data_.inf.offsets[f.id];
        break;
    case Src::TeamName: {
        auto c = data_.teamsOff.clips(f.id);
        if (f.clip < c.size()) off = c[f.clip];
        break;
    }
    case Src::PlayerName: {
        auto c = data_.playersOff.clips(f.id);
        if (f.clip < c.size()) off = c[f.clip];
        break;
    }
    case Src::Stitched: {
        auto c = data_.stitchedOff.clips(f.id);
        if (!c.empty()) off = c[0];
        break;
    }
    }
    return off ? data_.frames(f.src, *off) : data_.fallbackFrames;
}

bool Director::enqueue(const std::vector<Fragment>& frags, std::uint8_t mode, const char* why) {
    // Queue gate 0x434CDC: 0 = only into silence, 1 = append, 2 = flush (0x434D1C) then append.
    if (mode >= 3) return false;
    if (mode == 0 && speechEnd_ > frame_) return false;
    if (mode == 2 && speechEnd_ > frame_) {
        for (auto& e : timeline_)
            if (e.cue == Cue::Speech && e.frame > frame_) e.cancelled = true;
        emit(mk(Cue::SpeechStop, 0, "0x434D1C flush"));
        speechEnd_ = frame_;
        speechQ_.clear(), speechPlaying_.clear();
    }
    if (frags.empty()) return false;
    std::uint32_t t = std::max(frame_, speechEnd_);
    for (auto& f : frags) {
        Entry e = mk(Cue::Speech, 0, why, fragmentFrames(f));
        e.frame = t, e.frag = f;
        t += e.frames;
        speechQ_.push_back({t}); // finished at its end frame (stream status 0x49E660)
        timeline_.push_back(std::move(e));
    }
    speechEnd_ = t;
    return true;
}

bool Director::playGroup(int g, int v, int pid, std::uint8_t mode) {
    // Speech_playGroup 0x434980: handler = flags & 0x7F (table 0x433E0C). EAX = player FCDB id
    // ([[ctx+0x24]+2]), EDX = team side ([[ctx+0x20]]) of the context player, -1 without one.
    if (g < 0 || std::size_t(g) >= data_.inf.groupStart.size()) return false;
    std::uint32_t stream = data_.inf.groupStart[std::size_t(g)] + std::uint32_t(v);
    std::uint8_t flags = data_.streamFlags(g, v);
    Fragment phrase{Src::Phrase, stream, 0, g, v};
    int team = teamOf(pid);
    std::uint32_t player = pid >= 0 ? fcdb(pid) : 0;
    auto teamClip = [&](int side, int clip) -> std::optional<Fragment> {
        // 0x4342A4: per team TEAMS.OFF clips {base, base+1, 4}, base = 2 with DAT_0065EF40.
        if (side < 0 || side > 1) return std::nullopt;
        int base = opt_.cupFinalAltClips ? 2 : 0;
        std::uint8_t off = std::uint8_t(clip == 2 ? 4 : base + clip);
        auto id = teams_.team[std::size_t(side)];
        if (data_.teamsOff.clips(id).size() <= off) return std::nullopt;
        return Fragment{Src::TeamName, id, off, g, v};
    };
    auto playerClip = [&]() -> std::optional<Fragment> {
        if (pid < 0 || data_.playersOff.clips(player).empty()) return std::nullopt; // 0x434F84 lookup
        return Fragment{Src::PlayerName, player, std::uint8_t((flags & 0x80) >> 7), g, v};
    };
    std::vector<Fragment> f;
    bool ok = true;
    auto add = [&](std::optional<Fragment> x) { if (x) f.push_back(*x); else ok = false; };
    switch (flags & 0x7F) {
    case 0: f.push_back(phrase); break;                                // 0x434A50
    case 1: if (team < 0) return false; add(teamClip(team, 2)); f.push_back(phrase); break; // 0x434A6C
    case 2: if (pid < 0) return false; add(playerClip()); f.push_back(phrase); break;       // 0x434AE4
    case 3: if (team < 0) return false; f.push_back(phrase); add(teamClip(team, 2)); break; // 0x434B70
    case 4: if (pid < 0) return false; f.push_back(phrase); add(playerClip()); break;       // 0x434BDC
    case 5: f.push_back(phrase); add(teamClip(0, 0)); add(teamClip(1, 1)); break;           // 0x434C58
    default: return false;
    }
    // The gate (and a mode-2 flush) runs before the handler; a failing part drops the whole phrase.
    if (mode >= 3 || (mode == 0 && speechEnd_ > frame_)) return false;
    if (!ok) { enqueue({}, mode, ""); return false; }
    return enqueue(f, mode, "0x434980 phrase");
}

int Director::chan(int ch, int v, bool target) const {
    // 0x4354D0 (channel volumes 0x62C4F0 from the options, 0x43AF58): channel 0 x current factor 0x62C514,
    // channels 1 / 2 x target factor 0x62C518, 3.. without; channels 0..2 = game SFX option, 3 = commentary.
    if (ch > 2) return v * opt_.speechVolume * 127 / 10000;
    return v * opt_.sfxVolume * (ch == 0 && !target ? fac_ : facTarget_) * 127 / 1000000;
}

void Director::duck() {
    // 0x4A38F8: cut = trunc(40 + (L - c0) * float(20 / (c1 - c0))) with the crowd level L clamped to [c0, c1]
    // (AUDSFX 0xC2 / 0xC3; 0x44B996 rounds toward zero); 40 with the ball in a penalty area (0x455D98); the
    // commentary flags override it: 0x667308 / 0x667334 -> 10 and speech +30 %, 0x667368 -> 15 / +15 %,
    // 0x66730C -> 30 / +0 %. Callback 0x43506C: stores them, fade times 0x24 / 0x5A frames in SND ticks
    // (0x57F3E4 = 100 * frames / 60) and sets the commentary stream to 0x4348C8(0x435450(3)).
    int c0 = int(sfxU8(data_.audsfx, 0xC2)), c1 = int(sfxU8(data_.audsfx, 0xC3));
    int l = (level_ >> 16) & 0xFFFF;
    l = l < c0 ? c0 : l > c1 ? c1 : l;
    float k = 20.0f / float(c1 - c0);
    int cut = int(std::trunc(double(l - c0) * double(k) + 40.0)), boost = 0;
    if (live_.ballInPenaltyArea) cut = 0x28;
    const auto& f = live_.duckFlags;
    if (f[0] || f[1]) cut = 10, boost = 0x1E;
    else if (f[2]) cut = 15, boost = 15;
    else if (f[3]) cut = 0x1E, boost = 0;
    if (!opt_.chants) return; // 0x43506C: nothing without the speech init (0x62C1CC; training, 0x40A600)
    duckCut_ = cut, duckBoost_ = boost;
    duckDown_ = 100 * 0x24 / 60, duckUp_ = 100 * 0x5A / 60;
    int v = chan(3, 100, false);
    v = std::min(0x7F, boost * v / 100 + v);
    if (v != speechVol_) speechVol_ = v, emit(mk(Cue::SpeechVolume, v, "0x43506C speech volume"));
}

void Director::speechService() {
    // 0x434744 per frame (0x435554): 0x4347A0 moves queued items into the playing list while it holds < 5 (the
    // first start without the duck on runs 0x4350E4); 0x434754 drops finished items and, with the duck on and
    // an empty list at entry, runs 0x435124.
    while (!speechQ_.empty() && speechPlaying_.size() < 5) {
        speechPlaying_.push_back(speechQ_.front());
        speechQ_.erase(speechQ_.begin());
        if (!duckOn_) duckStart();
    }
    bool empty = speechPlaying_.empty();
    std::erase_if(speechPlaying_, [&](const Playing& p) { return p.end <= frame_; });
    if (duckOn_ && empty) duckEnd();
}

void Director::duckStart() {
    // 0x4350E4: factor to 100 - cut (0x43577C), crowd sequences 0x432EA0 and chants 0x432A30 over the down time.
    facRamp(100 - duckCut_, duckDown_);
    crowdSeqVolume(duckDown_);
    chantDuck(duckDown_, true);
    duckOn_ = true;
}

void Director::duckEnd() {
    // 0x435124: factor back to 100, crowd sequences, chants 0x432B24 over the up time.
    facRamp(100, duckUp_);
    crowdSeqVolume(duckUp_);
    chantDuck(duckUp_, false);
    duckOn_ = false;
}

void Director::facRamp(std::int32_t target, std::uint32_t ticks) {
    // 0x43577C: step = ((target - cur) << 17) / ticks per two timer ticks (0x4356CC halves the elapsed time).
    facStep_ = std::int32_t((std::int64_t(target - fac_) << 17) / std::max<std::int64_t>(1, ticks));
    facTarget_ = target, facPrev_ = fac_, fac16_ = fac_ << 16;
    facLast_ = sndTick(frame_);
    facRamp_ = true;
}

void Director::facService() {
    // 0x4356CC: factor += (elapsed / 2) * step (elapsed truncated toward zero; the timer stamp moves on, so an
    // odd tick is dropped), clamped at the target; every integer change re-sends the crowd volume 0x432EE0
    // (SNDcrowdvol(0x4354D0(0, base)) while the crowd runs).
    if (!facRamp_) return;
    auto now = sndTick(frame_);
    std::int32_t d = std::int32_t(now - facLast_) / 2;
    fac16_ += d * facStep_;
    facLast_ = now;
    fac_ = fac16_ >> 16;
    if (fac_ == facPrev_) return;
    facPrev_ = fac_;
    if (facStep_ >= 0 ? fac_ >= facTarget_ : fac_ <= facTarget_) fac_ = facTarget_, facRamp_ = false;
    if (crowdBase_ >= 0) emit(mk(Cue::CrowdVolume, chan(0, crowdBase_, false), "0x432EE0 crowd volume"));
}

void Director::crowdSeqVolume(std::uint32_t ticks) {
    // 0x432EA0 (crowd started, CMIDI sequences loaded): 0x432C00 per playing crowd sequence =
    // SNDseqautovol(0x4354D0(2, raw), ticks).
    if (crowdBase_ < 0 || data_.crowdSeqs.empty()) return;
    Entry e = mk(Cue::CrowdSeqVolume, opt_.sfxVolume * facTarget_, "0x432EA0 crowd sequence volume", ticks);
    e.tick = sndTick(frame_);
    emit(std::move(e));
}

void Director::chantDuck(std::uint32_t ticks, bool down) {
    // 0x432A30 (down): playing chants (state 2) -> SNDseqautovol(0x4354D0(1, vol), remaining fade-in while one
    // runs (seq status 6), else ticks); fading chants (3) whose volume is >= that are taken back to playing with
    // the remaining fade-out kept (+0x1C = end - now - 200) and the hold ending now + ticks; one below it ends
    // the walk. 0x432B24 (up): playing chants only.
    auto now = std::int64_t(sndTick(frame_));
    for (auto& q : chantActive_) {
        if (q.state < 2) continue;
        auto v = std::int32_t(chan(1, int(q.vol), true));
        std::int64_t t = ticks;
        if (q.state == 3) {
            if (!down) continue;
            if ((q.seq.cur >> 16) < v) return;
            q.fadeOut = q.end - now - 200, q.end = now + std::int64_t(ticks), q.state = 2;
        } else if (q.state == 2) {
            if (q.seq.step) t = q.end - q.hold - now;
        } else {
            continue;
        }
        q.seq.autovol(std::int32_t(t), v);
        Entry e = mk(Cue::ChantVolume, v, down ? "0x432A30 chant duck" : "0x432B24 chant unduck", std::uint32_t(t));
        e.chant = q.id, e.tick = std::uint32_t(now);
        emit(std::move(e));
    }
}

bool Director::say(int g, int pid) {
    // 0x5042F8. While 0x667368 is set and 0x504348 has not run (0x667324), the request is parked in the first free
    // slot 0x66736C / 0x667374 (group 0xFFFF = free; both full: dropped) and replayed by 0x504348.
    if (world_ && world_->commentary.f368 && !deferOff_) {
        for (auto& d : defer_)
            if (d.group == 0xFFFF) { d.group = std::uint16_t(g), d.pid = pid; break; }
        return false;
    }
    g = remap(g);
    if (check(g) != Check::Ok) return false;
    int v = variant(g);
    duck();
    bool ok = playGroup(g, v, pid, kAudspc[g][1]);
    if (ok) lastGroup_ = g;
    // 0x5044BA: a refused phrase without a player while 0x667330 is set says the score summary 0x46CAA0 again. Its
    // lines carry the leader's keeper (no re-entry) except 0x1AA / 0x43 in periods 2 / 3, whose streams all use
    // handler 0 (phrase only, never refused by 0x434980 in modes 2 / 1): the nesting is at most one level.
    if (!ok && pid < 0 && f330_) scoreSummary();
    auto& s = groups_[std::size_t(g)];
    s.last = frame_;
    ++s.count;
    lastSpeech_ = frame_;
    return ok;
}

void Director::candidate(int g, std::uint16_t follow, int pid) {
    // 0x503FEC: rule-checked at insertion, kept sorted by play count (0x504080, after equals).
    if (cand_.size() >= 20) return;
    g = remap(g);
    if (check(g) != Check::Ok) return;
    auto cnt = groups_[std::size_t(g)].count;
    auto it = std::find_if(cand_.begin(), cand_.end(), [&](const Cand& c) { return groups_[c.group].count > cnt; });
    cand_.insert(it, Cand{std::uint16_t(g), follow, pid});
}

void Director::playCandidate(const Cand& c) {
    // 0x504234: no further checks.
    int v = variant(c.group);
    duck();
    if (playGroup(c.group, v, c.pid, kAudspc[c.group][1])) lastGroup_ = c.group;
    auto& s = groups_[c.group];
    s.last = frame_;
    ++s.count;
    lastSpeech_ = frame_;
}

void Director::pick() {
    // 0x504128 / 0x504194: random among the leading least-played candidates; then the follow-up.
    if (cand_.empty()) return;
    std::size_t n = 1;
    while (n < cand_.size() && groups_[cand_[n].group].count == groups_[cand_[0].group].count) ++n;
    Cand c = cand_[rnd(std::uint32_t(n))];
    playCandidate(c);
    if (c.follow != kNoFollow) say(c.follow);
}

bool Director::sayFallback(int g) {
    // 0x50459C -> 0x43493C: the phrase, then group 0x433 variant 0 appended (mode 1).
    g = remap(g);
    if (g < 0 || g >= kGroups || !data_.variants(g)) return true;
    int v = variant(g);
    bool ok = playGroup(g, v, -1, kAudspc[g][1]) && playGroup(kFallbackGroup, 0, -1, 1);
    auto& s = groups_[std::size_t(g)];
    ++s.count;
    lastSpeech_ = s.last = frame_;
    return ok;
}

bool Director::sayName(int pid, int kind) {
    // 0x434A04: kinds 0/1 = PLAYERS clip 0/1 into silence; 2 = STITCHED name, interrupting.
    constexpr std::uint8_t mode[] = {0, 0, 2};
    if (kind < 0 || kind > 2 || pid < 0) return false;
    auto id = fcdb(pid);
    if (mode[kind] == 0 && speechEnd_ > frame_) return false;
    bool have = kind == 2 ? !data_.stitchedOff.clips(id).empty() : data_.playersOff.clips(id).size() > std::size_t(kind);
    if (!have) { enqueue({}, mode[kind], ""); return false; }
    return enqueue({Fragment{kind == 2 ? Src::Stitched : Src::PlayerName, id, std::uint8_t(kind == 1), -1, -1}}, mode[kind],
                   "0x434A04 name");
}

// ---- crowd / sfx --------------------------------------------------------------------------------

void Director::crowdRamp(std::int32_t t, std::int32_t frames) {
    // 0x4A1F00: target clamped to 1..100 (16.16); per-frame step = (target - level) / frames; a new target puts
    // the mode-B crowd state 0x667398 back to 0 (excitement waits for the ramp, 0x4A19A4).
    t = std::clamp<std::int32_t>(t, 0x10000, 0x640000);
    if (t == target_) return;
    target_ = t;
    crowdState_ = 0;
    step_ = (t - level_) / std::max(1, frames);
    if (step_ == 0) step_ = t > level_ ? 1 : -1;
}

void Director::crowdEvent(int code) {
    // 0x4A2BC4: per-event class gap (class AUDSFX u8 0xEA + event, gaps 0x4A1230; 0x4A2C7C), then 0x6673BC =
    // now + {180, 240, 300}[rand % 3], volume AUDSFX u16 0xC8 + 2 * event * u16 0xE8 / 100 (event 4: * 75 / 100),
    // crowd event callback 0x432F14.
    if (code < 0 || code >= 16) return;
    auto cls = sfxU8(data_.audsfx, 0xEA + std::size_t(code));
    auto& last = eventLast_[std::size_t(code)];
    if (frame_ - last < kHitClassGap[cls & 15]) return;
    last = frame_;
    constexpr std::uint32_t delay[] = {0xB4, 0xF0, 300};
    cbSince_ = frame_ + delay[rnd(3)];
    int v = int(sfxU16(data_.audsfx, 0xC8 + 2 * std::size_t(code))) * int(sfxU16(data_.audsfx, 0xE8)) / 100;
    if (code == 4) v = v * 75 / 100;
    crowdEventCb(code, v);
}

void Director::crowdEventCb(int code, int v) {
    // 0x432F14: needs the crowd sequences and channel-2 volume 0x4354D0(2, v) > 0; random sequence of the event's
    // group (0x461F60 / 0x462040), SNDcrowdevent 0x49D000 swell, sequence start 0x432D9C.
    if (cbStub(0x5872C4) || data_.crowdSeqs.size() <= std::size_t(code) || chan(2, v, true) <= 0) return;
    auto& g = data_.crowdSeqs[std::size_t(code)];
    auto pick = rnd(std::uint32_t(g.size()));
    emit(mk(Cue::CrowdEvent, code, "0x49D000 crowd event"));
    crowdSeq(int(code) << 8 | int(pick), v);
}

void Director::crowdSeq(int sel, int raw) {
    // 0x432D9C: SNDseqplayPVB 0x49C5D8 at volume 0, SNDseqautovol 0x49AC60(0x10 ticks, 0x4354D0(2, raw)).
    Entry e = mk(Cue::CrowdSeq, chan(2, raw, true), "0x432D9C crowd sequence", 0x10);
    e.raw = raw;
    e.bank = std::uint8_t(sel >> 8), e.chant = sel & 0xFF, e.tick = sndTick(frame_);
    emit(std::move(e));
}

void Director::crowdSfx(int raw) {
    // p4 0x432F88: channel-2 volume > 0, then a random COMO.BIG sequence.
    if (cbStub(0x5872D8) || data_.crowdSeqs.size() < 17 || chan(2, raw, true) <= 0) return;
    auto pick = rnd(std::uint32_t(data_.crowdSeqs[16].size()));
    crowdSeq(16 << 8 | int(pick), raw);
}

bool Director::cbStub(std::uint32_t slot) const {
    // 0x4A12F8 stores the callbacks registered by 0x4352C6 (0x5872C4 = 0x432F14 crowd event, 0x5872D0 = 0x4323B8
    // chant, 0x5872D8 = 0x432F88 COMO sequence, ...) except: game mode 0x65EEC8 1 keeps every slot after 0x5872C8
    // at its no-op default 0x4A1410 / 0x4A1414; mode 3 keeps 0x5872D0..0x5872E0.
    if (!world_) return false;
    const int mode = world_->opt.gameMode;
    if (mode == 1) return slot != 0x5872C0 && slot != 0x5872C8 && slot != 0x5872BC;
    if (mode == 3) return slot >= 0x5872D0 && slot != 0x5872DC;
    return false;
}

int Director::leader() const {
    // 0x46D2C8: shoot-out (0x65F220 == 3) compares the shoot-out goals 0x65EE64 / 0x65EE68, else the score 0x65E050.
    const auto& m = world_->match;
    const auto a = std::uint32_t(m.periodType == 3 ? m.so.goals[0] : m.score[0]);
    const auto b = std::uint32_t(m.periodType == 3 ? m.so.goals[1] : m.score[1]);
    return a > b ? 0 : a < b ? 1 : 2;
}

void Director::scriptSound(int id) {
    // 0x463004: AI-script event type 0x13, id 1..30 through jump table 0x462F8C (id 30 = 0x4D9D20 is the sim's).
    // Volumes are u16 AUDSFX words (offset = address - 0x58F688) scaled step by step: (a * b / 100) & 0xFFFF.
    const auto& a = data_.audsfx;
    auto u16 = [&](std::size_t o) { return int(sfxU16(a, o)); };
    auto m = [](int x, int pct) { return (x * pct / 100) & 0xFFFF; };
    auto crowd = [&](int code, std::size_t o, int pct) { crowdEventCb(code, m(m(u16(o), u16(0xE8)), pct)); }; // 0x5872C4
    auto ball = [&](int first, std::uint32_t r, int pct) { // GAME patch volume AUDSFX u16 0x16A + 2 * kind
        const int k = kBallKinds[std::size_t(first) + r];
        return std::pair{k, m(m(m(u16(0x16A + 2 * std::size_t(k)), 100), pct), 85)};
    };
    const char* why = "0x463004 script sound";
    switch (id) {
    case 1: case 17: crowd(0, 0xC8, 85); break;     // 0x4A31C0 / 0x4A316C
    case 2: crowd(0xE, 0xE4, 65); break;            // 0x4A3214
    case 3: crowd(0xE, 0xE4, 85); break;            // 0x4A325C
    case 4: crowd(4, 0xD0, 90); break;              // 0x4A32B4
    case 5: crowd(0xC, 0xE0, 100); break;           // 0x4A3310
    case 9: {                                       // 0x4A3594: the volume's kind and the played kind are drawn apart
        const int v = ball(3, draw() & 3, 65).second;
        sfx(0, kBallKinds[3 + (draw() & 3)], v, 0, why);
        break;
    }
    case 10: case 11: case 12: {                    // 0x4A3628 / 0x4A36BC / 0x4A3750
        auto [k, v] = ball(7, draw() & 7, id == 10 ? 90 : id == 11 ? 75 : 60);
        sfx(0, k, v, 0, why);
        break;
    }
    case 13: {                                      // 0x4A37DC
        auto [k, v] = ball(15, draw() % 5, 65);
        sfx(0, k, v, 0, why);
        break;
    }
    case 14: sfx(1, int(draw() % 0x11), 0x33, 0, why); break; // 0x4A3868 (0x433C30 draws the PLRS patch again)
    case 15: sfx(1, int(draw() % 0x11), 0x26, 0, why); break; // 0x4A3898
    case 16: sfx(1, int(draw() % 0x11), 0x22, 0, why); break; // 0x4A38C8
    case 18: crowd(2, 0xCC, 85); break;             // 0x4A3368
    case 19: crowd(6, 0xD4, 85); break;             // 0x4A33C0
    case 20: crowd(1, 0xCA, 85); break;             // 0x4A3418
    case 21: crowdSfx(m(m(u16(0x6C), 100), 85)); break; // 0x4A3470 -> 0x5872D8
    case 22: {                                      // 0x4A34C8 -> 0x5872D0: chant for the leader (level: generic)
        const int v = m(m(u16(0x48), 100), 85), l = leader();
        chantRequest(l == 1 ? 1 : l == 0 ? 0 : 2, sfxU32(a, 0x10), sfxU32(a, 0x20), sfxU32(a, 0x1C), v);
        break;
    }
    case 23: {                                      // 0x46D314: final (0x65EF34 == 8) not yet decided
        const auto& o = world_->opt;
        if (o.competitionStage != 8 || sim::Script_decideMatch(*world_) == 2) break;
        say(0x433);
        const int lang = int(data_.inf.languageIndex); // 0x65EF08
        if (o.gameMode == 4) say(lang == 3 ? 0x209 : 0x208);
        else if (o.gameMode == 5 && o.competitionKind == 3) {
            if (o.leagueResult == 1) say(lang == 1 || lang == 4 ? 0x209 : 0x207);
            else say(o.leagueResult != 0 || lang == 3 ? 0x209 : 0x206);
        } else if (o.gameMode == 5 && o.competitionKind == 1) say(0x209);
        break;
    }
    case 24: if (lastGroup() != 0x381 && lastGroup() != 0x37E) say(0x3E8); break; // 0x4D9F10
    case 25: if (lastGroup() != 0x384 && lastGroup() != 0x385 && lastGroup() != 0x37D) say(0x3E7); break; // 0x4D9F38
    case 26: case 27: case 28: case 29: {           // 0x4D53CC / 0x4D53FC / 0x4D542C / 0x4D545C
        // after the first period: the holder's (0x669254) team leads (team block +0 vs 0x46D2C8)
        const int h = world_->ball.possessor;
        if (world_->match.periodIndex == 0 || h < 0) break;
        constexpr int g[] = {0x15A, 0x446, 0x1E3, 0x1A9};
        if (leader() == world_->players[std::size_t(h)].team) say(g[id - 26]);
        break;
    }
    default: break; // 6..8: nothing; 30: 0x4D9D20 (sim)
    }
}

void Director::ballSound(int kind, const MatchEvent& e) {
    // 0x4A2818: per-kind class gap 0x4A2A24 ((now - last) >= gap, table zeroed by 0x4A1498), listener = camera
    // eye (0x45A400 on [0x5A3E4C]); distance volume 0x4A2A7C, height factor 0x4A2B70 for kinds 0-2/0x11/0x12,
    // per-kind gain (AUDSFX 0x16A) and master (0x1D8), pan 0x4A2AD8, then callback 0x5872C0 = 0x433C30(GAME, kind).
    if (kind < 0 || kind >= int(hitLast_.size()) || data_.audsfx.empty()) return;
    const auto& a = data_.audsfx;
    auto cls = sfxU8(a, 0xFC + std::size_t(kind)) & 15;
    if (frame_ - hitLast_[std::size_t(kind)] < kHitClassGap[cls]) return;
    hitLast_[std::size_t(kind)] = frame_;
    const std::int32_t dx = e.ballX - live_.camX, dz = e.ballZ - live_.camZ;
    // 0x4A2A7C: v = vmax - (vmax - vmin) * Math_length(dx, dz) / 0x9C0 as u16, then clamped to [vmin, vmax]
    // (a negative value wraps above vmax).
    int vmin = int(sfxU16(a, 0x160)), vmax = int(sfxU16(a, 0x162));
    int v = (vmax - (vmax - vmin) * sim::Math_length(dx, dz) / 0x9C0) & 0xFFFF;
    v = v < vmin ? vmin : v > vmax ? vmax : v;
    if (kind <= 2 || kind == 0x11 || kind == 0x12) {
        // 0x4A2B70(70, 100, lo, hi, h): 70 + round((min(h, hi) - lo) * ((30 << 16) / (hi - lo)) >> 16), h =
        // max(0x668470, ball y); no lower clamp. Bounds: 0 [0x14C]..0x140, 1 [0x150]..[0x14C], 2 [0x154]..[0x150],
        // 0x11 [0x158]..0xA0, 0x12 [0x15C]..[0x158].
        int lo = 0, hi = 0;
        switch (kind) {
        case 0: lo = int(sfxU32(a, 0x14C)), hi = 0x140; break;
        case 1: lo = int(sfxU32(a, 0x150)), hi = int(sfxU32(a, 0x14C)); break;
        case 2: lo = int(sfxU32(a, 0x154)), hi = int(sfxU32(a, 0x150)); break;
        case 0x11: lo = int(sfxU32(a, 0x158)), hi = 0xA0; break;
        default: lo = int(sfxU32(a, 0x15C)), hi = int(sfxU32(a, 0x158)); break;
        }
        int h = std::min(std::max(e.apexHeight, e.ballY), hi);
        auto slope = std::int32_t((std::int64_t(30) << 16) / std::max(1, hi - lo));
        std::int64_t prod = std::int64_t(h - lo) * slope;
        int pct = (std::int32_t(prod >> 16) + std::int32_t((prod >> 15) & 1) + 70) & 0xFFFF;
        v = pct * v / 100;
    }
    v = int(sfxU16(a, 0x16A + 2 * std::size_t(kind))) * (v & 0xFFFF) / 100;
    v = (v & 0xFFFF) * int(sfxU16(a, 0x1D8)) / 100;
    // 0x4A2AD8: angle of the sound relative to the camera yaw, folded to the front half (+-0x4000), mapped to
    // -60..60 over +-0x2000 (signed division by 0x4000 rounding toward zero).
    int ang = ((sim::Math_atan2_16(dz, dx) + 0x4000) & 0xFFFF) - live_.camYaw;
    ang &= 0xFFFF;
    if (ang > 0x8000) ang -= 0x10000;
    if (ang > 0x4000) ang = 0x8000 - ang;
    else if (ang < -0x4000) ang = -(ang + 0x8000);
    int pan = ang <= -0x2000 ? -60 : ang >= 0x2000 ? 60 : (ang + 0x2000) * 120 / 0x4000 - 60;
    sfx(0, kind, v & 0xFFFF, pan, "0x4A2818 ball sound");
}

void Director::whistle(int patch, const char* why) {
    // 0x4A273C: volume AUDSFX u16 0x16A + 2 * patch * AUDSFX u16 0x1D8 / 100 -> callback 0x5872BC = 0x433C18 ->
    // 0x433C30(GAME, patch, volume, pan 0).
    const auto& a = data_.audsfx;
    int v = int(sfxU16(a, 0x16A + 2 * std::size_t(patch))) * 100 / 100;
    v = int(sfxU16(a, 0x1D8)) * (v & 0xFFFF) / 100;
    sfx(0, patch, v & 0xFFFF, 0, why, Cue::Whistle);
}

void Director::sfx(int bank, int patch, int vol, int pan, const char* why, Cue cue) {
    // 0x433C30: volume 0x4354D0(0, vol) (current duck factor), nothing when <= 0; PLRS (bank 1): patch = rand % 17;
    // param block 0x49A720 with pan byte (pan + 100) * 127 / 200, play 0x49A760; PLRS then 0x49E870(voice,
    // 0x433CDC) = 3D angle {0x2000, 0x6000, 0xA000, 0xE000}[rand & 3] + rand % 0x1001 - 0x800.
    int v = chan(0, vol, false);
    if (v <= 0) return;
    if (bank == 1) patch = int(rnd(0x11));
    Entry e = mk(cue, patch, why);
    e.bank = std::uint8_t(bank), e.vol = v, e.panByte = (pan + 100) * 127 / 200;
    if (bank == 1) {
        constexpr int kAng[] = {0x2000, 0x6000, 0xA000, 0xE000}; // 0x57E740
        int base = kAng[draw() & 3];
        e.angle = (base - 0x800 + int(rnd(0x1001))) & 0xFFFF;
    }
    emit(std::move(e));
}

void Director::crowdExcitement() {
    // 0x4A1AF8: excitement = bilinear over |x| (0..halfWidth) and |z| (0..halfLength) of the ball
    // between AUDSFX 0xC2 (centre), 0xC3 (goal line), 0xC4 (touchline), 0xC5 (corner) (0x4A1E50); 85 % when the
    // outfield holder's (posI.z >= 0) equals his team's side (0x4A1B29); the keeper pre-roar 0x4A1CE4 can take
    // over; else the phase action of jump table 0x4A1AAC.
    const auto& a = data_.audsfx;
    if (a.empty()) return;
    std::int64_t c0 = sfxU8(a, 0xC2), c1 = sfxU8(a, 0xC3), c2 = sfxU8(a, 0xC4), c3 = sfxU8(a, 0xC5);
    std::int64_t x = std::min<std::int64_t>(std::abs(ballX_), opt_.halfWidth), z = std::min<std::int64_t>(std::abs(ballZ_), opt_.halfLength);
    std::int64_t p = c0 + (c1 - c0) * z / opt_.halfLength, q = c2 + (c3 - c2) * z / opt_.halfLength;
    auto exc = std::int32_t(p + (q - p) * x / opt_.halfWidth) & 0xFFFF;
    const int holder = live_.possessor;
    if (holder >= 0 && live_.possSide && !live_.possKeeper) exc = exc * 0x55 / 100;
    if (preRoar(exc)) return;
    auto act = phase_ >= 0 && phase_ < 19 ? kCrowdPhase[phase_] : CrowdAction::Hold;
    switch (act) {
    case CrowdAction::Calm: crowdRamp(0x140000, 0x3C0); break;
    case CrowdAction::Follow60: crowdRamp((exc * 60 / 100) << 16, 0xB4); break;
    case CrowdAction::Low5: crowdRamp(0x50000, 0xF0); break;
    case CrowdAction::InPlay: // 0x4A1BAB
        if (exc <= 20 || !(ballFlags_ & 4)) {
            if (holder < 0 || !live_.possKeeper) crowdRamp(exc << 16, 0x1E); // keeper holding: hold (0x4A1C52)
        } else if (!jumped()) { // one jump per possession: 100 when the ring's current entry is kind 7, else 30 %
            int who = holder >= 0 ? holder : live_.prevPossessor;
            setJumped(true);
            crowdRamp(ringHas(who, 7) ? 0x640000 : ((level_ >> 16) * 30 / 100 & 0xFFFF) << 16, 0xF);
        }
        break;
    case CrowdAction::Peak15: crowdRamp(0x640000, 0xF); break;
    case CrowdAction::Peak6: crowdRamp(0x640000, 6); break;
    case CrowdAction::Hold: break;
    }
}

bool Director::preRoar(int exc) {
    // 0x4A1CE4 (state 0x667399): 0 -> when the keeper holds the ball (flag 0x20), wait until now + 12 (1);
    // 1 -> then ramp to 60 % of the excitement over 120 frames (2). True while it owns the crowd.
    if (preRoar_ == 0) {
        if (live_.possessor < 0 || !(ballFlags_ & 0x20) || !live_.possKeeper) return false;
        preRoar_ = 1, preRoarAt_ = frame_ + 12; // fild now + 12.0 (0x572B48), frndint
        return true;
    }
    if (preRoar_ != 1) return false;
    if (frame_ <= preRoarAt_) return true;
    preRoar_ = 2;
    crowdRamp((exc * 60 / 100) << 16, 0x78);
    return true;
}

void Director::crowdJump() {
    // 0x4A19D8: above 20 %, once per possession (0x66739C), in open play with a holder (or the previous one):
    // the ball heading in (flag 4, or the goal marker still in the forecast, or the holder's ring entry is kind
    // 5) sets the crowd at once to 100 (ring kind 7) or 30 % of the level, crowd state 1.
    int who = live_.possessor >= 0 ? live_.possessor : live_.prevPossessor;
    if ((level_ >> 16) <= 20 || jumped() || who < 0 || phase_ != 9) return;
    if (!(ballFlags_ & 4) && !live_.goalAhead && !ringHas(who, 5)) return;
    int v = ringHas(who, 7) ? 100 : (level_ >> 16) * 30 / 100;
    setJumped(true);
    crowdState_ = 1;
    level_ = target_ = v << 16;
    step_ = 0;
    levelOut_ = v;
    emit(mk(Cue::Crowd, v, "0x4A1A9D possession jump"));
}

void Director::ringWrite(int pid, int kind, int slot) {
    // 0x505084(pid, kind): the current entry's player -> its kind (kept when 0xF); else 0x505188 appends.
    // 0x505188(pid): an outfield player (+0x008 != 0) clears 0x66739C; a new player takes the next slot (kind 0).
    if (pid < 0) return;
    auto& cur = ring_[ringIdx_];
    if (kind >= 0 && cur.pid == pid) {
        if (cur.kind != 0xF) cur.kind = std::uint16_t(kind);
        return;
    }
    if (slot != 0) jumped_ = false;
    if (ring_[ringIdx_].pid != pid) {
        ringIdx_ = ringIdx_ >= 4 ? 0 : std::uint16_t(ringIdx_ + 1);
        ring_[ringIdx_] = {0, pid};
    }
    if (kind >= 0) ring_[ringIdx_] = {std::uint16_t(kind), pid};
}

bool Director::ringHas(int pid, int kind) const {
    if (world_) { // 0x50510C(1, pid, kind): the newest entry
        const auto& c = world_->commentary;
        const auto& e = c.ring[c.ringIndex];
        return e.kind == kind && (pid < 0 || e.player == pid);
    }
    return ring_[ringIdx_].kind == kind && (pid < 0 || ring_[ringIdx_].pid == pid);
}
bool Director::jumped() const { return world_ ? world_->commentary.f39c != 0 : jumped_; }
void Director::setJumped(bool v) {
    if (world_) world_->commentary.f39c = v;
    else jumped_ = v;
}

void Director::crowdFn() {
    // 0x6673A4 by crowd mode, then 0x4A19D8 (its level integration is setFrame).
    switch (crowdMode_) {
    case 0: // 0x4A1954: kick-off wait 20 %, half-time (phase 0xC) 60 %, over 180 frames
        if (phase_ == 0) crowdRamp(0x140000, 0xB4);
        else if (phase_ == 0xC) crowdRamp(0x3C0000, 0xB4);
        break;
    case 1: // 0x4A19A4: state 0 waits until the ramp is reached, state 1 follows the play (0x4A1AF8)
        if (crowdState_ == 0) {
            if (level_ == target_) crowdState_ = 1;
        } else if (crowdState_ == 1) crowdExcitement();
        break;
    case 2: return; // 0x4A1DB4 (shoot-out): unreachable, the mode is only initialised at period 0
    default: break; // 3: 0x4A19D8 only
    }
    crowdJump();
}

void Director::crowdCallback() {
    // 0x6673C4 by crowd mode; p4 volume AUDSFX u16 0x6C.
    auto now = frame_;
    int vol = int(sfxU16(data_.audsfx, 0x6C));
    switch (crowdMode_) {
    case 0: // 0x4A2598: after trigger 0x23 wait 300 - rand[0x64, 0x68] frames, then one sequence unless trigger 0x24
        if (cbState_ == 0) {
            if (chantFlags_ & 1) cbState_ = 1, cbWait_ = now + 300 - sfxRange(0x64);
        } else if (cbState_ == 1 && now >= cbWait_ && !(chantFlags_ & 2)) {
            cbState_ = 2;
            crowdSfx(vol);
        }
        break;
    case 1: // 0x4A2624: every rand[0x4C, 0x50] frames
        if (cbSince_ + cbWait_ <= now) {
            crowdSfx(vol);
            cbWait_ = sfxRange(0x4C);
            cbSince_ = now;
        }
        break;
    case 3: // 0x4A2680: every rand[0x5C, 0x60] frames after the setter's rand[0x54, 0x58]
        if (now >= cbWait_) {
            crowdSfx(vol);
            cbWait_ = now + sfxRange(0x5C);
        }
        break;
    default: break; // mode 2: no callback
    }
}

void Director::shout() {
    // 0x4A171C: random player shout (PLRS bank, patch rand % 17) in open play, not with ball flag 1, in a
    // shoot-out period (0x65F220 == 3) or in game modes 1 / 3.
    const auto& a = data_.audsfx;
    if (a.empty() || phase_ != 9 || (ballFlags_ & 1) || periodType_ == 3 || opt_.gameMode == 1 || opt_.gameMode == 3) return;
    constexpr std::size_t idx = 6; // DAT_00667024 (6 from 0x46A534)
    if (!ambientWindow_) {
        auto lo = sfxU32(a, 0x70 + idx * 8), hi = sfxU32(a, 0x74 + idx * 8);
        ambientWindow_ = lo + rnd(hi - lo + 1);
    }
    if (frame_ - nextAmbient_ < ambientWindow_) return;
    nextAmbient_ = frame_;
    ambientWindow_ = 0;
    int pr = int(sfxU16(a, 0xBC));
    int pan = int(rnd(std::uint32_t(2 * pr + 1))) - pr;
    std::int64_t vz = std::min<std::int64_t>(std::abs(ballZ_), opt_.halfLength);
    std::int64_t lo = sfxU16(a, 0xB0) + (std::int64_t(sfxU16(a, 0xB4)) - sfxU16(a, 0xB0)) * vz / opt_.halfLength;
    std::int64_t hi = sfxU16(a, 0xB2) + (std::int64_t(sfxU16(a, 0xB6)) - sfxU16(a, 0xB2)) * vz / opt_.halfLength;
    auto v = std::int32_t(lo + rnd(std::uint32_t(std::max<std::int64_t>(0, hi - lo) + 1))) * std::int32_t(sfxU16(a, 0xB8)) / 100;
    int patch = int(rnd(0x11)); // 0x4A18C0, replaced inside 0x433C30's PLRS path
    sfx(1, patch, v & 0xFFFF, pan, "0x4A171C player shout");
}

void Director::update(std::uint32_t frame) {
    Live l = live_;
    l.phase = phase_, l.ballX = ballX_, l.ballZ = ballZ_, l.ballFlags = ballFlags_, l.periodType = periodType_, l.possessor = possessor_;
    update(frame, l);
}

void Director::update(std::uint32_t frame, const Live& live) {
    // 0x4A16E0 per frame: mode transition 0x4A18F8, crowd function 0x6673A4, chant function 0x6673B4,
    // callback 0x6673C4, player shouts 0x4A171C (sink mode: simFrame inside Sim_frame); the speech and chant
    // services run after (0x435554).
    if (!world_) {
        phase_ = live.phase, ballX_ = live.ballX, ballZ_ = live.ballZ, ballFlags_ = live.ballFlags, periodType_ = live.periodType;
        live_ = live;
    }
    setFrame(frame);
    if (data_.audsfx.empty()) return; // synthetic data without AUDSFX.W: no crowd machine
    if (!world_) {
        if (crowdMode_ == 0 && phase_ == 9) setCrowdMode(1);
        else if ((crowdMode_ == 1 || crowdMode_ == 2) && (phase_ == 0x10 || phase_ == 0x11)) setCrowdMode(3);
        crowdFn();
        chantUpdate(live);
        crowdCallback();
        shout();
    }
    speechService();                                    // 0x435554: 0x434744
    if (!data_.chantBanks.empty()) chantService();      // 0x4326A0
    facService();                                       // 0x4356CC
}

// ---- chants -------------------------------------------------------------------------------------

std::uint32_t Director::sfxRange(std::size_t lo) {
    auto a = sfxU32(data_.audsfx, lo), b = sfxU32(data_.audsfx, lo + 4);
    if (lo == 0x08 && wait08_) a = (*wait08_)[0], b = (*wait08_)[1]; // 0x4A2570
    return a + rnd(b - a + 1);
}

void Director::initChants() {
    // 0x431F78: name patterns of table 0x57E6E4 (16-byte entries, type at +0xC): 0 "cgener" -> 2,
    // 1/2 "cl%04.4d" home/away league -> 0/1, 3/4 "c0%4.4d" home/away team -> 0/1. When both sides share the
    // league (team), one random entry of the pair gets it and the other "cl000000" ("c0000000").
    if (data_.chantBanks.empty()) return; // no CHANTS directory: chant system off (0x62BD8C), no rand drawn
    std::array<std::string, 5> pat{"cgener"};
    constexpr int patType[5] = {2, 0, 1, 0, 1};
    auto fmt = [](const char* f, std::uint32_t v) { char b[16]; std::snprintf(b, sizeof b, f, v); return std::string(b); };
    if (teams_.league[0] != teams_.league[1]) {
        pat[1] = fmt("cl%04.4u", teams_.league[0]), pat[2] = fmt("cl%04.4u", teams_.league[1]);
    } else {
        auto r = draw() & 1;
        pat[1 + r] = fmt("cl%04.4u", teams_.league[0]), pat[2 - r] = "cl000000";
    }
    if (teams_.team[0] != teams_.team[1]) {
        pat[3] = fmt("c0%4.4u", teams_.team[0]), pat[4] = fmt("c0%4.4u", teams_.team[1]);
    } else {
        auto r = draw() & 1;
        pat[3 + r] = fmt("c0%4.4u", teams_.team[0]), pat[4 - r] = "c0000000";
    }
    // 0x4320B8: first pattern contained in the name (strstr 0x497567) types the bank; then 0x4321E5 empties the
    // load list in random order (rand % remaining) into generic / home / away.
    std::vector<int> all;
    for (const auto& n : data_.chantBanks)
        for (int p = 0; p < 5; ++p)
            if (n.find(pat[std::size_t(p)]) != std::string::npos) {
                all.push_back(int(chantBanks_.size()));
                chantBanks_.push_back({n, patType[p]});
                break;
            }
    while (!all.empty()) {
        auto i = std::size_t(rnd(std::uint32_t(all.size())));
        int b = all[i];
        all.erase(all.begin() + std::ptrdiff_t(i));
        constexpr int list[3] = {2, 3, 1};
        chantLists_[std::size_t(list[chantBanks_[std::size_t(b)].type])].push_back(b);
    }
    genericCursor_ = std::int64_t(chantLists_[1].size()); // 0x43223E
}

void Director::setCrowdMode(int mode) {
    // Setters 0x4A1508 / 0x4A1598 / 0x4A15F0 / 0x4A1628 (table 0x4A12D8): crowd function 0x6673A4, chant
    // function 0x6673B4 and callback 0x6673C4 are chosen by crowdMode_; their state is set here.
    crowdMode_ = mode;
    switch (mode) {
    case 0: // 0x4A1508: callback state 0; chant state 0, next type generic; one-shot handlers for triggers 0x23 / 0x24 (0x474B04)
        cbState_ = 0;
        chantState_ = 0, chantType_ = 2;
        chantHooks_ = {true, true};
        break;
    case 1: cbSince_ = frame_, cbWait_ = sfxRange(0x4C); break; // 0x4A1598: chant state kept
    case 2: chantState_ = 1, chantType_ = 2; break;              // 0x4A15F0: no chant callback / crowd callback
    case 3: chantState_ = 0, cbWait_ = frame_ + sfxRange(0x54), crowdRamp(0x640000, 6); break; // 0x4A1628
    default: break;
    }
}

void Director::chantTrigger(std::uint32_t hold) {
    // 0x4A2374: fade in rand[0x10,0x14], fade out rand[0x20,0x24] frames, volume AUDSFX u16 0x48 (the +10 / +20
    // boost computed for state 4 is discarded at 0x4A23E7), then the next type: 60 % generic, else 63 % home.
    auto fadeIn = sfxRange(0x10), fadeOut = sfxRange(0x20);
    chantRequest(chantType_, fadeIn, fadeOut, hold, int(sfxU16(data_.audsfx, 0x48)));
    chantState_ = 1;
    if (rnd(100) < 0x3C) chantType_ = 2;
    else chantType_ = rnd(100) < 0x3F ? 0 : 1;
}

bool Director::chantRequest(int type, std::uint32_t fadeIn, std::uint32_t fadeOut, std::uint32_t hold, int vol) {
    // 0x4323B8: a free pool node (3), a bank by type (table 0x431E50: home 0x432510(2), away 0x432510(3),
    // generic 0x4324B8(1); fallback generic), frame times -> timer ticks (* 100 / 60), deadline now + 350.
    if (cbStub(0x5872D0) || chantBanks_.empty() || chantPending_.size() + chantActive_.size() >= 3) return false;
    auto now = std::int64_t(sndTick(frame_));
    int bank = -1;
    auto generic = [&] { // 0x4324B8: descending walk, restarting at count - 1
        auto& l = chantLists_[1];
        if (l.empty()) return -1;
        genericCursor_ = genericCursor_ ? genericCursor_ - 1 : std::int64_t(l.size()) - 1;
        return l[std::size_t(genericCursor_)];
    };
    if (type == 0 || type == 1) {
        // 0x432510: first bank passing 0x432548 (not twice replayed within its 60 s window, then rand % count == 0)
        auto& l = chantLists_[std::size_t(2 + type)];
        for (int b : l) {
            const auto& r = chantBanks_[std::size_t(b)];
            if (now < r.next && r.count >= 2) continue;
            if (rnd(std::uint32_t(l.size())) == 0) { bank = b; break; }
        }
    } else {
        bank = generic();
    }
    if (bank < 0) bank = generic();
    if (bank < 0) return false;
    ChantReq q;
    q.id = nextChant_++, q.bank = bank;
    q.fadeIn = fadeIn * kSndHz / kFps, q.fadeOut = fadeOut * kSndHz / kFps, q.hold = hold * kSndHz / kFps;
    q.vol = vol, q.deadline = now + 350;
    chantPending_.push_back(q);
    return true;
}

void Director::chantFade(std::uint32_t frames) {
    // 0x432580: every started chant ramps to 0 over the time unless already fading out sooner; stop 200 ticks later.
    auto t = std::int64_t(frames * kSndHz / kFps), now = std::int64_t(sndTick(frame_));
    for (auto& q : chantActive_) {
        if (q.state == 3 && now + t > q.end) continue;
        if (q.state >= 2) {
            q.seq.autovol(std::int32_t(t), 0);
            Entry e = mk(Cue::ChantVolume, 0, "0x432580 chant fade", std::uint32_t(t));
            e.chant = q.id, e.tick = std::uint32_t(now);
            emit(std::move(e));
        }
        q.state = 3, q.end = now + t + 200;
    }
}

void Director::chantService() {
    // The SND sequencer steps every started chant's volume each 10 ms tick (0x49BBD4) in the sound server.
    auto now = sndTick(frame_);
    for (; chantNow_ < now; ++chantNow_)
        for (auto& q : chantActive_)
            if (q.state >= 2 && !q.stopped && q.seq.step && !q.seq.tick()) q.stopped = true;
    // 0x43279C: the request's bank load starts (taken as complete at once), then 0x4326B0 services the first two.
    for (auto& q : chantPending_) q.state = 1, chantActive_.push_back(q);
    chantPending_.clear();
    auto stop = [&](std::size_t i, bool started) {
        if (started) {
            Entry e = mk(Cue::ChantStop, 0, "0x4328B0 chant stop");
            e.chant = chantActive_[i].id, e.tick = now;
            emit(std::move(e));
        }
        chantActive_.erase(chantActive_.begin() + std::ptrdiff_t(i));
    };
    for (std::size_t i = 0; i < 2 && i < chantActive_.size(); ++i) {
        auto& q = chantActive_[i];
        if (q.state == 1) {
            if (std::int64_t(now) >= q.deadline) { stop(i, false); continue; } // 0x43293E (index still advances)
            // SNDseqplayPVB 0x49C5D8 at volume 0, then SNDseqautovol(fade in, 0x4354D0(1, vol) =
            // vol * channel 1 (game SFX option) * 0x62C518 (100) * 127 / 1000000).
            auto& b = chantBanks_[std::size_t(q.bank)];
            Entry s = mk(Cue::ChantStart, 0, "0x43272F chant start");
            s.chant = q.id, s.tick = now, s.name = b.name;
            emit(std::move(s));
            auto v = std::int32_t(chan(1, int(q.vol), true));
            q.seq = {};
            q.seq.autovol(std::int32_t(q.fadeIn), v);
            Entry e = mk(Cue::ChantVolume, v, "0x432756 chant fade in", std::uint32_t(q.fadeIn));
            e.chant = q.id, e.tick = now;
            emit(std::move(e));
            q.state = 2, q.end = std::int64_t(now) + q.fadeIn + q.hold;
            if (std::int64_t(now) >= b.next) b.count = 0, b.next = std::int64_t(now) + 6000; // 0x4328F6
            else ++b.count;
        } else if (q.state == 2) {
            if (std::int64_t(now) < q.end) continue;
            q.seq.autovol(std::int32_t(q.fadeOut), -1); // 0x43297D: below 0 stops the sequence
            Entry e = mk(Cue::ChantVolume, -1, "0x432988 chant fade out", std::uint32_t(q.fadeOut));
            e.chant = q.id, e.tick = now;
            emit(std::move(e));
            q.state = 3, q.end = std::int64_t(now) + q.fadeOut + 200;
        } else if (q.state == 3) {
            if (std::int64_t(now) >= q.end || q.stopped) stop(i, true);
        }
    }
}

void Director::chantUpdate(const Live& l) {
    if (data_.chantBanks.empty()) return; // chant system off (no CHANTS data): keep the rand stream of the rest
    auto frames = frame_ - std::min(frame_, lastUpdate_); // 0x65F1E0 frames this tick
    lastUpdate_ = frame_;
    // chant function 0x6673B4 by crowd mode (mode transitions 0x4A18F8 run first in update()).
    auto now = frame_;
    auto timer = [&](std::size_t lo, std::uint32_t base) { chantTimer_ = base + sfxRange(lo); chantState_ = 2; };
    switch (crowdMode_) {
    case 0: // 0x4A2048, table 0x4A2038
        if (chantState_ == 0) timer(0x00, now);                    // 0x4A22B4
        else if (chantState_ == 1) timer(0x08, now);               // 0x4A22F0 (+ 0x6673B0 = 0)
        else if (chantState_ == 2 && now >= chantTimer_ && !(chantFlags_ & 2)) chantTrigger(sfxRange(0x38)); // 0x4A2064
        break;
    case 1: { // 0x4A20BC, table 0x4A20AC
        bool in = l.ballInPenaltyArea; // 0x455D98(ball posI 0x669148): |z| > penalty line && |x| < penalty half width
        if (!in || l.phase == 3) {
            fadeSent_ = false, fadeAcc_ = 0;
        } else if (!fadeSent_ && (fadeAcc_ += frames) > 0xF0) {
            fadeAcc_ = 0, fadeSent_ = true;
            chantFade(0x1A4); // 0x4A2119 -> 0x432580
        }
        if (chantState_ == 1) timer(0x08, now);                    // 0x4A2138
        else if (chantState_ == 2) {                               // 0x4A215E
            if (now >= chantTimer_ && (!in || l.phase == 3)) chantTrigger(sfxRange(0x18));
        } else if (chantState_ == 3) {                             // 0x4A2338
            chantTimer_ = now + sfxRange(0x28), chantState_ = 4;
        } else if (chantState_ == 4 && now >= chantTimer_) chantTrigger(sfxRange(0x18)); // 0x4A21A7
        break;
    }
    case 3: // 0x4A21EC, table 0x4A21DC
        if (chantState_ == 0) { // 0x4A2244: chant for the leader (0x46D2C8: 0 home, 1 away, 2 draw -> home)
            timer(0x30, now);
            chantType_ = score_[1] > score_[0] ? 1 : 0;
        } else if (chantState_ == 2 && now >= chantTimer_) chantTrigger(sfxRange(0x40)); // 0x4A2208
        break;
    default: break; // mode 2 (shoot-out): no chant callback
    }
}

// ---- detectors ----------------------------------------------------------------------------------

bool Director::goalName(int pid) {
    // 0x4D9000: stitched scorer name (interrupts), then "his Nth goal" group 0x4D549C[min(goals, 6)]
    // unless the scorer's team now leads or trails by more than one.
    static constexpr int nth[] = {0xF, 0x3E0, 0x3E1, 0x3E2, 0x3E3, 0x3E4, 0x3E5};
    if (!fcdb(pid) || pid < 0) return false;
    int g = goals_[std::size_t(pid)];
    if (!g) return false;
    int t = teamOf(pid);
    if (unsigned(score_[std::size_t(1 - t)] - score_[std::size_t(t)]) > 1) return sayName(pid, 2);
    if (!sayName(pid, 2)) return false;
    say(nth[std::min(g, 6)], pid);
    return true;
}

void Director::goal(const MatchEvent& e) {
    // Crowd jump 0x4A2CD4(arg = scorer 0x65F288's team index, [[player + 0x20]], from 0x4D7FE8): 80 for an own
    // goal (0x65F284), 90 for the away team (arg 1), else 100; crowd state 0x667398 = 1; crowd event 2, then 4
    // for an own goal or 0xC for an away goal.
    bool og = e.ev.type == sim::EventType::OwnGoal;
    bool away = (e.ev.player >= 0 ? teamOf(e.ev.player) : int(e.ev.team)) == 1;
    int v = og ? 80 : away ? 90 : 100;
    level_ = target_ = v << 16;
    step_ = 0;
    crowdState_ = 1;
    emit(mk(Cue::Crowd, v, "0x4A2CD4 goal"));
    levelOut_ = v;
    crowdEvent(2);
    if (og) crowdEvent(4);
    else if (away) crowdEvent(0xC);
    phase_ = 0xD;
    // 0x4D7FE8, open-play branch 0x4D8AB7..0x4D8B7E: candidates by ball speed / shot geometry.
    int pid = e.ev.player;
    clearCandidates();
    int h = std::max(e.apexHeight, e.ballY);
    if (e.shotDistance < 0x690) {
        if (e.ballSpeed < 0x80000 && h < 0x30) {
            candidate(0x1F8, 0x25, pid);
            pick();
            return;
        }
        if (e.ballSpeed >= 0x1B0000) candidate(0x1EE, 0x1B, pid);
        if (e.ballSpeed >= 0xF0000 && e.shotLateral >= 0x1C8 + 0x20 && pid % 11 != 0) candidate(0x1F3, 0x20, pid);
        if (e.shotDistance >= 0x4B0 || e.ballSpeed >= 0x190000) candidate(0x1ED, 0x1A, pid);
        candidate(0x1EC, 0x1A, pid);
    } else {
        candidate(0x1F7, 0x24, pid); // long-range branch [group choice inferred, see MATCH_AUDIO.md]
    }
    // 0x4D8BC8: 48 % of the time the scorer's name instead of a candidate.
    if (rnd(100) < 0x30 && goalName(pid)) {
        say(goals_[std::size_t(std::max(pid, 0))] == 2 ? 0xF : 0x1A);
        return;
    }
    pick();
}

void Director::crowdReset() {
    // 0x4A2D68: 0x667399 = 0 (pre-roar), 0x667398 = 1, 0x66738C = 0, level / target 0x667384 / 0x667388 = 80
    // (16.16), 0x667390 = 80, then [0x5872CC](80, 80).
    level_ = target_ = 0x500000;
    step_ = 0;
    preRoar_ = 0, crowdState_ = 1;
    emit(mk(Cue::Crowd, 80, "0x4A2D68 crowd reset"));
    levelOut_ = 80;
}

int Director::keeperSaves(int pid) {
    // 0x4D7E30 (keeper-touch detector 0x4D7218 at 0x4D75B1): with the keeper's FCDB id (record +2), a keeper by
    // registration (0x4D7F04: record +0x13 = position for a club side, team record +0x6E, else +0x14 = second
    // position, == 0) and saves 0x65E200 + t*0x60C: with keeper touches 0x667150 + t*0x114 != 1 and 1 save, or
    // when the opponents have scored, only the name [0x5872A4](id, 2) and its result; otherwise
    // the name and, if it played, the saves-count line 0x4D54B4[min(saves, 16)] (0x5042F8), result 1.
    if (!world_ || pid < 0 || pid >= sim::kPlayers) return 0;
    const auto& w = *world_;
    const sim::PlayerState& p = w.players[std::size_t(pid)];
    if (fcdb(pid) == 0) return 0;
    const int t = p.team & 1;
    const auto& sheet = w.data->sheets[std::size_t(t)];
    if (p.dbPlayer < 0 || std::size_t(p.dbPlayer) >= sheet.squad.size()) return 0;
    const auto& rec = sheet.squad[std::size_t(p.dbPlayer)];
    if ((sheet.team.isClub ? rec.position : rec.position2) != 0) return 0;
    int saves = w.match.stats[t].f200;
    if (saves == 0) return 0;
    if ((w.commentary.stats[t][22][1] != 1 && saves == 1) || w.match.score[t == 0 ? 1 : 0] != 0)
        return sayName(pid, 2) ? 1 : 0;
    static constexpr std::uint16_t kSaves[17] = {0x3E5, 0x2DB, 0x2DC, 0x2DD, 0x2DE, 0x2DF, 0x2E0, 0x2E1, 0x2E2,
                                                 0x2E3, 0x2D5, 0x2D6, 0x2D7, 0x2D8, 0x2D9, 0x2DA, 0x2E4}; // 0x4D54B4, dword stride
    saves = std::min(saves, 16);
    if (!sayName(pid, 2)) return 0;
    say(kSaves[saves]);
    return 1;
}

void Director::keeper(const MatchEvent& e, int code) {
    // 0x4D7218: keeper SFX 0x4D7B84, crowd to 80 (0x4A2D68), outcome jump table 0x4D71EC.
    static constexpr int kind[] = {0x1B, 0x1B, 3, 0x1B, 3, 4, 0x21, 0x21, 3, 0x1B, 0x21};
    if (code < 0 || code > 10) return;
    ballSound(kind[code], e);
    crowdReset();
    int pid = e.ev.player;
    clearCandidates();
    switch (code) {
    case 0: case 1: case 3: // 0x4D753C
        if (e.shotDistance >= 0x690) candidate(0x34, kNoFollow, pid);
        crowdEvent(6);
        candidate(0x3EF, 0x37, pid);
        candidate(0x3F2, 0x38, pid);
        break;
    case 2: case 4: // 0x4D77C4 / 0x4D77B7
        candidate(0x3EE, 0x33, pid);
        break;
    case 5: // 0x4D7A40
        crowdEvent(6);
        if (e.ballSpeed >= 0x1B0000) candidate(0x430, kNoFollow, pid);
        candidate(0x3EE, 0x33, pid);
        break;
    case 6: candidate(0x3F8, 0x3C, pid); break;        // 0x4D79E1
    case 7: candidate(0x3F4, kNoFollow, pid); break;   // 0x4D797F
    case 8: candidate(0x3EB, kNoFollow, pid); break;   // 0x4D7954
    case 9: candidate(0x3F9, kNoFollow, pid); break;   // 0x4D77A8
    default: break;
    }
    pick();
    crowdEvent(teamOf(pid) == 0 ? 0xE : 5); // 0x4D7601..0x4D761D
}

void Director::foul(const MatchEvent& e) {
    // 0x4D9D20 without a card: class 2 -> 0x19F (+0x3D), otherwise 0x19C for a foul on a keeper, 0x19E.
    clearCandidates();
    int pid = e.ev.player;
    if (e.ev.a == 2) {
        candidate(0x19F, 0x3D, pid);
    } else {
        if (e.ev.b >= 0 && e.ev.b % 11 == 0) candidate(0x19C, kNoFollow, pid);
        candidate(0x19E, kNoFollow, pid);
    }
    pick();
}

void Director::woodwork(const MatchEvent& e, bool bar) {
    // 0x4D930C (post) / 0x4D9564 (crossbar), thud kind 0x1A (0x4759F9), crowd event 6.
    ballSound(0x1A, e);
    if (phase_ != 9) return;
    crowdEvent(6);
    clearCandidates();
    int pid = e.ev.player;
    if (bar) {
        candidate(0x37F, kNoFollow, pid);
    } else {
        candidate(0x383, kNoFollow, pid);
        candidate(0x29, kNoFollow, pid);
    }
    pick();
}

void Director::kick(const MatchEvent& e) {
    // 0x4A2F20: headers 0x2B; passes by power level (kinds 20..23, 0x13 -> 50 % 0x2C); powerful
    // kicks (power >= 0x1E0) by level (kinds 25..28). Level = 0x4A3140 over AUDSFX 0x134 rows.
    using T = sim::EventType;
    int kind;
    if (e.ev.type == T::Header) {
        kind = 0x2B;
    } else if (e.kickPower >= 0x1E0 && e.ev.type != T::Pass && e.ev.type != T::Cross) {
        kind = kBallKinds[25 + levelOf(e.kickPower, 3)];
    } else {
        kind = kBallKinds[20 + levelOf(e.kickPower, 0)];
        if (kind == 0x13 && (draw() & 1)) kind = 0x2C;
    }
    ballSound(kind, e);
}

void Director::onEvent(const MatchEvent& e) {
    using T = sim::EventType;
    setFrame(e.ev.frame);
    ballX_ = e.ballX;
    ballZ_ = e.ballZ;
    auto open = [&] { if (phase_ != 0xD && phase_ != 8 && phase_ < 0x10) phase_ = 9; };
    switch (e.ev.type) {
    case T::KickOff: phase_ = 0xC; whistle(0x22, "0x4731CB restart whistle"); break;
    case T::PeriodStart: phase_ = 0; break;
    case T::PeriodEnd: phase_ = 8; whistle(0x23, "0x47226B period whistle"); break;
    case T::MatchEnd: phase_ = 0x10; break;
    case T::Goal: case T::OwnGoal: {
        int t = e.ev.team;
        if (t == 0 || t == 1) ++score_[std::size_t(t)];
        if (e.ev.type == T::Goal && e.ev.player >= 0 && e.ev.player < 22) ++goals_[std::size_t(e.ev.player)];
        if (!world_) goal(e); // sink mode: the sim runs 0x4D7FE8 / 0x4D9000 through the sink
        break;
    }
    // Sink mode: the keeper (0x4D7218), foul / card (0x4D9D20) and woodwork (0x4D930C / 0x4D9564) detectors are
    // the sim's ports, which speak through candidate / pick / say / crowdEvent.
    case T::Save: if (!world_) keeper(e, e.outcome >= 0 ? e.outcome : 0); break;
    case T::Catch: if (!world_) keeper(e, e.outcome >= 0 ? e.outcome : 4); break;
    case T::Foul: phase_ = 0xA; whistle(0x22, "0x47334C foul whistle"); if (!world_) foul(e); break;
    case T::YellowCard: case T::RedCard:
        if (world_) break;
        // 0x4D9D20 card branch: second booking -> 0x3E9 (said directly), else 0x1A1 / 0x1A0.
        clearCandidates();
        if (e.ev.type == T::YellowCard && e.ev.b) say(0x3E9, e.ev.player);
        else candidate(e.ev.type == T::RedCard ? 0x1A0 : 0x1A1, kNoFollow, e.ev.player);
        pick();
        break;
    case T::ThrowIn: phase_ = 1; break;
    case T::Corner: phase_ = 2; break;
    case T::GoalKick: phase_ = 3; break;
    case T::FreeKick: phase_ = 4; break;
    case T::Penalty: phase_ = 5; break;
    case T::Offside: phase_ = 0xB; whistle(0x22, "0x4736F8 offside whistle"); break;
    case T::PostHit: if (!world_) woodwork(e, false); break;
    case T::BarHit: if (!world_) woodwork(e, true); break;
    case T::Pass: case T::Cross: case T::Shot: case T::Header: case T::Clearance: case T::KeeperThrow: case T::KeeperKick:
        open();
        if (!world_) kick(e); // sink mode: 0x4A2F20 is called by Kick_execute (DirectorSink::call)
        break;
    case T::Trigger: // one-shot handlers 0x4A1698 / 0x4A16BC set 0x6673D9 bit 0 / 1 and unregister (0x474B54)
        for (int k = 0; k < 2; ++k)
            if (e.ev.a == 0x23 + k && chantHooks_[std::size_t(k)]) chantHooks_[std::size_t(k)] = false, chantFlags_ |= std::uint8_t(1 << k);
        break;
    case T::Possession:
        open();
        possessor_ = e.ev.a;
        break; // carrier naming 0x505268 comes from the sim's tracker 0x46A9C4 / 0x4D9968 (nameCarrier)
    case T::ActionKind: // commentary ring 0x505084 / 0x505188 from the sim sites; 0x53F29B is followed by crowd event 0
        if (world_) break; // sink mode: the sim keeps the ring and raises the crowd event itself
        ringWrite(e.ev.player, e.ev.a, e.slot);
        if (e.ev.a == 3) crowdEvent(0); // 0x53F2A2
        break;
    default: break;
    }
}

// ---- sim commentary sink ---------------------------------------------------------------------------

MatchEvent matchEvent(const sim::World& w, const sim::SimEvent& e) {
    MatchEvent m;
    m.ev = e;
    m.ballX = w.ball.posI.x, m.ballY = w.ball.posI.y, m.ballZ = w.ball.posI.z;
    m.ballSpeed = w.ball.speed;       // 0x668460
    m.apexHeight = w.ball.apexHeight; // 0x668470
    if (e.player >= 0 && e.player < sim::kPlayers) m.slot = w.players[std::size_t(e.player)].slot; // +0x008
    using T = sim::EventType;
    if ((e.type == T::Goal || e.type == T::OwnGoal) && e.player >= 0 && e.player < sim::kPlayers) {
        // 0x4D7FE8 measures from the scorer's posI (+0xD4) when he is not the remembered commentary
        // kicker 0x667294 (CommentaryState::kicker) to the goal the ball entered.
        const sim::Vec3 goal{0, 0, w.pitch.goalLineZ[w.ball.posI.z > 0 ? 1 : 0]};
        const sim::OctDist d = sim::octDistance(w.players[std::size_t(e.player)].posI, goal);
        m.shotDistance = d.dist;
        m.shotLateral = std::abs(d.dx);
    }
    if (e.type == T::Pass || e.type == T::Cross || e.type == T::Shot || e.type == T::Header || e.type == T::Clearance) {
        if (e.player >= 0 && e.player < sim::kPlayers) m.kickPower = w.players[std::size_t(e.player)].kick.vec.dist; // player +0x198
    }
    return m;
}

Director::Live DirectorSink::live() const {
    const sim::World& w = *w_;
    Director::Live l;
    l.phase = w.match.phase, l.ballX = w.ball.posI.x, l.ballZ = w.ball.posI.z;
    l.ballFlags = w.ball.flags, l.periodType = w.match.periodType;
    l.possessor = w.ball.possessor, l.prevPossessor = w.ball.prevPossessor;
    if (l.possessor >= 0) {
        const auto& p = w.players[std::size_t(l.possessor)];
        l.possKeeper = p.slot == 0;
        l.possSide = (p.posI.z >= 0 ? 1 : 0) == w.teams[std::size_t(p.team)].side; // 0x4A1B29
    }
    l.goalAhead = sim::Ball_markerInForecast(w, 0); // stamp[6] 0x669070 in the forecast (0x4A1F5D)
    l.ballInPenaltyArea = sim::Pitch_inPenaltyArea(w, w.ball.posI); // 0x455D98
    const auto& c = w.commentary;
    l.duckFlags = {c.f308 != 0, c.f334 != 0, c.f368 != 0, c.f30c != 0};
    l.camX = camX_, l.camZ = camZ_, l.camYaw = camYaw_;
    return l;
}

void DirectorSink::drain() {
    if (!w_) return;
    d_.setLive(live());
    for (; seen_ < w_->events.size(); ++seen_) d_.onEvent(matchEvent(*w_, w_->events[seen_]));
    // Sim_frame (0x455135) advances totalFrames before the speech cooldown check (0x504573).
    d_.setFrame(std::uint32_t(w_->time.totalFrames));
}

void DirectorSink::attach(sim::World& w) {
    w_ = &w;
    seen_ = w.events.size();
    d_.attachWorld(w);
}
void DirectorSink::clear() { drain(), d_.clearCandidates(); }
void DirectorSink::candidate(int group, int follow, int player) { drain(), d_.candidate(group, std::uint16_t(follow), player); }
void DirectorSink::pick() { drain(), d_.pick(); }
void DirectorSink::say(int group, int player) { drain(), d_.say(group, player); }
void DirectorSink::crowdEvent(int e) { drain(), d_.crowdEvent(e); }
void DirectorSink::nameCarrier(int player) { drain(), d_.nameCarrier(player); }
int DirectorSink::lastGroup() { drain(); return d_.lastGroup(); }
int DirectorSink::candidateCount() { drain(); return d_.candidateCount(); }
void DirectorSink::frame() { drain(), d_.simFrame(live()); }
int DirectorSink::call(std::uint32_t fn, int player) {
    drain();
    switch (fn) {
    case 0x46A4F4: d_.loadReset(); return 0;
    case 0x46A704: d_.initReset(); return 0;
    case 0x46A760: d_.periodStart(w_->match.periodIndex); return 0;
    case 0x4A2F20: d_.kickSound(player); return 0;
    case 0x4A2DB0: case 0x4A2E20: case 0x4A2EA8: d_.playerThud(fn, player); return 0;
    case 0x480570: d_.substitution(player); return 0;
    case 0x4805B0: return d_.subSpeech();
    case 0x463004: d_.scriptSound(player); return 0x13; // AI-script sound event (player = id); EAX = event type
    case 0x4A3128: { // queued by 0x4A2F20: ball sound 0x24 at the ball, done
        sim::SimEvent e{};
        e.frame = std::uint32_t(w_->time.totalFrames);
        d_.ballSound(0x24, matchEvent(*w_, e));
        return 1;
    }
    case 0x4A2ED4: { // Ball code: thud at the ball for the apex 0x667018
        sim::SimEvent e{};
        e.frame = std::uint32_t(w_->time.totalFrames);
        d_.thud(matchEvent(*w_, e), w_->commentary.maxApex);
        return 0;
    }
    case 0x4A2818: { // ball sound `player` = kind at the ball (post / bar 0x1A after 0x4759F4 / 0x475A3B)
        sim::SimEvent e{};
        e.frame = std::uint32_t(w_->time.totalFrames);
        d_.ballSound(player, matchEvent(*w_, e));
        return 0;
    }
    case 0x48067C: d_.goalTime(); return 0;
    case 0x4806EC: d_.scoreLine(); return 0;
    case 0x48082C: d_.clockLine(); return 0;
    case 0x4803E0: d_.shootoutKick(player); return 0;
    case 0x480958: d_.line480958(); return 0;
    case 0x46C4E4: d_.earlyPeriod(); return 0;
    case 0x504348: d_.flushDeferred(); return 0;
    case 0x4A2D68: d_.crowdReset(); return 0;
    case 0x4D7E30: return d_.keeperSaves(player);
    case 0x46C704: case 0x46C81C: case 0x46C874: case 0x46C8B4: case 0x46C8F4: d_.periodEnd(fn); return 0;
    case 0x46C544: case 0x46C7DC: return d_.queueCallback(fn);
    default:
        // 0x46B2E6 (table 0x46B010 [5]) is a label inside the intro 0x46B0BC (its stage cases start at 0x46B024 =
        // [5]), not a period-end function; nothing else reaches the sink.
        return 1;
    }
}

} // namespace f99::audio::match
