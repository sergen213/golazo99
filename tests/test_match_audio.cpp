// Match audio director rules on synthetic speech data: AIAUD cooldowns/probability/global gaps
// (0x5044CC), queue modes and interruption (0x434CDC/0x434D1C), candidate choice (0x504128),
// name stitching handlers (0x434A6C / 0x434C58), group remap (0x504648).
#include "check.hpp"
#include "f99/audio/match_audio.hpp"
#include "f99/sim/world.hpp"
#include <algorithm>

using namespace f99::audio::match;

static AudioData synthetic() {
    AudioData d;
    constexpr int groups = 1101, per = 2;
    for (int g = 0; g < groups; ++g) d.inf.groupStart.push_back(std::uint16_t(g * per));
    d.inf.offsets.assign(groups * per, 0);
    d.inf.flags.assign(groups * per, 0x80);
    d.teamsOff.clipsPerId = 5;
    d.teamsOff.ids = {98, 99};
    d.teamsOff.offsets.assign(10, 0);
    d.playersOff.clipsPerId = 2;
    d.playersOff.ids = {500, 501};
    d.playersOff.offsets.assign(4, 0);
    d.stitchedOff.clipsPerId = 1;
    d.stitchedOff.ids = {500};
    d.stitchedOff.offsets.assign(1, 0);
    d.fallbackFrames = 60;
    return d;
}

static Teams teams() {
    Teams t;
    t.team = {98, 99};
    t.player[9] = 500;  // home striker
    t.player[20] = 501; // away striker
    return t;
}

static int findGroup(auto pred) {
    for (int g = 0; g < kGroups; ++g)
        if (pred(rule(g))) return g;
    return -1;
}

static std::vector<Entry> speech(const Director& d) {
    std::vector<Entry> r;
    for (auto& e : d.timeline())
        if (e.cue == Cue::Speech && !e.cancelled) r.push_back(e);
    return r;
}

int main() {
    // rand 0x49715C after 0x4971C2(12345 << 25): the unicorn oracle's values (as in test_frontend_audio).
    f99::audio::Rand49715c r(12345u << 25);
    for (std::uint32_t w : {0x019A51EDu, 0x814EA7F6u, 0xD827F7E3u, 0x92B65639u, 0xB71B3FFBu}) CHECK(r.next() == w);
    auto data = synthetic();
    // Known rows of the exe table (0x58E984).
    CHECK(rule(0).percent == 100 && rule(1).cooldownClass == 0xE && rule(1).mode == 1);
    CHECK(rule(424).mode == 2 && rule(426).mode == 2); // differs from AUDSPC.WB
    CHECK(cooldownFrames(1) == 120 && cooldownFrames(13) == 162000 && cooldownFrames(14) == 0xFFFFFFFF);

    // Cooldown: a queued (mode 1), always-on group with class c rests kCooldown[c] frames.
    int g = findGroup([](Rule r) { return r.mode == 1 && r.percent == 100 && r.cooldownClass > 0 && r.cooldownClass < 6; });
    CHECK(g >= 0);
    std::uint32_t cd = cooldownFrames(rule(g).cooldownClass);
    {
        Director d(data, teams());
        d.setFrame(1000);
        CHECK(d.say(g));
        CHECK(d.playCount(g) == 1 && d.lastPlayed(g) == 1000);
        d.setFrame(1000 + cd - 1);
        CHECK(!d.say(g));
        d.setFrame(1000 + cd);
        CHECK(d.say(g));
        CHECK(speech(d).size() == 2);
    }
    // The group cooldown reads the sim clock before the commentary update, even on eventless frames.
    auto cooldown = [&](bool event) {
        Director d(data, teams());
        f99::sim::World w{};
        w.rand2.s = d.randState();
        DirectorSink sink(d);
        sink.attach(w);
        w.time.totalFrames = 1000;
        w.emit(f99::sim::EventType::Trigger);
        sink.say(g, -1);
        CHECK(d.lastPlayed(g) == 1000);
        w.time.totalFrames += int(cd) - 1;
        w.emit(f99::sim::EventType::Trigger);
        sink.say(g, -1);
        CHECK(d.playCount(g) == 1);
        ++w.time.totalFrames;
        if (event) w.emit(f99::sim::EventType::Trigger);
        sink.say(g, -1);
        const auto cues = speech(d);
        CHECK(cues.size() == 2 && cues.back().frame == 1000 + cd && d.lastPlayed(g) == 1000 + cd);
        return w.rand2.s;
    };
    CHECK(cooldown(false) == cooldown(true));
    // Class 0xE: once per match.
    int once = findGroup([](Rule r) { return r.cooldownClass == 0xE && r.percent == 100 && r.mode == 1; });
    CHECK(once >= 0);
    {
        Director d(data, teams());
        d.setFrame(5000);
        CHECK(d.say(once));
        d.setFrame(5000 + 200000);
        CHECK(!d.say(once));
    }
    // Mode 0: refused while speech plays, within 60 frames of the last speech, and within 90 of a name.
    int m0 = findGroup([](Rule r) { return r.mode == 0 && r.percent == 100 && r.cooldownClass == 0; });
    CHECK(m0 >= 0);
    {
        Director d(data, teams());
        d.setFrame(1000);
        CHECK(d.say(g));                    // one 60-frame fragment: busy until 1060
        CHECK(d.speechBusyUntil() == 1060);
        d.setFrame(1059);
        CHECK(!d.say(m0));                  // queue busy (and < 60 frames after the last request)
        d.setFrame(1061);
        CHECK(d.say(m0));                   // silent again, 61 frames after the last request
        d.setFrame(2000);
        CHECK(d.sayName(9, 0));             // name call into silence
        CHECK(speech(d).back().frag.src == Src::PlayerName && speech(d).back().frag.id == 500);
    }
    // Mode 2 interrupts: queued fragments after "now" are cancelled and a stop is emitted.
    int m2 = findGroup([](Rule r) { return r.mode == 2 && r.percent == 100 && r.cooldownClass == 0; });
    CHECK(m2 >= 0);
    {
        Director d(data, teams());
        d.setFrame(1000);
        CHECK(d.say(g));
        int g2 = findGroup([&](Rule r) { return r.mode == 1 && r.percent == 100 && r.cooldownClass == 0; });
        CHECK(g2 >= 0 && g2 != g && d.say(g2));
        auto busy = d.speechBusyUntil();
        CHECK(busy > 1060);
        d.setFrame(1010);
        CHECK(d.say(m2));
        bool stopped = std::any_of(d.timeline().begin(), d.timeline().end(), [](auto& e) { return e.cue == Cue::SpeechStop && e.frame == 1010; });
        CHECK(stopped);
        auto s = speech(d);
        CHECK(s.back().frame == 1010 && s.back().frag.group == m2);
        for (auto& e : d.timeline())
            if (e.cue == Cue::Speech && e.frag.group != m2 && e.frame > 1010) CHECK(e.cancelled);
    }
    // Probability: a 50 % group plays about half of the time.
    int p50 = findGroup([](Rule r) { return r.percent == 50 && r.mode == 1 && r.cooldownClass == 0; });
    CHECK(p50 >= 0);
    {
        Options opt;
        opt.seed = 7;
        Director d(data, teams(), opt);
        int ok = 0;
        for (int i = 0; i < 400; ++i) {
            d.setFrame(10000 + std::uint32_t(i) * 10);
            ok += d.check(p50) == Director::Check::Ok;
        }
        CHECK(ok > 150 && ok < 250);
    }
    // Candidates: the least played wins; the follow-up group is requested after it.
    {
        Director d(data, teams());
        int a = g, b = findGroup([&](Rule r) { return r.mode == 1 && r.percent == 100 && r.cooldownClass == 0; });
        CHECK(b >= 0 && b != a);
        d.setFrame(1000);
        CHECK(d.say(b));                // b played once
        d.setFrame(1000 + 4 * cd + 100);
        d.clearCandidates();
        d.candidate(b, kNoFollow);
        d.candidate(a, std::uint16_t(b));
        d.pick();                       // a (count 0 after its cooldown) before b (count 1)
        auto s = speech(d);
        CHECK(s.size() == 3 && s[1].frag.group == a && s[2].frag.group == b);
    }
    // Handler 1: team name (TEAMS.OFF clip 4) then the phrase; handler 5: phrase, home clip 0, away clip 1.
    {
        auto d1 = data;
        d1.inf.flags[std::size_t(g) * 2] = 0x81;
        d1.inf.flags[std::size_t(g) * 2 + 1] = 0x81;
        Director d(d1, teams());
        d.setFrame(1000);
        CHECK(!d.say(g));               // no context player: EDX = -1 -> handler fails
        d.setFrame(1000 + cd);
        CHECK(d.say(g, 20));            // away player
        auto s = speech(d);
        CHECK(s.size() == 2 && s[0].frag.src == Src::TeamName && s[0].frag.id == 99 && s[0].frag.clip == 4);
        CHECK(s[1].frag.src == Src::Phrase && s[1].frame == s[0].frame + 60);
    }
    for (bool alt : {false, true}) {
        auto d5 = data;
        d5.inf.flags[std::size_t(g) * 2] = 0x85;
        d5.inf.flags[std::size_t(g) * 2 + 1] = 0x85;
        Options o;
        o.cupFinalAltClips = alt;
        Director d(d5, teams(), o);
        d.setFrame(1000);
        CHECK(d.say(g));
        auto s = speech(d);
        int base = alt ? 2 : 0;
        CHECK(s.size() == 3 && s[0].frag.src == Src::Phrase);
        CHECK(s[1].frag.id == 98 && s[1].frag.clip == base && s[2].frag.id == 99 && s[2].frag.clip == base + 1);
    }
    // Stitched name (kind 2) interrupts; missing names fail.
    {
        Director d(data, teams());
        d.setFrame(1000);
        CHECK(d.say(g));
        d.setFrame(1010);
        CHECK(!d.sayName(20, 2));       // 501 has no STITCHED recording
        CHECK(d.sayName(9, 2));
        CHECK(speech(d).back().frag.src == Src::Stitched && speech(d).back().frame == 1010);
    }
    // Remap 0x504648 (DAT_0065EF44 alternate set; DAT_0065EF40 team-clip set).
    {
        Options o;
        o.cupFinalAltGroups = true;
        Director d(data, teams(), o);
        CHECK(d.remap(0x10) == 0x56 && d.remap(0x120) == 0x120 - 0x3B && d.remap(0x350) == 0x350 - 0x46);
        Options q;
        q.cupFinalAltClips = true;
        Director e(data, teams(), q);
        CHECK(e.remap(0x275) == 0x276 - 99 && e.remap(0x207) == 0x203 && e.remap(0x10) == 0x10);
    }
    // Events: a goal raises the crowd to 100 and requests commentary; a foul whistles (0x22). The whistle volume is
    // AUDSFX 0x16A + 2 * 0x22 * master 0x1D8 / 100 (0x4A273C); a zero volume plays nothing (0x433C30).
    {
        auto wd = data;
        wd.audsfx.assign(0x200, 0);
        wd.audsfx[0x16A + 2 * 0x22] = 100, wd.audsfx[0x1D8] = 100;
        Director d(wd, teams());
        MatchEvent k;
        k.ev = {.frame = 100, .type = f99::sim::EventType::KickOff, .team = 0};
        d.onEvent(k);
        MatchEvent goal;
        goal.ev = {.frame = 4000, .type = f99::sim::EventType::Goal, .team = 0, .player = 9};
        goal.ballSpeed = 0x1C0000;
        goal.shotDistance = 0x500;
        d.onEvent(goal);
        auto crowd = std::find_if(d.timeline().begin(), d.timeline().end(), [](auto& e) { return e.cue == Cue::Crowd && e.value == 100; });
        CHECK(crowd != d.timeline().end() && crowd->frame == 4000);
        auto sp = speech(d);
        CHECK(std::any_of(sp.begin(), sp.end(), [](auto& e) { return e.frame == 4000; }));
        MatchEvent f;
        f.ev = {.frame = 9000, .type = f99::sim::EventType::Foul, .team = 1, .player = 15, .a = 2, .b = 9};
        d.onEvent(f);
        CHECK(std::any_of(d.timeline().begin(), d.timeline().end(), [](auto& e) { return e.cue == Cue::Whistle && e.value == 0x22 && e.frame == 9000; }));
    }
    // Cents -> rate 0x54FDC0 (table 0x5A01AB, 0x1000 = unity): an octave doubles / halves.
    CHECK(f99::audio::match::pitchRate(0) == 0x1000 && f99::audio::match::pitchRate(1200) == 0x2000 &&
          f99::audio::match::pitchRate(-1200) == 0x800);
    std::puts("test_match_audio: ok");
    return 0;
}
