// settings.ini model: defaults, round trip, unknown-key preservation, invalid values, migration,
// atomic save.
#include "check.hpp"

#include "f99/config/settings.hpp"

#include <fstream>
#include <sstream>
#include <unistd.h>

using namespace f99::config;
namespace fs = std::filesystem;

static bool hasWarning(const LoadResult& r, std::string_view needle) {
    for (auto& w : r.warnings)
        if (w.find(needle) != std::string::npos) return true;
    return false;
}

int main() {
    // Defaults reproduce the original keyboard and Gamepad Pro layouts.
    Settings d;
    auto* kb = d.bindings("keyboard");
    CHECK(kb && kb->actions[size_t(Action::Pass)] == Binding{"S"} &&
          kb->actions[size_t(Action::Igm)] == Binding{"Space"});
    CHECK(kb->actions[size_t(Action::TacticWingBack)] == Binding{"Z"} &&
          kb->actions[size_t(Action::Pause)] == Binding{"Escape"});
    auto* pad = d.bindings("gamepad.03000000de280000ff11000001000000");
    CHECK(pad && pad->id == "gamepad" && pad->actions[size_t(Action::Skill2)] == Binding{"righttrigger"});
    for (auto& dev : d.controls)
        for (auto& b : dev.actions)
            for (auto& in : b) CHECK(validInput(dev.kind(), in));
    CHECK(validInput(DeviceKind::Gamepad, "leftx-") && !validInput(DeviceKind::Gamepad, "lefttrigger+"));
    CHECK(!validInput(DeviceKind::Keyboard, "NoSuchKey") && validInput(DeviceKind::Keyboard, "Left Ctrl"));

    CHECK(languageTextFile(Language::Pt) == "DATA/CMN/FE/FCBRP.BIN");
    CHECK(languageDatabaseFile(Language::Nl) == "DATA/CMN/FE/FCDB_DUT.DBI");
    CHECK(parseLanguage("SV") == Language::Sv && parseLanguage("ger") == Language::De && !parseLanguage("xx"));

    // Round trip of every field plus unknown data.
    Settings s;
    s.game.data = {"/games/fifa99", "/iso/FIFA 99.iso"};
    s.game.patch = "/games/patch";
    s.game.language = Language::Fr;
    CHECK(s.game.ballPhysics == BallPhysics::Jolt); // default
    s.game.ballPhysics = BallPhysics::Original;
    s.graphics = {Presentation::Enhanced, 2560,  1080, Aspect::R21x9,
                  WindowMode::Borderless, false, 8,    TextureFilter::Anisotropic,
                  "AMD Radeon RX 7900",   true};
    s.audio = {90, 10, 20, 30, 40, "OpenAL Soft"};
    s.bindingsFor("gamepad.0300abcd").actions[size_t(Action::Shoot)] = {"x", "righttrigger"};
    s.bindingsFor("keyboard").actions[size_t(Action::TacticPress)] = {};
    s.gameplay = {{"half_length", "4"}, {"difficulty", "world class"}};
    s.unknown = {{"graphics", {{"future_key", "1"}}}, {"mods", {{"enabled", "yes"}}}};
    auto text = serialize(s);
    auto r = parse(text);
    CHECK(r.warnings.empty() && r.fileVersion == kVersion && !r.migrated);
    CHECK(serialize(r.settings) == text);
    auto& g = r.settings.graphics;
    CHECK(g.width == 2560 && g.height == 1080 && g.aspect == Aspect::R21x9 && g.msaa == 8 &&
          g.device == "AMD Radeon RX 7900" && g.validation && !g.vsync);
    CHECK(r.settings.game.data.size() == 2 && r.settings.game.data[1] == "/iso/FIFA 99.iso" &&
          r.settings.game.language == Language::Fr && r.settings.game.ballPhysics == BallPhysics::Original);
    CHECK(text.find("ball_physics = original") != std::string::npos && name(BallPhysics::Jolt) == "jolt");
    CHECK(r.settings.audio.music == 10 && r.settings.audio.device == "OpenAL Soft");
    CHECK(r.settings.bindings("gamepad.0300abcd")->actions[size_t(Action::Shoot)] == (Binding{"x", "righttrigger"}));
    CHECK(r.settings.bindings("keyboard")->actions[size_t(Action::TacticPress)].empty());
    CHECK(text.find("future_key = 1") != std::string::npos && text.find("[mods]\nenabled = yes") != std::string::npos);
    CHECK(r.settings.gameplay.size() == 2 && r.settings.gameplay[1].value == "world class");

    // Invalid values: reported with line numbers, defaults kept, valid neighbours still applied.
    r = parse("[meta]\nversion = 1\n[graphics]\nmsaa = 3\naspect = 5:4\nvsync = maybe\nresolution = 1920x1080\n"
              "[audio]\nmusic = 150\nsfx = 55\n[game]\nlanguage = klingon\nball_physics = havok\n[controls.keyboard]\npass = NoSuchKey, F\n"
              "shoot = Bogus\ngarbage line\n[broken\n");
    CHECK(hasWarning(r, "line 4: [graphics] msaa") && hasWarning(r, "[graphics] aspect") &&
          hasWarning(r, "[graphics] vsync"));
    CHECK(hasWarning(r, "[audio] music") && hasWarning(r, "[game] language") && hasWarning(r, "[game] ball_physics") &&
          r.settings.game.ballPhysics == BallPhysics::Jolt &&
          hasWarning(r, "unknown key input 'NoSuchKey'"));
    CHECK(hasWarning(r, "no valid input") && hasWarning(r, "garbage line") && hasWarning(r, "malformed section"));
    CHECK(r.settings.graphics.msaa == 4 && r.settings.graphics.aspect == Aspect::Auto && r.settings.graphics.vsync);
    CHECK(r.settings.graphics.width == 1920 && r.settings.audio.music == 80 && r.settings.audio.sfx == 55);
    CHECK(r.settings.bindings("keyboard")->actions[size_t(Action::Pass)] == Binding{"F"});
    CHECK(r.settings.bindings("keyboard")->actions[size_t(Action::Shoot)] == Binding{"D"});

    // Enhanced graphics options: parsed, range-checked, round-tripped.
    r = parse("[meta]\nversion = 1\n[graphics]\nfilter = bilinear\noutput_filter = crt\npost_aa = fxaa\nshadows = off\n"
              "shadow_resolution = 4096\nhud_scale = 150\nhud_anchor = no\nui_upscale = no\nfps_limit = 144\nanisotropy = 8\n"
              "render_scale = 1.5\n");
    CHECK(r.warnings.empty());
    {
        const auto& e = r.settings.graphics;
        CHECK(e.filter == TextureFilter::Bilinear && e.outputFilter == OutputFilter::Crt && e.postAA == PostAA::Fxaa);
        CHECK(!e.shadows && e.shadowResolution == 4096 && e.hudScale == 150 && !e.hudAnchor && !e.uiUpscale);
        CHECK(e.fpsLimit == 144 && e.anisotropy == 8 && e.renderScale == 1.5f);
        CHECK(parse(serialize(r.settings)).settings.graphics.renderScale == 1.5f && serialize(parse(serialize(r.settings)).settings) == serialize(r.settings));
    }
    r = parse("[meta]\nversion = 1\n[graphics]\nshadow_resolution = 3000\nhud_scale = 10\nrender_scale = 9\noutput_filter = blur\n");
    CHECK(hasWarning(r, "shadow_resolution") && hasWarning(r, "hud_scale") && hasWarning(r, "render_scale") && hasWarning(r, "output_filter"));
    CHECK(r.settings.graphics.shadowResolution == 2048 && r.settings.graphics.hudScale == 100 && r.settings.graphics.renderScale == 1.0f);

    // Lit-pipeline options: defaults from render::RenderSettings, parsed, range-checked, round-tripped.
    {
        const auto& d = parse("").settings.graphics;
        CHECK(d.upscaler == Upscaler::Taa && d.ao == AmbientOcclusion::Gtao && d.gi == GlobalIllumination::RayTraced && d.tonemapper == Tonemapper::Agx);
        CHECK(d.rtShadows && d.bloom && !d.hdrOutput && d.hdrPeakNits == 1000 && d.sharpness == 0.3f && !d.motionBlur);
    }
    r = parse("[meta]\nversion = 1\n[graphics]\nupscaler = fsr_quality\nsharpness = 0.6\nframe_generation = on\nao = ssao\n"
              "contact_shadows = off\nrt_shadows = off\ngi = ambient\nbloom = off\nauto_exposure = off\ntonemapper = reinhard\n"
              "hdr_output = on\nhdr_peak_nits = 600\nhdr_paper_white_nits = 100\nfilm_grain = on\nvignette = off\n"
              "chromatic_aberration = on\ndepth_of_field = off\nmotion_blur = on\n");
    CHECK(r.warnings.empty());
    {
        const auto& e = r.settings.graphics;
        CHECK(e.upscaler == Upscaler::FsrQuality && e.sharpness == 0.6f && e.frameGeneration && e.ao == AmbientOcclusion::Ssao);
        CHECK(!e.contactShadows && !e.rtShadows && e.gi == GlobalIllumination::Ambient && !e.bloom && !e.autoExposure);
        CHECK(e.tonemapper == Tonemapper::Reinhard && e.hdrOutput && e.hdrPeakNits == 600 && e.hdrPaperWhiteNits == 100);
        CHECK(e.filmGrain && !e.vignette && e.chromaticAberration && !e.depthOfField && e.motionBlur);
        CHECK(serialize(parse(serialize(r.settings)).settings) == serialize(r.settings));
    }
    r = parse("[meta]\nversion = 1\n[graphics]\nupscaler = dlss\nsharpness = 2\nhdr_peak_nits = 50\nbloom = maybe\n");
    CHECK(hasWarning(r, "upscaler") && hasWarning(r, "sharpness") && hasWarning(r, "hdr_peak_nits") && hasWarning(r, "bloom"));
    CHECK(r.settings.graphics.upscaler == Upscaler::Taa && r.settings.graphics.hdrPeakNits == 1000 && r.settings.graphics.bloom);

    // Migration: unversioned files with game_dir become version 1 with game.data.
    r = parse("[game]\ngame_dir = /old/fifa\n");
    CHECK(r.fileVersion == 0 && r.migrated && r.settings.game.data == std::vector<fs::path>{"/old/fifa"});
    CHECK(serialize(r.settings).find("version = 1\n") != std::string::npos);
    CHECK(serialize(r.settings).find("game_dir") == std::string::npos);
    r = parse("[meta]\nversion = 99\nnew = x\n");
    CHECK(hasWarning(r, "newer than this build") && serialize(r.settings).find("new = x") != std::string::npos);

    // Files: missing -> defaults; save is atomic (no temp left) and loads back identically.
    auto dir = fs::temp_directory_path() / ("f99_config_test_" + std::to_string(::getpid()));
    fs::remove_all(dir);
    auto file = dir / "sub" / "settings.ini";
    auto missing = load(file);
    CHECK(!missing.existed && missing.settings.game.data.empty());
    save(file, s);
    CHECK(fs::exists(file) && std::distance(fs::directory_iterator(file.parent_path()), fs::directory_iterator{}) == 1);
    auto back = load(file);
    CHECK(back.existed && serialize(back.settings) == text);
    s.audio.master = 5;
    save(file, s);
    CHECK(load(file).settings.audio.master == 5);
#ifndef _WIN32 // Windows ignores a directory's read-only attribute for the files in it
    fs::permissions(dir / "sub", fs::perms::owner_read | fs::perms::owner_exec);
    if (::geteuid() != 0) CHECK_THROWS(save(file, s)); // read-only dir: error, old file intact
    fs::permissions(dir / "sub", fs::perms::owner_all);
#endif
    CHECK(load(file).settings.audio.master == 5);

    setenv("F99_CONFIG", (dir / "env.ini").string().c_str(), 1);
    CHECK(defaultPath() == dir / "env.ini");
    unsetenv("F99_CONFIG");
    setenv("XDG_CONFIG_HOME", (dir / "cfg").string().c_str(), 1);
    CHECK(defaultPath() == dir / "cfg" / "fifa99-native" / "settings.ini");

    // [network] (launcher Network page + the game's MLTIPLYR lobby): an unknown section kept through parse/serialize,
    // empty values read as the fallback, set adds the section and entries or replaces a value.
    {
        Settings n = parse("[graphics]\nvsync = false\n[network]\nmode = join\naddress =\n").settings;
        CHECK(networkSetting(n, "mode") == "join" && networkSetting(n, "address", "lan") == "lan" && networkSetting(n, "port", "1106") == "1106");
        setNetworkSetting(n, "address", "3Z000-0212J");
        setNetworkSetting(n, "port", "47123");
        setNetworkSetting(n, "mode", "host");
        const Settings back = parse(serialize(n)).settings;
        CHECK(networkSetting(back, "address") == "3Z000-0212J" && networkSetting(back, "port") == "47123" && networkSetting(back, "mode") == "host");
        CHECK(!back.graphics.vsync);
        Settings fresh;
        setNetworkSetting(fresh, "name", "Desk");
        CHECK(networkSetting(parse(serialize(fresh)).settings, "name") == "Desk");
    }
    fs::remove_all(dir);
    return 0;
}
