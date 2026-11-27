// Match audio director: see match_audio.hpp and docs/MATCH_AUDIO.md (addresses refer to FIFA99.EXE v1.1).
#include "f99/audio/match_audio.hpp"
#include "f99/formats/big.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>

namespace f99::audio::match {

namespace {
enum class CrowdAction : std::uint8_t { Calm, Hold, InPlay, Peak15, Follow60, Low5, Peak6 };
#include "aiaud_tables.inc"

constexpr int kFallbackGroup = 0x433; // queued after every 0x50459C phrase (0x43496A)

AudioData::Bytes readFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    return std::make_shared<const std::vector<std::uint8_t>>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// AUDSFX.W fields (offsets = exe address - 0x58F688).
std::uint32_t sfxU8(const std::vector<std::uint8_t>& a, std::size_t o) { return o < a.size() ? a[o] : 0; }
std::uint32_t sfxU16(const std::vector<std::uint8_t>& a, std::size_t o) { return sfxU8(a, o) | sfxU8(a, o + 1) << 8; }
std::uint32_t sfxU32(const std::vector<std::uint8_t>& a, std::size_t o) { return sfxU16(a, o) | sfxU16(a, o + 2) << 16; }

Entry mk(Cue c, std::int32_t value, const char* why, std::uint32_t frames = 0, float gain = 1, float pan = 0, std::uint8_t bank = 0) {
    Entry e;
    e.cue = c, e.value = value, e.why = why, e.frames = frames, e.gain = gain, e.pan = pan, e.bank = bank;
    return e;
}

std::int32_t octDist(std::int32_t x, std::int32_t z) { // 0x479570 octagonal length
    x = std::abs(x), z = std::abs(z);
    return x > z ? x + z / 2 : z + x / 2;
}
} // namespace

const char* srcName(Src s) {
    constexpr const char* k[] = {"phrase", "team", "player", "stitched"};
    return k[int(s)];
}
const char* cueName(Cue c) {
    constexpr const char* k[] = {"speech", "speech_stop", "crowd", "crowd_event", "duck", "sfx", "whistle",
                                 "chant_start", "chant_volume", "chant_stop", "crowd_seq", "crowd_start"};
    return k[int(c)];
}

// ---- data ---------------------------------------------------------------------------------------

AudioData AudioData::load(const std::filesystem::path& gameDir, int gameSet, int plrsSet) {
    AudioData d;
    auto a = gameDir / "DATA" / "AUDIO";
    auto inf = readFile(a / "SPEECH" / "SPEECH.INF");
    d.inf = formats::SpeechInf::parse(*inf);
    d.speech = readFile(a / "SPEECH" / "SPEECH.STR");
    d.players = readFile(a / "SPEECH" / "PLAYERS.STR");
    d.teams = readFile(a / "SPEECH" / "TEAMS.STR");
    d.stitched = readFile(a / "SPEECH" / "STITCHED.STR");
    d.playersOff = formats::SpeechOffIndex::parse(*readFile(a / "SPEECH" / "PLAYERS.OFF"));
    d.teamsOff = formats::SpeechOffIndex::parse(*readFile(a / "SPEECH" / "TEAMS.OFF"));
    d.stitchedOff = formats::SpeechOffIndex::parse(*readFile(a / "SPEECH" / "STITCHED.OFF"));
    d.audsfx = *readFile(gameDir / "DATA" / "CMN" / "AIAUD" / "AUDSFX.W");
    d.game = readFile(a / "SFXS" / (std::string("GAME0") + (gameSet ? '1' : '0') + ".BNK"));
    d.plrs = readFile(a / "SFXS" / (std::string("PLRS0") + (plrsSet ? '1' : '0') + ".BNK"));
    d.crowdBnk = readFile(a / "CRWD" / "CROWD.BNK");
    d.gameBnk = formats::Bnk::parse(*d.game);
    d.plrsBnk = formats::Bnk::parse(*d.plrs);
    d.crowdBank = formats::Bnk::parse(*d.crowdBnk);
    d.crowdCrd = formats::Crd::parse(*readFile(a / "CRWD" / "CROWD.CRD"));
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
    if (!d.chantBanks.empty()) d.chantEam = readFile(d.chantDir / "CHANT.EAM");
    // 0x4331A8: CMIDI.BNK, then CRWD.BIG / COMO.BIG (table 0x57E734) via 0x432C54.
    d.cmidi = readFile(a / "CRWD" / "CMIDI.BNK");
    d.cmidiBnk = formats::Bnk::parse(*d.cmidi);
    d.crwdBig = readFile(a / "CRWD" / "CRWD.BIG");
    d.comoBig = readFile(a / "CRWD" / "COMO.BIG");
    auto entries = [](std::span<const std::uint8_t> b) { // 0x462040 count / 0x461F60 entry i
        std::vector<std::span<const std::uint8_t>> v;
        for (const auto& e : formats::BigArchive::parse(b).entries) v.push_back(formats::BigArchive::payload(b, e));
        return v;
    };
    for (auto g : entries(*d.crwdBig)) d.crowdSeqs.push_back(entries(g));
    d.crowdSeqs.push_back(entries(*d.comoBig));
    return d;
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
    // 0x431E68 (patterns 0x431F78, bank sort 0x4320B8; skipped in training), then 0x46A4F4: 0x46A534 draws the
    // commentary timers 0x66733C = 0xF0 + rand % 0x169 and 0x667340 = 0xB4 + rand % 0xB5 (their users are not
    // ported), 0x4A115C shuffles the variant permutation (largest variant count, 0x4A10EC), 0x4A111C puts every
    // group's cursor at a random position.
    if (opt_.chants) initChants();
    rnd(0x169), rnd(0xB5);
    std::uint8_t maxV = 0;
    for (int g = 0; g < kGroups; ++g) maxV = std::max<std::uint8_t>(maxV, std::uint8_t(data_.variants(g)));
    perm_.resize(maxV);
    for (std::uint8_t i = 0; i < maxV; ++i) perm_[i] = i;
    for (std::size_t i = 0; i < perm_.size(); ++i) std::swap(perm_[i], perm_[rnd(maxV)]);
    for (auto& g : groups_) g.cursor = maxV ? std::uint8_t(rnd(maxV)) : 0;
    // Match intro 0x46B0BC (from the loader 0x40A4AB): crowd start callback 0x433030(AUDSFX u16 0xC0) ->
    // SNDcrowdstart(0x4354D0(2, v)); the intro's speech (0x433, 0x276 / 0x2B2, 0x20C) is not ported.
    if (!data_.audsfx.empty())
        emit(mk(Cue::CrowdStart, int(sfxU16(data_.audsfx, 0xC0)) * opt_.sfxVolume * 100 * 127 / 1000000, "0x46B0FE crowd start"));
    setCrowdMode(0); // 0x4A1498 at the period-0 start (0x454CC2): mode table 0x4A12D0[0x65F224 = 0] = 0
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
    const AudioData::Bytes* file = nullptr;
    std::size_t off = 0;
    switch (f.src) {
    case Src::Phrase:
        file = &data_.speech;
        if (f.id < data_.inf.offsets.size()) off = data_.inf.offsets[f.id];
        break;
    case Src::TeamName: {
        file = &data_.teams;
        auto c = data_.teamsOff.clips(f.id);
        if (f.clip < c.size()) off = c[f.clip];
        break;
    }
    case Src::PlayerName: {
        file = &data_.players;
        auto c = data_.playersOff.clips(f.id);
        if (f.clip < c.size()) off = c[f.clip];
        break;
    }
    case Src::Stitched: {
        file = &data_.stitched;
        auto c = data_.stitchedOff.clips(f.id);
        if (!c.empty()) off = c[0];
        break;
    }
    }
    if (!file || !*file || (*file)->empty()) return data_.fallbackFrames;
    auto s = formats::parseSchl(**file, off);
    auto rate = s.header.sampleRate ? s.header.sampleRate : 22050;
    return std::uint32_t((std::uint64_t(s.header.numSamples) * kFps + rate - 1) / rate);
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
    }
    if (frags.empty()) return false;
    std::uint32_t t = std::max(frame_, speechEnd_);
    for (auto& f : frags) {
        Entry e = mk(Cue::Speech, 0, why, fragmentFrames(f));
        e.frame = t, e.frag = f;
        t += e.frames;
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

void Director::duck() {
    // 0x4A38F8 -> callback 0x43506C: crowd cut = 40 + (level - c0) * 20 / (c1 - c0), level clamped to
    // [c0, c1] (AUDSFX.W 0xC2/0xC3); 40 with the ball in a penalty area (0x455D98 [inferred]).
    // Fade 0x24 frames down, 0x5A frames back up.
    int c0 = int(sfxU8(data_.audsfx, 0xC2)), c1 = int(sfxU8(data_.audsfx, 0xC3));
    int l = std::clamp(level_ >> 16, c0, std::max(c0, c1));
    float k = c1 > c0 ? 20.0f / float(c1 - c0) : 0.0f;
    int cut = int(std::lround(float(l - c0) * k + 40.0f));
    if (std::abs(ballZ_) >= opt_.halfLength - 0x360 && std::abs(ballX_) <= 0x420) cut = 0x28;
    emit(mk(Cue::Duck, cut, "0x4A38F8 duck", 0x24));
}

bool Director::say(int g, int pid) {
    // 0x5042F8 (the deferral to 0x66736C/0x667374 while DAT_00667368 is set is not modelled).
    g = remap(g);
    if (check(g) != Check::Ok) return false;
    int v = variant(g);
    duck();
    bool ok = playGroup(g, v, pid, kAudspc[g][1]);
    if (ok) lastGroup_ = g;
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
    // 0x432F14: needs the crowd sequences and channel-2 volume 0x4354D0(2, v) > 0; random sequence of the event's
    // group (0x461F60 / 0x462040), SNDcrowdevent 0x49D000 swell, sequence start 0x432D9C.
    if (data_.crowdSeqs.size() <= std::size_t(code) || v * opt_.sfxVolume * 100 * 127 / 1000000 <= 0) return;
    auto& g = data_.crowdSeqs[std::size_t(code)];
    auto pick = rnd(std::uint32_t(g.size()));
    emit(mk(Cue::CrowdEvent, code, "0x49D000 crowd event"));
    crowdSeq(int(code) << 8 | int(pick), v);
}

void Director::crowdSeq(int sel, int raw) {
    // 0x432D9C: SNDseqplayPVB 0x49C5D8 at volume 0, SNDseqautovol 0x49AC60(0x10 ticks, 0x4354D0(2, raw)).
    Entry e = mk(Cue::CrowdSeq, raw * opt_.sfxVolume * 100 * 127 / 1000000, "0x432D9C crowd sequence", 0x10);
    e.bank = std::uint8_t(sel >> 8), e.chant = sel & 0xFF, e.tick = sndTick(frame_);
    emit(std::move(e));
}

void Director::crowdSfx(int raw) {
    // p4 0x432F88: channel-2 volume > 0, then a random COMO.BIG sequence.
    if (data_.crowdSeqs.size() < 17 || raw * opt_.sfxVolume * 100 * 127 / 1000000 <= 0) return;
    auto pick = rnd(std::uint32_t(data_.crowdSeqs[16].size()));
    crowdSeq(16 << 8 | int(pick), raw);
}

void Director::ballSound(int kind, const MatchEvent& e) {
    // 0x4A2818: per-kind class gap (0x4A2A24), distance volume (0x4A2A7C, listener at the centre
    // spot), height factor for kinds 0-2/0x11/0x12, per-kind gain (AUDSFX 0x16A) and master (0x1D8).
    if (kind < 0 || kind >= int(hitLast_.size()) || data_.audsfx.empty()) return;
    auto cls = sfxU8(data_.audsfx, 0xFC + std::size_t(kind)) & 15;
    if (hitLast_[std::size_t(kind)] && frame_ - hitLast_[std::size_t(kind)] < kHitClassGap[cls]) return;
    hitLast_[std::size_t(kind)] = frame_ ? frame_ : 1;
    int vmin = int(sfxU16(data_.audsfx, 0x160)), vmax = int(sfxU16(data_.audsfx, 0x162));
    int v = std::clamp(vmax - (vmax - vmin) * octDist(e.ballX, e.ballZ) / 0x9C0, std::min(vmin, vmax), std::max(vmin, vmax));
    if (kind <= 2 || kind == 0x11 || kind == 0x12) {
        // 0x4A2B70(0x46, 100, lo, hi, height): 70..100 % between the AUDSFX height bounds [interpolation inferred].
        static constexpr std::size_t lohi[][2] = {{0x14C, 0x150}, {0x14C, 0x150}, {0x150, 0x154}, {0x158, 0x15C}, {0x158, 0x15C}};
        auto row = kind <= 2 ? kind : kind - 0x11 + 3;
        int lo = int(sfxU32(data_.audsfx, lohi[row][0])), hi = int(sfxU32(data_.audsfx, lohi[row][1]));
        int h = std::max(e.apexHeight, e.ballY);
        int pct = hi > lo ? 70 + 30 * std::clamp(h - lo, 0, hi - lo) / (hi - lo) : 100;
        v = v * pct / 100;
    }
    v = v * int(sfxU16(data_.audsfx, 0x16A + 2 * std::size_t(kind))) / 100;
    v = v * int(sfxU16(data_.audsfx, 0x1D8)) / 100;
    float pan = std::clamp(float(e.ballX) / float(opt_.halfWidth), -1.0f, 1.0f); // 0x4A2AD8 [inferred]
    emit(mk(Cue::Sfx, kind, "0x4A2818 ball sound", 0, std::clamp(float(v) / 127.0f, 0.0f, 1.0f), pan));
}

void Director::whistle(int patch, const char* why) { emit(mk(Cue::Whistle, patch, why)); }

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
        } else if (!jumped_) { // one jump per possession: 100 when the ring's current entry is kind 7, else 30 %
            int who = holder >= 0 ? holder : live_.prevPossessor;
            jumped_ = true;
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
    if ((level_ >> 16) <= 20 || jumped_ || who < 0 || phase_ != 9) return;
    if (!(ballFlags_ & 4) && !live_.goalAhead && !ringHas(who, 5)) return;
    int v = ringHas(who, 7) ? 100 : (level_ >> 16) * 30 / 100;
    jumped_ = true;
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

bool Director::ringHas(int pid, int kind) const { return ring_[ringIdx_].kind == kind && ring_[ringIdx_].pid == pid; }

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
    emit(mk(Cue::Sfx, std::int32_t(rnd(0x11)), "0x4A171C player shout", 0, std::clamp(float(v) / 127.0f, 0.0f, 1.0f),
            float(pan) / 127.0f, 1));
}

void Director::update(std::uint32_t frame) {
    Live l = live_;
    l.phase = phase_, l.ballX = ballX_, l.ballZ = ballZ_, l.ballFlags = ballFlags_, l.periodType = periodType_, l.possessor = possessor_;
    update(frame, l);
}

void Director::update(std::uint32_t frame, const Live& live) {
    // 0x4A16E0 per frame: mode transition 0x4A18F8, crowd function 0x6673A4, chant function 0x6673B4,
    // callback 0x6673C4, player shouts 0x4A171C; the chant service runs after (0x435554).
    phase_ = live.phase, ballX_ = live.ballX, ballZ_ = live.ballZ, ballFlags_ = live.ballFlags, periodType_ = live.periodType;
    live_ = live;
    setFrame(frame);
    if (data_.audsfx.empty()) return; // synthetic data without AUDSFX.W: no crowd machine
    if (crowdMode_ == 0 && phase_ == 9) setCrowdMode(1);
    else if ((crowdMode_ == 1 || crowdMode_ == 2) && (phase_ == 0x10 || phase_ == 0x11)) setCrowdMode(3);
    crowdFn();
    chantUpdate(live);
    crowdCallback();
    shout();
    if (!data_.chantBanks.empty()) chantService();
}

// ---- chants -------------------------------------------------------------------------------------

std::uint32_t Director::sfxRange(std::size_t lo) {
    auto a = sfxU32(data_.audsfx, lo), b = sfxU32(data_.audsfx, lo + 4);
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
        auto r = rng_.next() & 1;
        pat[1 + r] = fmt("cl%04.4u", teams_.league[0]), pat[2 - r] = "cl000000";
    }
    if (teams_.team[0] != teams_.team[1]) {
        pat[3] = fmt("c0%4.4u", teams_.team[0]), pat[4] = fmt("c0%4.4u", teams_.team[1]);
    } else {
        auto r = rng_.next() & 1;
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
    if (chantBanks_.empty() || chantPending_.size() + chantActive_.size() >= 3) return false;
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
            auto v = std::int32_t(q.vol * opt_.sfxVolume * 100 * 127 / 1000000);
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
        bool in = std::abs(l.ballZ) <= opt_.halfLength && std::abs(l.ballX) < opt_.halfWidth; // 0x455D98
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

void Director::keeper(const MatchEvent& e, int code) {
    // 0x4D7218: keeper SFX 0x4D7B84, crowd to 80 (0x4A2D68), outcome jump table 0x4D71EC.
    static constexpr int kind[] = {0x1B, 0x1B, 3, 0x1B, 3, 4, 0x21, 0x21, 3, 0x1B, 0x21};
    if (code < 0 || code > 10) return;
    ballSound(kind[code], e);
    level_ = target_ = 0x500000; // 0x4A2D68: also pre-roar state 0x667399 = 0, crowd state 1
    step_ = 0;
    preRoar_ = 0, crowdState_ = 1;
    emit(mk(Cue::Crowd, 80, "0x4A2D68 save"));
    levelOut_ = 80;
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

void Director::possession(const MatchEvent& e) {
    // 0x505268: name the new ball carrier.
    int p = e.ev.a;
    if (p < 0 || p >= 22) return;
    if (p != namePid_) { nameAttack_ = false; namePid_ = -1; }
    bool prev = nameAttack_;
    if (p % 11 == 0 || frame_ - lastSpeech_ < 300) return; // [p+8]: keepers excluded [inferred]
    bool attack = (teamOf(p) == 0) == (e.ballZ > 0);       // opposition half [side inferred]
    nameAttack_ = attack;
    if (attack == prev && p == nameLast_) return;
    if (!attack && frame_ - lastName_ < 0xB4) return;
    if (p == namePid_ && frame_ - lastName_ < 0xB4) { nameAttack_ = prev; return; }
    if (p == namePid_ || attack || rnd(100) < 0x55) {
        duck();
        if (!sayName(p, 0)) { nameAttack_ = prev; return; }
        lastName_ = frame_;
        namePid_ = nameLast_ = p;
    }
}

void Director::kick(const MatchEvent& e) {
    // 0x4A2F20: headers 0x2B; passes by power level (kinds 20..23, 0x13 -> 50 % 0x2C); powerful
    // kicks (power >= 0x1E0) by level (kinds 25..28). Level = 0x4A3140 over AUDSFX 0x134 rows.
    using T = sim::EventType;
    auto level = [&](std::int32_t v, std::size_t row) {
        int l = 0;
        if (v > std::int32_t(sfxU32(data_.audsfx, 0x134 + row * 4))) return 0;
        do ++l; while (l < 3 && v <= std::int32_t(sfxU32(data_.audsfx, 0x134 + (row + std::size_t(l)) * 4)));
        return l;
    };
    int kind;
    if (e.ev.type == T::Header) {
        kind = 0x2B;
    } else if (e.kickPower >= 0x1E0 && e.ev.type != T::Pass && e.ev.type != T::Cross) {
        kind = kBallKinds[25 + level(e.kickPower, 3)];
    } else {
        kind = kBallKinds[20 + level(e.kickPower, 0)];
        if (kind == 0x13 && (rng_.next() & 1)) kind = 0x2C;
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
        goal(e);
        break;
    }
    case T::Save: keeper(e, e.outcome >= 0 ? e.outcome : 0); break;
    case T::Catch: keeper(e, e.outcome >= 0 ? e.outcome : 4); break;
    case T::Foul: phase_ = 0xA; whistle(0x22, "0x47334C foul whistle"); foul(e); break;
    case T::YellowCard: case T::RedCard:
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
    case T::PostHit: woodwork(e, false); break;
    case T::BarHit: woodwork(e, true); break;
    case T::Pass: case T::Cross: case T::Shot: case T::Header: case T::Clearance: case T::KeeperThrow: case T::KeeperKick:
        open();
        kick(e);
        break;
    case T::Trigger: // one-shot handlers 0x4A1698 / 0x4A16BC set 0x6673D9 bit 0 / 1 and unregister (0x474B54)
        for (int k = 0; k < 2; ++k)
            if (e.ev.a == 0x23 + k && chantHooks_[std::size_t(k)]) chantHooks_[std::size_t(k)] = false, chantFlags_ |= std::uint8_t(1 << k);
        break;
    case T::Possession:
        open();
        possessor_ = e.ev.a;
        possession(e);
        break;
    case T::ActionKind: // commentary ring 0x505084 / 0x505188 from the sim sites; 0x53F29B is followed by crowd event 0
        ringWrite(e.ev.player, e.ev.a, e.slot);
        if (e.ev.a == 3) crowdEvent(0); // 0x53F2A2
        break;
    default: break;
    }
}

} // namespace f99::audio::match
