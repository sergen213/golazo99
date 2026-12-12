#pragma once
// Interactive front end: screen stack, the layout message system (OM_* / SM_* records of the LAY/INC/VIS
// files) and per-screen controllers ported from the exe's screen handlers (registered in the exe by
// 0x485F34(name, handler); one controller per handler). Docs: docs/FRONTEND.md.
#include "f99/gameplay/game.hpp"
#include "f99/config/settings.hpp"
#include "f99/gameplay/match_setup.hpp"
#include "f99/net/session.hpp"
#include "f99/ui/ui.hpp"

#include <array>
#include <deque>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace f99::ui {

// SM_* screen messages (DATA/FEART/FEMSG.BIN values; the exe handler receives the id in DX).
enum Sm : int {
    SM_CREATE = 0, SM_DESTROY = 1, SM_INIT = 2, SM_INITOBJECTS = 3, SM_PURGE = 4, SM_DRAW = 8, SM_TICK = 9, SM_QUIT_OVERLAY = 10,
    SM_QUIT_GAME = 11, SM_DIALOG_RETURN = 12, SM_BUTTON_DOWN = 13, SM_BUTTON_UP = 14, SM_FORWARD = 15, SM_BACKWARD = 16,
    SM_HOTKEY = 17, SM_PROCESS_SELECTION = 18, SM_PROCESS_HIGHLIGHT = 19, SM_PROCESS_SCROLL = 20, SM_PROCESS_CANCEL = 21,
    SM_PROCESS_DRAG = 22, SM_ALPHAKEY_DOWN = 23, SM_ALPHAKEY_UP = 24, SM_HOTKEY_DOWN = 25, SM_HOTKEY_UP = 26,
    SM_MOUSE_COORD = 27, SM_DEFAULT_HILITE_OBJECT = 28, SM_HILITED_OBJECT = 29, SM_UNHILITE_OBJECT = 30,
    SM_GOTO_SCREEN = 31, SM_CONTROLLER_SELECT = 32, SM_SWAPHILITE = 33, SM_IORESULT = 34, SM_SET_NO_DRAW = 35,
    SM_PLAYSOUND = 36,
};

// FEJ_* input bits (FEMSG.BIN). FEJ_CR / FEJ_ESC / FEJ_KEY* are key codes, not bits.
enum Fej : std::uint32_t {
    FEJ_UP = 0x4000000, FEJ_DOWN = 0x8000000, FEJ_RIGHT = 0x10000000, FEJ_LEFT = 0x20000000,
    FEJ_BUTA = 0x10000, FEJ_BUTB = 0x20000, FEJ_BUTC = 0x40000, FEJ_BUTX = 0x80000, FEJ_BUTY = 0x100000,
    FEJ_BUTZ = 0x200000, FEJ_BUTL = 0x400000, FEJ_BUTR = 0x800000, FEJ_SELECT = 0x1000000, FEJ_START = 0x2000000,
    FEJ_MOUSEL = 0x40000000, FEJ_MOUSER = 0x80000000,
};
// FEJ_* symbol name -> bit (0 when unknown); used to match Message keyMask fields.
std::uint32_t fejBit(std::string_view name);
// PMREPLAY has transport and camera buttons but no directional links in the PC layout.
void navigateReplay(Screen& screen, std::string_view direction);
// Keyboard device (Input_readKeyboard 0x42E2D0) for a PC set-1 scan code: the FEJ bit of the d-pad table 0x57E188
// (arrows) or button table 0x57E130 (A S D Q W E -> BUTA..BUTZ, LCtrl / LShift -> BUTL, Alt / Ins -> BUTR, Space ->
// SELECT), and the key word of 0x497A30 (tables 0x57F688 normal / 0x57F6E3 shift / 0x57F73E caps / 0x57F799 ctrl /
// 0x57F7F4 alt: < 0x80 the character, 0x80..0x8F v << 8, >= 0x90 (v & 0x7F) << 8, e.g. arrows 0x4800 / 0x5000 /
// 0x4B00 / 0x4D00, Enter 0x0D, Esc 0x1B, Backspace 8).
struct KeyboardInput {
    std::uint32_t fej = 0, word = 0;
};
[[nodiscard]] KeyboardInput keyboardInput(int scan, bool shift, bool caps, bool ctrl, bool alt);

// FESFX_* front-end sound ids.
enum Fesfx : int { FESFX_ABORT = 0, FESFX_CURSOR = 1, FESFX_SELECT = 2, FESFX_SELECTNEXT = 3, FESFX_SCROLL = 4, FESFX_RANDOM = 5, FESFX_END = 6, FESFX_NONE = 7 };

struct ScreenMsg {
    int id = 0;            // Sm
    int sender = -1;       // object index in the current screen (-1 = none / screen)
    std::string senderName{}; // OBJECTNAME of the sender ("" = none)
    std::uint32_t key = 0; // FEJ bits of the input that triggered it
    int param1 = 0, param2 = 0;
    [[nodiscard]] bool from(std::string_view name) const { return formats::iequals(senderName, name); }
};

class FrontEnd;
class MatchHost; // f99/ui/pause.hpp
// Returns true when handled (the exe handlers return 1 unless they fall through to the default 0x486370).
using ScreenHandler = std::function<bool(FrontEnd&, const ScreenMsg&)>;

struct ControllerInfo {
    std::string screen;     // upper case screen name
    std::uint32_t exeHandler = 0; // handler VA in FIFA99.EXE
    ScreenHandler handler;
};

// Output side effects the app consumes.
struct AudioSink {
    virtual ~AudioSink() = default;
    virtual void sfx(int fesfx) { (void)fesfx; }
    virtual void music(std::string_view track) { (void)track; } // "" stops
    // Sound of the playing FE video (its SCHl stream, SNDSTRM 0x43D73C / 0x4B0FB0); stream == nullptr stops it.
    virtual void videoAudio(std::shared_ptr<const std::vector<std::uint8_t>> file, const formats::SchlStream* stream) {
        (void)file, (void)stream;
    }
};

// Port addition: the launcher's graphics settings inside FOPTION / PMOPTION (Audio/Visual tab, docs/FRONTEND.md). The
// app implements it over its renderer and window; without one (offscreen shots, tests) the graphics rows stay hidden.
struct GraphicsHost {
    struct Caps {
        bool rayQuery = false;  // render::RenderCaps::rayQuery: ray-traced shadows / GI
        bool hdrOutput = false; // render::RenderCaps::hdrOutput: an HDR10-capable surface
    };
    virtual ~GraphicsHost() = default;
    [[nodiscard]] virtual config::GraphicsSettings graphics() = 0; // current [graphics] values
    [[nodiscard]] virtual Caps caps() = 0;
    // Selectable window sizes (display modes and the current size); {0, 0} = desktop size is always offered too.
    [[nodiscard]] virtual std::vector<std::pair<std::uint32_t, std::uint32_t>> resolutions() = 0;
    // Applies at once (renderer, swapchain, window) and saves settings.ini.
    virtual void apply(const config::GraphicsSettings& g) = 0;
};

class FrontEnd {
public:
    // inGame: the in-match screen set (DATA/BEART pm*, 0x45C224 = 1) driven by app/match_play through `match`.
    FrontEnd(Resources& res, gameplay::Game& game, AudioSink* audio = nullptr, bool inGame = false);
    [[nodiscard]] bool inGame() const { return inGame_; } // 0x45C224
    MatchHost* match = nullptr;
    GraphicsHost* graphics = nullptr; // port addition: in-game graphics settings (FOPTION Audio/Visual tab)
    void setAudio(AudioSink* audio) { audio_ = audio; }
    ~FrontEnd();

    [[nodiscard]] gameplay::Game& game() { return *game_; }
    [[nodiscard]] Resources& resources() { return *res_; }
    [[nodiscard]] Screen& screen(); // top of the stack (throws when empty)
    [[nodiscard]] bool hasScreen() const { return !stack_.empty(); }
    [[nodiscard]] std::string currentName() const;
    // Screen under the current pop-up (nullptr when the top is not an overlay).
    [[nodiscard]] Screen* below();

    // 0x45B618(name): replace the current screen (applied before the next tick/draw, as the exe queues it).
    void gotoScreen(std::string_view name);
    // 0x45B5C8: back to the previous (non-pop-up) screen.
    void back() { if (!previous_.empty()) gotoScreen(previous_); }
    // Overlay (ISPOPUP screen) on top of the current one; closing returns SM_DIALOG_RETURN to the screen below.
    void pushPopup(std::string_view name);
    void closePopup(int result);
    // 0x487710: the MESSAGE pop-up with an FCLG string and the exe's button set (EBX, 0x66C2A0: 0/3 BTN1, 1/5/7/8
    // both, 2/4 BTN2, 6 none + auto-close after `delayCs` FE-clock ticks); result comes back as SM_DIALOG_RETURN
    // (param1 = 0 BTN1, 1 BTN2, 2 timeout).
    // When `onClose` is set (callback mode 0x487D3C / 0x66C298) it receives the exe value (1 BTN1, 0 BTN2, 2 timeout,
    // 0x487DDB / 0x487E0C / 0x487D9F) instead of the screen getting SM_DIALOG_RETURN.
    // `popup` = the pop-up screen (stack argument of 0x487710: "MESSAGE" in the front end, "pmover2" / "pmover1" or the
    // TM pm*mes screens in game); `code` = the caller's dialog code kept in 0x66C294 (dialogCode()).
    void messageBox(std::string text, int buttonSet, std::uint32_t delayCs = 0, std::function<void(int)> onClose = {},
                    std::string_view popup = "MESSAGE", int code = 0);
    [[nodiscard]] int dialogCode() const { return dialogCode_; } // 0x66C294
    [[nodiscard]] std::uint32_t messageDeadline() const { return messageDeadline_; } // 0x66C28C (0 = none)
    void quit() { quit_ = true; } // Exit confirmed (0x48A2C0 path)
    [[nodiscard]] bool quitRequested() const { return quit_; }

    // Network state the SM_HOTKEY default reads (set by MLTIPLYR / the app's network session).
    struct NetFlags {
        bool gameRunning = false; // 0x459B84(0xC): network game up (DAT_0065F654)
        bool lobby = false;       // 0x4FC8C0: MLTIPLYR state pointer 0x679908 non-null
        bool lobbyBusy = false;   // [0x67990C]+8 (0x4FC8E8 blocks F1..F10 while set)
    };
    NetFlags net;
    // MLTIPLYR network game (IPX replaced by f99_net UDP, docs/NETWORK_PROTOCOL.md): the "IPX service" opened by
    // net command 5 (0x45936C) is the UDP transport plus the game browser; INIT / JOIN create the session.
    struct NetGame {
        std::unique_ptr<net::UdpTransport> transport;
        std::unique_ptr<net::Browser> browser;
        std::unique_ptr<net::Session> session;
        bool started = false;        // start event 0x20000 seen (net command 0xC: network game running)
        bool matchRequested = false; // the session's match was handed to the app
        bool lockstep = false;       // the session runs: the front end steps on its frames (beginLockstep)
        std::uint32_t frames = 0;    // front-end frames run on the session
        sim::BallPhysics ballPhysics = sim::BallPhysics::Jolt; // validated Start, not this machine's preference
        [[nodiscard]] static std::uint64_t now(); // ms, steady clock (session time-outs run on wall time)
    };
    struct NetConfig {
        std::uint16_t port = net::kDefaultPort;   // the IPX socket 0x452 of Net_ipxBind 0x548330
        std::vector<std::string> direct;          // host addresses also asked by unicast (direct connect)
        bool portGiven = false;                   // --net-port: wins over settings.ini [network] port in the lobby
        sim::BallPhysics hostPhysics = sim::BallPhysics::Jolt;
    };
    NetConfig netConfig;
    std::unique_ptr<NetGame> netGame;
    // After a network match (or when its session ends): hang up and leave the network game.
    void endNetGame();
    // F-key / hotkey index of a PC scan code (table 0x57E030, Input_readKeyboard 0x42E344: Esc 1, F1..F10 2..0xB,
    // F11/F12 0xC/0xD, 1..0 0xE..0x17, T 0x18, Y 0x19, KP+ 0x1A, '-' 0x1B, '=' 0x1C, KP- 0x1D, ScrLk 0x1E, Tab 0x1F).
    [[nodiscard]] static int hotkeyIndex(int scan);

    // Match hand-off. In a front-end network game every machine reaches the loading screen on the same session frame
    // and requests its own (identical) setup; the app continues the frame stream into the match.
    void requestMatch(gameplay::MatchSetup s);
    std::optional<gameplay::MatchSetup> takeMatchRequest() { return std::exchange(match_, std::nullopt); }
    [[nodiscard]] bool hasMatchRequest() const { return match_.has_value(); }
    // OMLIST_* cursor / scroll operation on list object `object` (as a layout message would send it).
    void listOp(int object, std::string_view op);
    // The app calls this after the match scene returns (after gameplay::ingestResult when played): goes to the
    // screen the front end resumes on (competition modes: the mode's table screen; else Match Select).
    void matchFinished(bool played);
    [[nodiscard]] const std::string& previousName() const { return previous_; } // what back() returns to

    // Input (640x480 virtual coordinates). Mouse is the primary FE input; keys are FEJ bits.
    void pointerMove(int x, int y);
    void pointerDown(int x, int y);
    void pointerUp(int x, int y);
    void key(std::uint32_t fej); // press+release at once (scripts, tests, controllers)
    // A keyboard press (scan code, modifiers): keyboardInput()'s FEJ bit then key word, or only the key word while
    // the focused object is an Edit in input mode 1 (typing: A/S/D... are characters, not buttons). `hold` (the app's
    // physical key): the FEJ bit goes through the held-button repeat (UP on keyboardKeyUp / when due) instead of key().
    void keyboardKey(int scan, bool shift, bool caps, bool ctrl, bool alt, bool hold = false);
    void keyboardKeyUp(int scan);
    // Advances the front end by `ms` milliseconds: FE clock, pending screen switch, SM_TICK. In a running network game
    // (lockstep()) it instead submits this machine's input records (30 Hz) and runs one 1/30 s frame per session
    // frame with the merged input.
    void tick(std::uint32_t ms = 20);
    [[nodiscard]] bool lockstep() const { return netGame && netGame->lockstep; }
    // The in-match screens of a network game (0x45C224 FE kind 1 on the session, 0x460E44(4)): input is captured
    // into this machine's record (frameRecord, one per 30 Hz tick) and the screens run only from runFrame: the input
    // owner machine's buttons / pointer / keys (0x6605EA: the machine that opened the screen, 0x41B3E1, else machine 0).
    void setFrameDriven(bool on, int machine = 0);
    [[nodiscard]] net::Record frameRecord() { return buildRecord(); }
    void runFrame(net::Frame f, int owner);
    // A file the front end loads (`read`: its bytes, empty when absent). In a running network game the server's copy
    // is used on every machine (net commands 0x1F / 0x21: the server reads and sends it under `tag`, each client
    // waits for it, e.g. the save list 0x43B67A and the game save 0x43A279); otherwise read() itself. Throws when the
    // session ends while waiting.
    std::vector<std::uint8_t> sharedFile(const std::string& tag, const std::function<std::vector<std::uint8_t>()>& read);
    // Input mode 0x6605E9 (net command 7, read by command 8): 1 while Controller Select is up (FCONTROL SM_INIT 0x4660E5
    // / SM_PURGE 0x465E75); the FE loop 0x45B88E then sends SM_CONTROLLER_SELECT each input frame and the record
    // carries the device slot words (0x481264 -> 0x480D24).
    void setInputMode(int mode);
    [[nodiscard]] int inputMode() const { return inputMode_; }
    // The frame SM_CONTROLLER_SELECT reads (0x460E44(5)): one net::Record per machine; ownMachine() = 0x459B84(9).
    [[nodiscard]] const net::Frame& inputFrame() const { return frame_; }
    [[nodiscard]] int ownMachine() const { return ownMachine_; }
    [[nodiscard]] int inputOwner() const { return inputOwner_; } // 0x460E44(4): machine controlling the shared menu
    // Local devices (registry 0x66B8FC; key = index): 0 the keyboard (type 1), fed by this front end's own key input;
    // the app passes the gamepads' pad words (keys 2.., type 6; null when disconnected) every frame.
    void setGamepadPads(const std::vector<std::optional<std::uint32_t>>& pads);
    void resetInput(); // returning from a match or opening a new pause menu
    // 0x45C22C: FE clock in 1/100 s; 0x45C23C: clock value of the last input.
    [[nodiscard]] std::uint32_t clock() const { return clock_; }
    [[nodiscard]] std::uint32_t lastInput() const { return lastInput_; }
    [[nodiscard]] std::vector<DrawCommand> draw();

    // Sends a screen message to the current screen's controller (default handling when absent/unhandled).
    bool send(const ScreenMsg& m);
    // 0x4AE054: queue a menu sound for this frame (screen code: no object, priority 0); flushed by tick().
    void sfx(int fesfx) { queueSfx(-1, fesfx, 0); }
    void music(std::string_view track);

    // Registry (all controllers of ui/src/screens; screens without a controller still navigate by data).
    static const std::map<std::string, ControllerInfo>& controllers();

private:
    struct Entry {
        std::unique_ptr<Screen> screen;
    };
    Resources* res_;
    gameplay::Game* game_;
    AudioSink* audio_;
    std::vector<Entry> stack_;
    std::optional<std::string> pending_;
    std::string previous_;
    std::optional<gameplay::MatchSetup> match_;
    bool quit_ = false, inGame_ = false;
    int dialogCode_ = 0;
    std::uint32_t clock_ = 0, clockMs_ = 0, lastInput_ = 0;
    std::function<void(int)> messageCallback_; // 0x66C298
    const char* hotkeyTarget_ = nullptr;        // 0x5832D4 (kept between presses like the exe's static)
    void hotkeyDefault(int index);              // SM_HOTKEY default 0x4870B8
    [[nodiscard]] bool enterConfirms();         // port: Enter acts as FEJ_BUTC on this screen / focus
    std::uint32_t messageDeadline_ = 0;
    int pressed_ = -1;
    // 0x66C160 == 1 once the pointer moved (0x486CAD; 0x48739C sets the input source, 2 = keyboard) and its position
    // 0x66C158 / 0x66C154: screen entry then hilites the object under the pointer or nothing (0x486D74).
    bool pointerMode_ = false;
    int pointerX_ = 0, pointerY_ = 0;
    void pointerHilite(int object); // 0x486D74
    std::map<std::string, ScreenRef> refs_;
    void switchNow(const std::string& name, bool popup);
    std::map<std::string, int> groupFocus_; // GROUPID -> last hilited member
    void deliver(int object, std::string_view trigger, std::uint32_t key);
    void dispatch(int object, const formats::LayoutMessage& m, std::uint32_t key);
    void listPointer(int object, int x, int y); // list OM_TICK pointer pick 0x5138F0
    int listPointerRow_ = -1;                   // 0x67C798
    // Scroll bar (class 0x518618): pointer region 0x518DFC, OM_BUTTON_DOWN 0x51946C, OM_BUTTON_UP 0x519554, thumb drag
    // 0x518FF7 (+0x170 / +0x178); region bits +0x166 (cleared by OM_UNHILITE 0x519430).
    int scrollBarHit(int object, int x, int y);
    void scrollBarPress(int object, std::uint32_t fej, int x, int y);
    void scrollBarRelease(int object);
    void scrollTargets(const Screen::ScrollBarGeom& g, std::string_view op);
    int sbDrag_ = -1, sbLast_ = 0, sbRegionObj_ = -1, sbRegion_ = 0;
    // Held-button repeat (0x45B860): see holdPress.
    void keyDown(std::uint32_t fej);
    void keyUp(std::uint32_t fej);
    void holdPress(std::uint32_t fej);
    void holdRelease(std::uint32_t fej);
    void holdTick();
    struct Held {
        std::uint32_t fej = 0;
        bool down = false, waitUp = false, upNext = false, first = false, dir = false;
        std::uint32_t next = 0;
    } held_;
    int repeatDelay_ = 6; // 0x65F9D4 (0x45B3DC; list AUTOREPEATRATE via 0x45B574)
    std::uint32_t heldWord_ = 0; // 0x65FA00: character word whose key is down (UP sent on release, 0x45BDAD)
    void pumpVideoAudio(Screen& s);
    // 0x4AE054: one sound per frame, the highest priority (ties: the latest) wins; object sounds need a
    // visible, enabled object of a class with sounds on (ctor flag 0x2000) whose `Sound` mask allows `fesfx`.
    void queueSfx(int object, int fesfx, int priority);
    void flushSfx(); // 0x4AE0A8 (per frame from 0x45B7CA)
    int sfxQueued_ = -1, sfxPriority_ = 0; // 0x58792C, 0x587930
    void popScreen(); // SM_PURGE + SM_DESTROY, stops its videos (0x486B30)
    void logicTick(std::uint32_t ms); // one front-end frame: clock, held repeat, screen switch, SM_TICK, sounds
    // Network game: this machine's input until its next record (presses / clicks / taps latched until sampled so a
    // press and release between two records still reach the frames), the merged input last applied.
    struct Capture {
        std::uint32_t fej = 0, fejPressed = 0, word = 0, wordTap = 0;
        int x = 0, y = 0;
        bool btn = false, btnPressed = false, ptrDirty = false;
        std::deque<int> hotkeys;
    } cap_;
    bool applying_ = false; // applyFrame drives the public input entry points
    [[nodiscard]] bool capturing() const { return (lockstep() || frameDriven_) && !applying_; }
    bool frameDriven_ = false;
    std::uint32_t drivenFrames_ = 0;
    std::uint32_t sample3_ = 0; // record clock in 1/3 ms (one record per 100)
    std::uint32_t mergedFej_ = 0, mergedWord_ = 0;
    bool mergedBtn_ = false;
    int mergedX_ = -1, mergedY_ = -1;
    int inputOwner_ = 0;    // 0x6605EA: machine whose record drives buttons / pointer / keys (0x460E44(4))
    int hotkeyMachine_ = 0; // 0x6605EB: machine of the frame's merged hotkey word (0x460D58)
    std::string netNotice_; // event-queue box of the ended network game, shown at the next tick (endNetGame)
    void beginLockstep();
    void lockstepTick(std::uint32_t ms);
    net::Record buildRecord();
    void applyFrame();
    // Devices: keyboard pad word from the FE keys (FEJ >> 26 d-pad, >> 12 buttons), taps latched until read; per device
    // the 0x480AD4 direction latch (+5) and 0x480A40 button latch (+6): a latched bit is reported once, on release.
    std::uint32_t kbPad_ = 0, kbTap_ = 0;
    std::vector<std::optional<std::uint32_t>> padLevels_;
    std::uint32_t gamepadFej_ = 0, passButton_ = 0, backButton_ = 0;
    void menuButtons(std::uint32_t up, std::uint32_t down);
    std::array<std::uint8_t, 4> dirLatch_{};
    std::array<std::uint16_t, 4> btnLatch_{};
    void deviceWords(net::Record& r);
    int inputMode_ = 0; // 0x6605E9
    net::Frame frame_;
    int ownMachine_ = 0;

public:
    // OM_HILITE on an object: moves focus, fires OM_UNHILITE on the old and OM_HILITE on the new object.
    void setFocus(int object);
    // Fires `trigger` (OM_*) on an object of the current screen as if it had received it (scripts / controllers).
    void fire(int object, std::string_view trigger, std::uint32_t key) { deliver(object, trigger, key); }
};

// PLY1 (objecttype 19, class 0x517AD4) on TEAMEDIT / PLYREDIT: the 0x48BA58 data block the editors hand to the 3D
// player preview (0x4059F0), drawn by the app (app/frontend_preview.cpp) inside `rect`.
struct PlayerPreview {
    int mode = 0;                         // 0x405534 EDX: 0 team editor (turning, clip ULSLGC5), 1 player editor (GLJOGA1)
    Rect rect;                            // PLY1 bounds
    std::array<std::uint32_t, 20> team{}; // FCDB words carrying the edited kit (+0x10..+0x19)
    bool away = false;                    // +4
    std::uint16_t player = 0;             // +8
    bool keeper = false;                  // +0xC
    std::array<std::uint8_t, 5> looks{};  // +0x1A..+0x1E: skin, face, facial hair, hair colour, hair type
};
// Non-null while an editor screen is open (set at its SM_INIT, cleared at SM_DESTROY).
const PlayerPreview* playerPreview();

// Controller registration: each screens/*.cpp file defines one of these and adds its handlers.
using Registry = std::map<std::string, ControllerInfo>;
void add(Registry& r, std::string_view screen, std::uint32_t exeHandler, ScreenHandler h);
void registerCoreScreens(Registry& r);            // FrontEndModes: legalscr, fevideo, title, matchsel, credits
void registerCompetitionScreens(Registry& r);     // FeCompetition: season menu, creators, fixtures/standings/results/charts, Dream League
void registerTeamManagementScreens(Registry& r);  // FeTeamMgmt: tm*, plyredit, teamedit
void registerOptionsSaveScreens(Registry& r);     // FeOptionsSaves: foption, loadgame, savegame, loadhigh
void registerMatchFlowScreens(Registry& r);       // FeMatchFlow: x TEAM, x CONTROL, x STADIUM, x LOAD
void registerMultiplayerScreens(Registry& r);     // MLTIPLYR lobby (ui/src/screens/multiplayer.cpp)
void registerPauseScreens(Registry& r);           // in-match pm* screens (ui/src/screens/pause.cpp)
// FOPTION / PMOPTION: true while one of the graphics pages (port addition) is shown instead of the tab rows.
[[nodiscard]] bool optionsGraphicsPage();

} // namespace f99::ui
