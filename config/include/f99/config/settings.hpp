#pragma once
// User settings shared by the launcher and the game: $XDG_CONFIG_HOME/fifa99-native/settings.ini.
//
// Format: INI. `[section]` headers, `key = value` lines, `#` or `;` comment lines. Known keys are
// typed below; unknown sections/keys are kept verbatim and written back (comments are not).
// Invalid values are reported as warnings and replaced by the default. Keys that may repeat
// (game.data) form a list. `[meta] version` drives migration of older files (see kVersion).
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace f99::config {

inline constexpr int kVersion = 1;

// Languages of the Europe CD. Each selects DATA/CMN/FE/FC<code>.BIN and FCDB_<code>.DBI.
enum class Language { En, Fr, De, Es, It, Nl, Pt, Sv };
inline constexpr std::array kLanguages{Language::En, Language::Fr, Language::De, Language::Es,
                                       Language::It, Language::Nl, Language::Pt, Language::Sv};
std::string_view languageCode(Language l);     // "en"
std::string_view languageName(Language l);     // "English"
std::string_view languageFileCode(Language l); // "ENG" (FCENG.BIN / FCDB_ENG.DBI)
std::string languageTextFile(Language l);      // "DATA/CMN/FE/FCENG.BIN"
std::string languageDatabaseFile(Language l);  // "DATA/CMN/FE/FCDB_ENG.DBI"
std::optional<Language> parseLanguage(std::string_view code);

enum class Presentation { Original, Enhanced };
enum class Aspect { Auto, R4x3, R16x9, R16x10, R21x9 };
enum class WindowMode { Windowed, Borderless, Fullscreen };
enum class TextureFilter { Nearest, Linear, Anisotropic, Bilinear }; // linear = trilinear
enum class OutputFilter { Nearest, Integer, Sharp, Crt };          // original presentation scaling (post only)
enum class PostAA { Off, Fxaa };
// Enhanced lit pipeline (render::RenderSettings counterparts).
enum class Upscaler { Off, Taa, FsrNative, FsrQuality, FsrBalanced, FsrPerformance };
enum class AmbientOcclusion { Off, Ssao, Gtao };
enum class GlobalIllumination { Off, Ambient, RayTraced };
enum class Tonemapper { Aces, Agx, Reinhard, Off }; // Off: exposed linear colour, clipped at white
// Gameplay ball contacts with the enhanced presentation (original presentation: always the exe's physics).
enum class BallPhysics { Original, Jolt };
std::string_view name(Presentation v);
std::string_view name(Aspect v);
std::string_view name(WindowMode v);
std::string_view name(TextureFilter v);
std::string_view name(OutputFilter v);
std::string_view name(PostAA v);
std::string_view name(Upscaler v);
std::string_view name(AmbientOcclusion v);
std::string_view name(GlobalIllumination v);
std::string_view name(Tonemapper v);
std::string_view name(BallPhysics v);

struct GameSettings {
    std::vector<std::filesystem::path> data; // game trees/ISOs, first usable one wins
    std::filesystem::path patch;             // unpacked official patch 1.1 (optional)
    Language language = Language::En;
    BallPhysics ballPhysics = BallPhysics::Jolt; // [game] ball_physics; network games always play the exe's
};

struct GraphicsSettings {
    Presentation presentation = Presentation::Original;
    std::uint32_t width = 0, height = 0; // 0x0 = desktop size (fullscreen) / 1280x960 (windowed)
    Aspect aspect = Aspect::Auto;
    WindowMode window = WindowMode::Windowed;
    bool vsync = true;      // FIFO; off = mailbox (immediate where unavailable)
    std::uint32_t msaa = 4; // samples: 1 (off), 2, 4, 8; enhanced only
    TextureFilter filter = TextureFilter::Anisotropic; // enhanced only (original always samples nearest)
    std::string device;     // Vulkan device name or pipelineCacheUUID hex; empty = automatic
    bool validation = false;
    std::uint32_t fpsLimit = 0; // frame limiter, 0 = off
    std::string refereeModel = "fifa99"; // [graphics] referee_model: "fifa99" or a model pack id (docs/MODELS.md; both presentations)
    // enhanced presentation
    std::uint32_t anisotropy = 16;         // 2..16 (filter = anisotropic)
    float renderScale = 1.0f;              // 0.5..2.0; > 1 = supersampling (SSAA)
    PostAA postAA = PostAA::Off;
    bool shadows = true;                   // soft pose-accurate shadow maps
    std::uint32_t shadowResolution = 2048; // 1024 | 2048 | 4096
    std::uint32_t hudScale = 100;          // percent, 50..200
    bool hudAnchor = true;                 // widescreen: corner HUD at the screen edges
    bool uiUpscale = true;                 // high-resolution front-end art and text
    // enhanced lit pipeline (match scenes); defaults match render::RenderSettings
    Upscaler upscaler = Upscaler::Taa;
    float sharpness = 0.3f;                // 0..1
    bool frameGeneration = false;
    AmbientOcclusion ao = AmbientOcclusion::Gtao;
    bool contactShadows = true;
    bool rtShadows = true;                 // needs ray query (greyed out otherwise)
    GlobalIllumination gi = GlobalIllumination::RayTraced;
    bool bloom = true;
    bool autoExposure = true;
    Tonemapper tonemapper = Tonemapper::Agx;
    bool hdrOutput = false;
    std::uint32_t hdrPeakNits = 1000;      // 400..10000
    std::uint32_t hdrPaperWhiteNits = 200; // 80..500
    bool filmGrain = false, vignette = true, chromaticAberration = false;
    bool depthOfField = true, motionBlur = false;
    // original presentation
    OutputFilter outputFilter = OutputFilter::Nearest;
};

struct AudioSettings {
    int master = 100, music = 80, sfx = 100, commentary = 100, crowd = 100; // 0..100
    std::string device;                                                     // OpenAL device name; empty = default
};

// The original action set (manual control table + in-game tactics).
enum class Action {
    MoveUp,
    MoveDown,
    MoveLeft,
    MoveRight,
    Pass,
    Shoot,
    Sprint,
    Lob,
    Evade,
    ThroughPass,
    Skill1,
    Skill2,
    Igm,
    TacticOffside,
    TacticPress,
    TacticThroughRun,
    TacticWingBack,
    OneTwoPassBack,
    OneTwoOffBall,
    Pause,
    Count
};
inline constexpr std::size_t kActionCount = std::size_t(Action::Count);
std::string_view actionKey(Action a);   // "move_up" (INI key)
std::string_view actionLabel(Action a); // "Move up"

enum class DeviceKind { Keyboard, Gamepad };
// One input per entry: an SDL scancode name ("Left Ctrl") for keyboards; an SDL gamepad button
// ("a", "leftshoulder", "dpup"), trigger ("lefttrigger") or axis direction ("leftx-") for gamepads.
using Binding = std::vector<std::string>;
struct DeviceBindings {
    std::string id; // "keyboard", "gamepad" (any pad) or "gamepad.<SDL GUID>"
    std::array<Binding, kActionCount> actions;
    [[nodiscard]] DeviceKind kind() const;
};
DeviceBindings defaultKeyboard();
DeviceBindings defaultGamepad();
// Validates one input name for the device kind (keyboard: SDL scancode name; gamepad: see Binding).
bool validInput(DeviceKind kind, std::string_view input);

struct Entry {
    std::string key, value;
};
struct Section {
    std::string name;
    std::vector<Entry> entries;
};

struct Settings {
    GameSettings game;
    GraphicsSettings graphics;
    AudioSettings audio;
    std::vector<DeviceBindings> controls{defaultKeyboard(), defaultGamepad()};
    std::vector<Entry> gameplay;  // passed through to the game options untouched
    std::vector<Section> unknown; // unknown sections + unknown keys of known sections

    // Bindings for a device id; falls back to "gamepad" for "gamepad.<guid>" without its own set.
    [[nodiscard]] const DeviceBindings* bindings(std::string_view id) const;
    DeviceBindings& bindingsFor(std::string_view id); // creates from the defaults when absent
};

struct LoadResult {
    Settings settings;
    std::vector<std::string> warnings; // "line 12: [graphics] msaa: ..."
    int fileVersion = 0;               // as read (0: unversioned or missing)
    bool migrated = false;
    bool existed = false;
};

LoadResult parse(std::string_view text);
std::string serialize(const Settings& s);

// $XDG_CONFIG_HOME/fifa99-native/settings.ini (or $F99_CONFIG when set).
std::filesystem::path defaultPath();
// Missing file: defaults with existed=false. Unreadable file: throws std::runtime_error.
LoadResult load(const std::filesystem::path& file);
// Atomic: writes "<file>.tmp-<pid>", fsyncs, renames over `file`, fsyncs the directory.
void save(const std::filesystem::path& file, const Settings& s);

// [network] (an unknown section to the typed settings, written by the launcher's Network page and the game's MLTIPLYR
// lobby): mode, address, port, machines, home, away, sides, name (machine name), game (game name). An absent or empty
// value reads as `fallback`; setting a key adds the section / entry when missing.
std::string networkSetting(const Settings& s, std::string_view key, std::string_view fallback = {});
void setNetworkSetting(Settings& s, std::string_view key, std::string value);

} // namespace f99::config
