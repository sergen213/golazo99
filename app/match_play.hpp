#pragma once
// Playable match: gameplay::MatchSetup -> f99_sim (SimRunner, 30 Hz ticks independent of the render
// rate) with human pad words from f99_input, World -> presentation::MatchSnapshot per tick exactly as
// the exe's replay/render record reads player state (FUN_004688CC + FUN_00504730, read back by
// FUN_00468370 for Players_draw 0x411F64), match audio from the sim event stream, the original pause
// screen (PMPAUSG), F1..F8 cameras, and the MatchResult back to the front end. See docs/MATCH_PLAY.md.
#include "f99/audio/match_audio.hpp"
#include "f99/config/settings.hpp"
#include "f99/gameplay/match_setup.hpp"
#include "f99/net/session.hpp"
#include "f99/presentation/camera.hpp"
#include "f99/presentation/match_scene.hpp"
#include "f99/presentation/replay.hpp"
#include "f99/presentation/script_cam.hpp"
#include "f99/renderer/vulkan.hpp"
#include "f99/sim/sim.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace f99::audio {
class Mixer;
}
namespace f99::perf {
class Report;
}
namespace f99::input {
class Input;
}
namespace f99::platform {
class Window;
}

namespace f99::app {

// Stadium directory under DATA/STADIUM for the stadium code (options +0x21): the 0x30-byte records
// at 0x57C688 indexed by the loader FUN_0041C3C8 (EAX = code, name pointer at record +0).
[[nodiscard]] std::string stadiumDir(int code);
// Presentation setup of a front-end match: stadium, time of day (loader "ddnn"[0x65EF10]), pitch
// surface letter (0x65EED4 -> "chrsw"), pitch size and the FCDB teams.
[[nodiscard]] presentation::MatchSetup presentationSetup(const gameplay::MatchSetup& s);
// Offscreen still of `f`. Lit frames are rendered 8 times at the same snapshot, the first as a camera cut and with
// motion zeroed, so temporal passes (TAA / FSR, AO / GI accumulation) reset instead of ghosting from an earlier, far
// away frame and converge on this one (the jitter sequence restarts at the cut: deterministic).
render::Image renderStill(render::Renderer& r, const render::Frame& f, std::uint32_t width, std::uint32_t height);

// sim clip index (AnimData::clips, AISEQS name table) -> MOAI.VIV entry index (the record's u16 name
// record +0x0A index, FUN_00504730); kNoClip when MOAI.VIV has no such member.
inline constexpr std::uint16_t kNoClip = 0xFFFF;
using ClipMap = std::vector<std::uint16_t>;
[[nodiscard]] ClipMap makeClipMap(const sim::AnimData& anim, const presentation::MatchScene& scene);

// One tick's snapshot of `w`. `base` provides the static fields (time of day, pitch, team names,
// camera mode); `humans` lists the bound controllers (HUD indicator for the first two).
[[nodiscard]] presentation::MatchSnapshot snapshotOf(const sim::World& w, const ClipMap& clips, const presentation::MatchSnapshot& base,
                                                     std::span<const sim::HumanBinding> humans);
// Result of a finished (or abandoned) match from the sim state and its event stream. Player ids are
// FCDB player ids (what gameplay::ingestResult expects).
[[nodiscard]] gameplay::MatchResult resultOf(const sim::World& w);

// Wall clock -> 30 Hz game ticks like MatchLoop_tickTimerCallback 0x41B704: the 100 Hz timer adds 30 per
// 10 ms callback and queues a tick per 100. MatchLoop_runPendingTicks 0x41B764 then runs every pending tick
// (no cap: after a stall the whole backlog runs before the next frame). alpha() = fraction of the next tick
// elapsed (render interpolation, DAT_0057F5E4 in 16.16).
struct TickClock {
    std::uint64_t ms = 0; // below one 10 ms timer callback
    int acc = 0;          // DAT_0057C610, 0..99
    int advance(std::uint64_t dms) {
        ms += dms;
        const std::uint64_t total = std::uint64_t(acc) + ms / 10 * 30; // DAT_0057C5FC = 30 per callback
        ms %= 10;
        acc = int(total % 100);
        return int(total / 100);
    }
    [[nodiscard]] float alpha() const { return (float(acc) + float(ms) * 3.0f) / 100.0f; }
};

class MatchPlay {
public:
    // Loads the sim inputs (sheets, GEN4TBLS.T, AISEQS.TBI + MOAI.VIV), binds the human controllers
    // and kicks off. The match audio logic (Director) is the sim's commentary sink, so it always runs: `rand` is
    // the front end's rand 0x49715C state (one stream in the exe; w.rand2 during the match), the match's final
    // state is director()->randState().
    MatchPlay(const std::filesystem::path& gameDir, const gameplay::MatchSetup& setup, std::vector<sim::HumanBinding> humans,
              std::optional<audio::Rand49715c::State> rand = std::nullopt);
    ~MatchPlay();
    MatchPlay(const MatchPlay&) = delete;
    MatchPlay& operator=(const MatchPlay&) = delete;

    // Rendering: loads the stadium/players/HUD art. Without it tick() only simulates. `radar` / `numbers` /
    // `indicators`: options block +0x2A Radar / +0x2B PlayerNumbers / +0x29 Indicators (HUD radar, shirt number
    // above the ball holder, spt3 marker under the off-ball runner).
    void attachRenderer(render::Renderer& r, presentation::CameraMode mode, bool radar = false, bool numbers = false, bool indicators = true);
    // Audio output: voices for the director's cue timeline on `mixer`.
    void attachAudio(audio::Mixer* mixer);
    // The exe's commentary statics 0x582E44..0x582E50 live for the whole process: every match uses
    // audioSession() (one per app run) unless given another session before its first tick.
    static audio::match::SessionStatics& audioSession();
    void setAudioSession(audio::match::SessionStatics& s) { director_->setSession(s); }

    void setPad(int controller, std::uint32_t bits) { runner_->setPadBits(controller, bits); }
    // PMCNTRL purge: rebuild the human controller map without restarting the simulation.
    void rebindControllers(std::vector<sim::HumanBinding> humans);
    // Bits 14-15 the frame builder 0x460CC0 adds to this machine's local pads: the presented camera's d-pad
    // orientation (0x42E660 -> 0x45A448), so the arrows move players in screen directions.
    [[nodiscard]] std::uint32_t padOrientation() const;
    // Instant replay (docs/REPLAY_CUTSCENES.md): recording + auto replay after goals (options +0x25).
    // Off by default; a replay tick does not step the sim, so lockstep network matches keep it off.
    void setReplayEnabled(bool on) { replayEnabled_ = on; }
    // The pause event (menu event 1, Esc / Start) during an auto replay skips it instead of pausing:
    // MatchLoop_selectMode 0x41BB49 tests 0x460E44(0xD) == 1 and does not run the pause keys 0x41AF54.
    void skipReplay() { skipRequest_ = true; }
    [[nodiscard]] bool replaying() const { return replay_.mode() != presentation::ReplayDirector::Mode::Play; }
    [[nodiscard]] const presentation::ReplayDirector& replay() const { return replay_; }
    // Pause-menu Instant Replay (screen pmreplay, handler 0x42A240): entry 0x42A403 (0x4365F8 type 0,
    // camera = the match camera 0x57B8E8), exit BUT1 / Esc 0x42A8A0 (0x436698, match camera back).
    void startUserReplay();
    void stopUserReplay();
    void setReplaySpeed(std::int32_t speed16) { replay_.setSpeed(speed16); } // 0x436530 (16.16, < 0 rewinds)
    // Replay_setCamera 0x42A1C0: 0x57D880 = cam; camera mode cam (0..7) or 8 (orbit) when cam > 7.
    void setReplayCamera(int cam);
    [[nodiscard]] int replayCamera() const { return replayCam_; }
    // Highlights user\replay%02.2d.sav under gameplay::dataDir(): save 0x43B9D4 -> 0x4369EC (the caller's
    // header; +0x1C 'FIFA' and the team ids +0x18 / +0x1A are filled here), load 0x436788, play type 3.
    [[nodiscard]] static std::filesystem::path highlightPath(int slot);
    bool saveHighlight(int slot, presentation::highlight::Header header) const;
    [[nodiscard]] static std::optional<presentation::highlight::File> loadHighlight(int slot);
    bool playHighlight(const presentation::highlight::File& f);
    // One 30 Hz game tick: sim step, record, snapshot, camera, audio — or, while a replay plays, one
    // replay step (MatchLoop_stepTick modes 1/2). During a screen fade (0x4051B4) the tick is held and runs
    // with the next tick after the fade, like the exe's queued ticks. False once the match is over.
    bool tick();
    // Frame interpolated `alpha` (0..1) from the previous to the current tick (attachRenderer first).
    const render::Frame& frame(float alpha, bool enhanced);
    // Brightness 0..255 frame() draws the picture at (transition 0x4051B4 / no flip while black).
    [[nodiscard]] int screenGrey() const;

    [[nodiscard]] bool finished() const { return runner_->finished(); }
    [[nodiscard]] long ticks() const { return ticks_; }
    [[nodiscard]] const sim::World& world() const { return runner_->world(); }
    [[nodiscard]] sim::World& world() { return runner_->world(); } // pause screens: golden-goal target, pmtie
    // pmscene / pmobject / pmpaust (0x4284F0): 0x46D420 + 0x46D570; false = values out of range (nothing changed).
    bool startTrainingDrill(int type, int n0, int n1, int keepers0, int keepers1) { return runner_->startTrainingDrill(type, n0, n1, keepers0, keepers1); }
    // Port addition: the pause menu's Weather option applied mid-match (local games). Surface column 0..4 ("chrsw",
    // 0x65EED4): the sim's ball surface (0x474DC0) and a scene rebuilt with that pitch, weather and lighting.
    void setSurface(int column);
    [[nodiscard]] int surface() const { return setup_.options.surfaceColumn; }
    [[nodiscard]] std::span<const sim::HumanBinding> humans() const { return humans_; }
    [[nodiscard]] const presentation::MatchSnapshot& snapshot() const { return cur_; }
    [[nodiscard]] const audio::match::Director* director() const { return director_.get(); }
    [[nodiscard]] const audio::match::AudioData* audioData() const { return audioData_.get(); }
    [[nodiscard]] gameplay::MatchResult result() const { return resultOf(world()); }
    presentation::MatchCamera camera;
    // Cut-scene camera (mode 25) while a script plays: triggers 0x2D / 0x2E (director 0x467268).
    [[nodiscard]] const presentation::ScriptCam& scriptCam() const { return scriptCam_; }
    [[nodiscard]] render::Camera viewCamera() const;
    [[nodiscard]] render::Camera shotCamera(bool script) const; // the script shot or the camera object's view
    // The cut-scene's script shot is the view, except in a replay: the replay camera is a separate camera object
    // (0x41B9CC swaps it in), the script shot resumes with the gameplay camera afterwards.
    [[nodiscard]] bool scriptView() const { return scriptCam_.active() && !replaying(); }
    perf::Report* perf = nullptr; // per-frame profiling (--perf-report): sim / audio / snapshot / scene times
    bool menuOpen = false;        // an in-match menu is up (0x43D608): frame() hides the ground markers
    std::string refereeModel; // [graphics] referee_model: model pack id for the referee, empty = FIFA 99 (docs/MODELS.md)
    float viewAspect = 4.0f / 3.0f; // output width / height for the enhanced widescreen arrow cull (MatchScene::setViewAspect)

private:
    std::filesystem::path gameDir_;
    gameplay::MatchSetup setup_;
    std::vector<sim::HumanBinding> humans_;
    std::unique_ptr<sim::MatchData> data_;
    std::unique_ptr<sim::SimRunner> runner_;
    long ticks_ = 0;
    // presentation
    std::unique_ptr<presentation::GameData> gameData_;
    std::unique_ptr<presentation::MatchScene> scene_;
    void loadScene(const presentation::MatchSetup& ps);
    render::Renderer* renderer_ = nullptr; // attachRenderer's (setSurface rebuilds the scene)
    ClipMap clips_;
    presentation::MatchSnapshot base_, prev_, cur_;
    render::Camera prevCam_; // viewCamera() at prev_ (frame() interpolates toward the current one)
    void cameraTicked();     // after a tick's camera step: no interpolation across a snap
    // replay
    bool replayEnabled_ = false;
    presentation::ReplayDirector replay_;
    presentation::RecordIdentity identity_;
    presentation::HudView liveHud_;
    presentation::MatchCamera gameCamera_, replayCamera_; // 0x62C784 / 0x62C788 camera copies (0x436D00)
    bool replayCameraSaved_ = false;                     // 0x62C78C
    std::size_t triggersSeen_ = 0;
    bool skipRequest_ = false;
    presentation::ScriptCam scriptCam_;
    std::size_t scriptCamSeen_ = 0, scriptTrigSeen_ = 0;
    bool cutScene_ = false;     // DAT_005B3404 (trigger 0x2D sets, 0x2E clears; handler 0x4172C0)
    std::uint32_t cutEnds_ = 0; // 0x2E triggers seen (each sets the 2-frame countdown DAT_005B3400)
    void scriptCamTick();
    int replayCam_ = 0; // 0x57D880
    void replayTick();
    void replaySnapshot();
    void enterReplay(bool wipe = true);
    void leaveReplay();
    // Screen transitions 0x4040D8 (per present): state 1 fade-out 0x404588 then callback, state 3 fade-in
    // 0x404550 once the tick counter 0x5B3738 reaches 0x5A3E14 (0x404274), without flipping meanwhile.
    // Both run 0x4051B4 (13 presents at the display rate, assumed 60 Hz: two per tick, blocking the loop).
    void startWipe(bool fadeIn);
    int wipe_ = 0, wipeYaw_ = 0;
    int wipeTicks_ = 0;       // ticks since the fade started: present k = 2 * wipeTicks_ (+1 in the tick's second half)
    int owed_ = 0;            // ticks queued while a fade blocked the loop (DAT_0057C608 backlog)
    float presentAlpha_ = 0;  // frame() alpha: which of the tick's two presents is drawn
    bool step();
    bool wipeIn_ = false;   // 0x404D48(type): 6/7/8 brighten
    bool black_ = false;    // last presents black, nothing flipped until the fade-in
    long steps_ = 0;        // 0x5B3738: MatchLoop_stepTick calls with an unchanged tick mode
    long fadeInAt_ = -1;    // 0x5A3E14 while state 3 is pending
    presentation::MatchSnapshot wipeSnap_;
    render::Camera wipeCam_;
    render::Frame wipeFrame_;
    render::SpriteBatch wipeUi_;
    const render::Frame& overlaid(const presentation::MatchSnapshot& s, const render::Camera& cam, int yaw, bool enhanced, std::uint8_t alpha, bool redraw);
    double lastFrameT_ = 0; // game-time ms of the previous frame() (frame interval for 0x57D4E0)
    // Fade-cut 0x41BC5C (flag 0x57C64C from the immediate handler 0x41BC50, triggers 0xC/0x21/0x24/0x30).
    struct Step { bool more = true, ran = false; }; // ran: MatchLoop_stepTick returned 1 (tick mode unchanged)
    Step stepTick(bool hidden);
    void finishCut();
    bool cutFlag_ = false;  // 0x57C64C
    int cutHidden_ = 0;     // hidden MatchLoop_stepTick calls left (0x41BCB4)
    bool cutReplay_ = false; // an auto replay switched during the hidden ticks: its transition waits for the render
    int deadTicks_ = 0;     // tick mode 5 (0x41B628(0, 2)) and its change tick
    // audio
    std::unique_ptr<audio::match::AudioData> audioData_;
    std::unique_ptr<audio::match::Director> director_;
    std::unique_ptr<audio::match::Player> audioPlayer_;
    std::unique_ptr<audio::match::DirectorSink> sink_;
    struct TimedSink; // forwards to sink_, timing the Director work inside the sim tick (perf::M::Commentary)
    std::unique_ptr<TimedSink> timedSink_;
};

// Human bindings for MatchSetup::controllers of machine 0 (local play; key = index into in.devices()): assigns the
// devices' sides in `in` and returns one binding per human in table order (controller c = c-th human, device type 0
// as f99_input reports the keyboard layout). `deviceIds[c]` = the device of controller c.
std::vector<sim::HumanBinding> bindHumans(input::Input& in, std::span<const gameplay::ControllerRef> controllers, std::vector<std::uint32_t>& deviceIds);

struct MatchPlayOptions {
    presentation::CameraMode camera = presentation::CameraMode::Tele;
    bool enhanced = false;
    bool joltBall = true; // local match only; network matches already carry the host's choice
    std::string refereeModel; // [graphics] referee_model: model pack id for the referee, empty = FIFA 99 (docs/MODELS.md)
    bool radar = false, numbers = false, indicators = true; // options +0x2A / +0x2B / +0x29
    bool audio = true;
    long maxTicks = 0; // > 0: stop after this many ticks (window smoke runs; no result before full time)
    // Network game (docs/NETWORK_PROTOCOL.md): pad words go through the lockstep session; `in`'s devices
    // with a side are this machine's devices in roster order. The session must be Running.
    net::Session* net = nullptr;
    perf::Report* perf = nullptr; // --perf-report: per-frame timings, renderer counters, pacing
    // Pause screens (FCLG strings, names, options, team management): the front end's game; null = Game::load(gameDir).
    gameplay::Game* game = nullptr;
    bool* exitRequested = nullptr; // set when the pause menu's Exit to Windows is confirmed (0x57C604 = 4)
    // In/out: the front end's 0x49715C state; the match audio continues it and the final state is written back.
    audio::Rand49715c::State* audioRand = nullptr;
};

// Windowed match from kick-off to full time (ESC: pause menu PMPAUSG, Resume / Quit Match). Returns
// nullopt when stopped before full time (quit, window closed or tick limit).
std::optional<gameplay::MatchResult> playMatch(render::Renderer& r, platform::Window& window, input::Input& in,
                                               const std::filesystem::path& gameDir, const gameplay::MatchSetup& setup,
                                               const MatchPlayOptions& opt);

// Offscreen run: `maxTicks` ticks (0 = to full time) with scripted pad words, PNG screenshots at the
// listed ticks (`<shotStem>_t<tick>.png`) and optionally the audio timeline mixed to a WAV file.
struct MatchOffscreen {
    std::filesystem::path gameDir;
    long maxTicks = 0;
    std::vector<long> shotTicks;
    std::string shotStem;            // e.g. /tmp/match -> /tmp/match_t000300.png
    std::uint32_t width = 1280, height = 960;
    std::string inputScript;         // lines "<tick> <controller> <pad bits hex>" (held until changed)
    std::string audioWav;            // non-empty: offline mixdown of the audio timeline
    presentation::CameraMode camera = presentation::CameraMode::Tele;
    bool enhanced = false;
    bool joltBall = true; // [game] ball_physics, independent of presentation
    std::string refereeModel; // [graphics] referee_model: model pack id for the referee, empty = FIFA 99 (docs/MODELS.md)
    bool radar = false, numbers = false, indicators = true; // options +0x2A / +0x2B / +0x29
    perf::Report* perf = nullptr; // --perf-report: render every tick (renderOffscreen) and profile it
};
// Only a completed match returns a result; tick-limited previews and highlight playback return nullopt.
std::optional<gameplay::MatchResult> runMatchOffscreen(render::Renderer& r, const gameplay::MatchSetup& setup, const MatchOffscreen& o);

// `fifa99 --scene match`: a friendly between FCDB teams `home`/`away` set up through the gameplay layer
// (options.sav or defaults, keyboard on the home side), windowed or offscreen.
struct MatchSceneRun {
    std::filesystem::path gameDir;
    int home = 110, away = 69;
    std::uint32_t seed = 0;      // 0 = from the clock
    int halfIndex = -1;          // options +0x23 half length index 0..6 (-1 = options value)
    int tieBreak = -1;           // DAT_0065EEEC (sim::Options::tieBreak) for the friendly; -1 = setup default
    presentation::CameraMode camera = presentation::CameraMode::Tele;
    bool windowed = true, fullscreen = false, audio = true;
    MatchOffscreen offscreen;
    // Network: host (`netHost`) or join `netJoin` ("addr[:port]", "lan" = first game found by broadcast).
    bool netHost = false;
    std::string netJoin;
    std::uint16_t netPort = net::kDefaultPort;
    int netMachines = 2;
    std::string netSides;        // local devices' sides in device order, e.g. "h" or "a,h" (default host h, client a)
    std::string machineName = "Machine Name";
    std::string perfReport;      // non-empty: write the profile (Markdown, docs/PERFORMANCE.md) to this file
    bool joltBall = true;        // [game] ball_physics / --ball-physics: local games and games we host
    std::string refereeModel; // [graphics] referee_model: model pack id for the referee, empty = FIFA 99 (docs/MODELS.md)
    int surface = -1;            // --weather: options surface column 0..4 ("chrsw"); -1 = options value
};
int runMatchScene(const MatchSceneRun& run, render::VulkanConfig cfg, const render::RenderSettings& settings, const config::Settings& config);

// ------------------------------------------------------------------------------------- network match
// --scene match --net-*: the Start message carries a gameplay::NetRecipe (encodeNetRecipe / netRecipeSetup in
// f99/gameplay/match_setup.hpp) and the controllers are the roster's devices (rosterControllers). A front-end network
// game builds the setup on every machine from the lockstepped front end (Controller Select table).
std::vector<sim::HumanBinding> netBindings(std::span<const gameplay::ControllerRef> controllers); // controller c = c-th entry
// Roster devices with a side as controllers (machine-major, slot = device index, key = registry key; 0x466600 order).
std::vector<gameplay::ControllerRef> rosterControllers(const std::vector<net::RosterEntry>& roster);
// Net barrier 0x459B84(0x14) (Match_run 0x40A75F, after the match is loaded): enters the session's next barrier and
// polls until every machine has reached it with the same state and physics probe.
bool netBarrier(net::Session& s, const sim::World& world);
// Keeps a session serviced (poll: acknowledgements, keep-alive repeats, time-outs) on its own thread while this
// thread loads a match. The exe's game-loop timers (0x45D1A0, slots 0x65FA30) carry only the match tick 0x41B704,
// installed after the load; its link is serviced by the transport outside the game loop [INFERENCE], so a long load
// never silences a machine. The owner must not touch the session while one is alive.
class SessionService {
public:
    explicit SessionService(net::Session* s);
    ~SessionService();
    SessionService(const SessionService&) = delete;
    SessionService& operator=(const SessionService&) = delete;
private:
    std::jthread thread_;
};
// Lockstep step: submit `local` (if non-null and the lead allows), poll, then run every complete frame
// (pad of controller c from frame[machine][kPadWord + slot], Input_readPadBits 0x4664F8) and report state hashes.
// `before` (optional) sees each frame first and returns false to hold the sim for it (an in-match screen is up);
// `after` runs after each sim tick. Returns the number of frames taken.
int netAdvance(MatchPlay& m, net::Session& s, std::span<const gameplay::ControllerRef> controllers, const net::Record* local, std::uint64_t nowMs,
               const std::function<bool(const net::Frame&)>& before = {}, const std::function<void()>& after = {});
// Headless lockstep match on a Running session (from its current tick): local pads from `inputScript`
// ("<tick> <slot> <bits hex>"), `maxTicks` ticks (0 = full time). Returns the final sim::stateHash (nullopt on
// hang-up / desync).
std::optional<std::uint64_t> runNetMatchHeadless(net::Session& s, const gameplay::MatchSetup& setup, const std::filesystem::path& gameDir,
                                                 long maxTicks, const std::string& inputScript, perf::Report* perf = nullptr);

} // namespace f99::app
