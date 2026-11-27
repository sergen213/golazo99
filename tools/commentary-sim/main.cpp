// f99-commentary-sim: feed a scripted match event sequence (JSON) through the match audio director
// and print the resulting audio timeline; optionally render a WAV mixdown (OpenAL loopback).
//
//   f99-commentary-sim GAME_DIR script.json [--wav out.wav] [--rate 22050]
//
// Script: {"seed": 1, "teams": [98, 33], "end": 3600, "events": [
//   {"frame": 60, "type": "kickoff", "team": 0},
//   {"frame": 900, "type": "goal", "team": 0, "player": 9, "ballSpeed": 1835008, "shotDistance": 1200}, ...]}
// Teams are FCDB team ids; lineups are the first 11 roster players (goalkeeper first), so sim
// player ids are team*11 + slot. Event types are f99::sim::eventName() strings; optional fields:
// team, player, a, b, ballX, ballY, ballZ, ballSpeed (16.16), apexHeight, shotDistance,
// shotLateral, kickPower, outcome. "altClips"/"altGroups" set the cup-final flags.
#include "f99/audio/match_audio.hpp"
#include "f99/formats/fcdb.hpp"
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>
#include <variant>

using namespace f99::audio::match;
namespace fs = std::filesystem;

namespace {

// Minimal JSON reader (objects, arrays, strings, numbers, true/false/null).
struct Json {
    std::variant<std::nullptr_t, bool, double, std::string, std::vector<Json>, std::map<std::string, Json>> v;
    const Json* get(const std::string& k) const {
        auto* o = std::get_if<std::map<std::string, Json>>(&v);
        if (!o) return nullptr;
        auto it = o->find(k);
        return it == o->end() ? nullptr : &it->second;
    }
    double num(const std::string& k, double def) const {
        auto* j = get(k);
        return j && std::holds_alternative<double>(j->v) ? std::get<double>(j->v) : def;
    }
};

struct Parser {
    const std::string& s;
    std::size_t i = 0;
    [[noreturn]] void fail(const char* what) { throw std::runtime_error(std::string("JSON: ") + what + " at byte " + std::to_string(i)); }
    void ws() { while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i; }
    Json value() {
        ws();
        if (i >= s.size()) fail("unexpected end");
        char c = s[i];
        if (c == '{') {
            ++i;
            std::map<std::string, Json> o;
            ws();
            if (s[i] == '}') { ++i; return {o}; }
            for (;;) {
                ws();
                auto k = str();
                ws();
                if (s[i++] != ':') fail("expected ':'");
                o[k] = value();
                ws();
                if (s[i] == ',') { ++i; continue; }
                if (s[i++] != '}') fail("expected '}'");
                return {o};
            }
        }
        if (c == '[') {
            ++i;
            std::vector<Json> a;
            ws();
            if (s[i] == ']') { ++i; return {a}; }
            for (;;) {
                a.push_back(value());
                ws();
                if (s[i] == ',') { ++i; continue; }
                if (s[i++] != ']') fail("expected ']'");
                return {a};
            }
        }
        if (c == '"') return {str()};
        if (s.compare(i, 4, "true") == 0) { i += 4; return {true}; }
        if (s.compare(i, 5, "false") == 0) { i += 5; return {false}; }
        if (s.compare(i, 4, "null") == 0) { i += 4; return {nullptr}; }
        std::size_t n = 0;
        double d = std::stod(s.substr(i, 32), &n);
        if (!n) fail("bad value");
        i += n;
        return {d};
    }
    std::string str() {
        if (s[i++] != '"') fail("expected string");
        std::string r;
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\\' && i + 1 < s.size()) ++i;
            r += s[i++];
        }
        ++i;
        return r;
    }
};

std::vector<std::uint8_t> slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

std::optional<f99::sim::EventType> eventType(const std::string& n) {
    for (int t = 0; t <= int(f99::sim::EventType::Possession); ++t)
        if (f99::sim::eventName(f99::sim::EventType(t)) == n) return f99::sim::EventType(t);
    return std::nullopt;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s GAME_DIR script.json [--wav out.wav] [--rate HZ]\n", argv[0]);
        return 2;
    }
    try {
        fs::path game = argv[1];
        std::string wav;
        std::uint32_t rate = 22050;
        for (int i = 3; i + 1 < argc; i += 2) {
            std::string a = argv[i];
            if (a == "--wav") wav = argv[i + 1];
            else if (a == "--rate") rate = std::uint32_t(std::stoul(argv[i + 1]));
        }
        auto text = slurp(argv[2]);
        std::string src(text.begin(), text.end());
        Parser p{src};
        Json script = p.value();

        auto data = AudioData::load(game);
        auto cmn = game / "DATA" / "CMN" / "FE";
        auto db = f99::formats::FcdbDatabase::parse(slurp(cmn / "FCDB.DBI"));
        auto pnames = f99::formats::FcdbNames::parse(slurp(cmn / "FCDBPENG.DBI"));
        auto tnames = f99::formats::FcdbNames::parse(slurp(cmn / "FCDB_ENG.DBI"));
        std::map<std::uint32_t, std::string> playerName, teamName;
        for (std::size_t i = 0; i < db.players.size() && i < pnames.players.size(); ++i)
            playerName[db.players[i].id] = f99::formats::cp1252ToUtf8(pnames.players[i]);
        for (std::size_t i = 0; i < db.teams.size() && i < tnames.teams.size(); ++i)
            teamName[db.teams[i].id] = f99::formats::cp1252ToUtf8(tnames.teams[i].fullName);

        Teams teams;
        auto* tj = script.get("teams");
        if (!tj) throw std::runtime_error("script needs \"teams\": [home, away]");
        auto& tv = std::get<std::vector<Json>>(tj->v);
        for (int t = 0; t < 2; ++t) {
            auto id = std::uint16_t(std::get<double>(tv.at(std::size_t(t)).v));
            auto it = std::find_if(db.teams.begin(), db.teams.end(), [&](auto& x) { return x.id == id; });
            if (it == db.teams.end()) throw std::runtime_error("unknown FCDB team " + std::to_string(id));
            teams.team[std::size_t(t)] = id;
            std::vector<std::uint16_t> roster = it->roster;
            std::stable_partition(roster.begin(), roster.end(), [&](std::uint16_t pid) {
                auto p = std::find_if(db.players.begin(), db.players.end(), [&](auto& x) { return x.id == pid; });
                return p != db.players.end() && p->position == 0;
            });
            for (std::size_t i = 0; i < 11 && i < roster.size(); ++i) teams.player[std::size_t(t) * 11 + i] = roster[i];
        }
        Options opt;
        opt.seed = std::uint32_t(script.num("seed", 1));
        opt.cupFinalAltClips = script.num("altClips", 0) != 0;
        opt.cupFinalAltGroups = script.num("altGroups", 0) != 0;
        Director dir(data, teams, opt);
        dir.intro(); // Match_run 0x40A4AB

        std::uint32_t end = std::uint32_t(script.num("end", 0)), frame = 0;
        auto* ev = script.get("events");
        if (!ev) throw std::runtime_error("script needs \"events\"");
        for (auto& e : std::get<std::vector<Json>>(ev->v)) {
            auto* tn = e.get("type");
            if (!tn) throw std::runtime_error("event without type");
            auto type = eventType(std::get<std::string>(tn->v));
            if (!type) throw std::runtime_error("unknown event type " + std::get<std::string>(tn->v));
            MatchEvent m;
            m.ev.frame = std::uint32_t(e.num("frame", frame));
            m.ev.type = *type;
            m.ev.team = std::int8_t(e.num("team", -1));
            m.ev.player = std::int8_t(e.num("player", -1));
            m.ev.a = std::int32_t(e.num("a", 0));
            m.ev.b = std::int32_t(e.num("b", 0));
            m.ballX = std::int32_t(e.num("ballX", 0));
            m.ballY = std::int32_t(e.num("ballY", 0));
            m.ballZ = std::int32_t(e.num("ballZ", 0));
            m.ballSpeed = std::int32_t(e.num("ballSpeed", 0));
            m.apexHeight = std::int32_t(e.num("apexHeight", 0));
            m.shotDistance = std::int32_t(e.num("shotDistance", 0));
            m.shotLateral = std::int32_t(e.num("shotLateral", 0));
            m.kickPower = std::int32_t(e.num("kickPower", 0));
            m.outcome = std::int32_t(e.num("outcome", -1));
            for (; frame < m.ev.frame; frame += 2) dir.update(frame); // 30 Hz ticks of 2 frames
            dir.onEvent(m);
        }
        end = std::max(end, std::max(frame, dir.speechBusyUntil()) + 120);
        for (; frame < end; frame += 2) dir.update(frame);

        auto label = [&](const Fragment& f) {
            switch (f.src) {
            case Src::Phrase: return std::string("group ") + std::to_string(f.group) + " v" + std::to_string(f.variant) + " stream " + std::to_string(f.id);
            case Src::TeamName: return "team " + std::to_string(f.id) + " \"" + teamName[f.id] + "\" clip " + std::to_string(f.clip) + " (group " + std::to_string(f.group) + ")";
            default: return std::string(srcName(f.src)) + " " + std::to_string(f.id) + " \"" + playerName[f.id] + "\" clip " + std::to_string(f.clip);
            }
        };
        std::printf("# home %u \"%s\", away %u \"%s\"; frames are 1/60 s\n", teams.team[0], teamName[teams.team[0]].c_str(),
                    teams.team[1], teamName[teams.team[1]].c_str());
        std::vector<const Entry*> sorted; // queued speech carries future frames: print in time order
        for (auto& e : dir.timeline()) sorted.push_back(&e);
        std::stable_sort(sorted.begin(), sorted.end(), [](auto* x, auto* y) { return x->frame < y->frame; });
        for (const Entry* ep : sorted) {
            const Entry& e = *ep;
            std::printf("%02u:%05.2f %6u %-11s ", e.frame / 3600, double(e.frame % 3600) / 60.0, e.frame, cueName(e.cue));
            switch (e.cue) {
            case Cue::Speech: std::printf("%s len %u%s", label(e.frag).c_str(), e.frames, e.cancelled ? " CANCELLED" : ""); break;
            case Cue::Sfx: std::printf("%s patch %d vol %d pan %d angle %d", e.bank ? "PLRS" : "GAME", e.value, e.vol, e.panByte, e.angle); break;
            case Cue::Whistle: std::printf("GAME patch %#x", unsigned(e.value)); break;
            case Cue::Crowd: std::printf("level %d (controller %d)", e.value, e.value * 511 / 100); break;
            case Cue::CrowdEvent: std::printf("event %d", e.value); break;
            case Cue::CrowdVolume: std::printf("crowd volume %d", e.value); break;
            case Cue::SpeechVolume: std::printf("speech volume %d", e.value); break;
            case Cue::SpeechStop: break;
            default: std::printf("value %d", e.value); break;
            }
            std::printf("  [%s]\n", e.why.c_str());
        }
        if (!wav.empty()) {
            auto pcm = renderOffline(data, dir.timeline(), end, rate);
            auto bytes = f99::formats::toWav(pcm);
            fs::create_directories(fs::path(wav).parent_path().empty() ? fs::path(".") : fs::path(wav).parent_path());
            std::ofstream(wav, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
            std::fprintf(stderr, "wrote %s (%.1f s)\n", wav.c_str(), double(pcm.frames()) / rate);
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
