// Windowed front-end gamepad path with a virtual SDL gamepad: f99_input samples the pad, the app hands the pad
// words to the front end (setGamepadPads, devices after the keyboard = keys 2.., type 6) and Controller Select
// (FCONTROL, 0x480D24 slot words, SM_CONTROLLER_SELECT 0x465EDA) moves the pad to a side; the kick-off request
// binds it (key 2 = the first gamepad, input::Input::devices()[1]).
#include "check.hpp"
#include "f99/input/input.hpp"
#include "f99/ui/frontend.hpp"

#include <SDL3/SDL.h>
#include <algorithm>

using namespace f99;

namespace {

void pump(input::Input& in) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) in.handle(e);
}

// One app frame (app/frontend.cpp): the gamepads' pad words, then the front-end tick.
void frame(ui::FrontEnd& fe, input::Input& in) {
    pump(in);
    fe.setGamepadPads(in.sampleGamepads());
    fe.tick(20);
}

} // namespace

int main() {
    auto root = gameDirOrSkip();
    setenv("XDG_DATA_HOME", "/tmp/f99_test_frontend_gamepad", 1);
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1234/0x5678"); // only the virtual pad, no real one
    CHECK(SDL_Init(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD));
    config::Settings settings;
    input::Input in(settings);

    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1;
    d.button_mask = (1u << (SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1)) - 1;
    d.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    d.vendor_id = 0x1234, d.product_id = 0x5678;
    d.name = "Test Pad";
    const SDL_JoystickID jid = SDL_AttachVirtualJoystick(&d);
    CHECK(jid != 0);
    pump(in);
    CHECK(in.devices().size() == 2 && in.devices()[1].kind == config::DeviceKind::Gamepad);
    SDL_Joystick* joy = SDL_OpenJoystick(jid);
    CHECK(joy);

    auto game = gameplay::Game::load(root);
    ui::Resources res(root, ui::Language::English);
    ui::FrontEnd fe(res, game, nullptr);
    fe.gotoScreen("MATCHSEL");
    frame(fe, in);
    CHECK(fe.currentName() == "MATCHSEL");
    auto button = [&](SDL_GamepadButton b, bool down) {
        CHECK(SDL_SetJoystickVirtualButton(joy, b, down));
        SDL_UpdateJoysticks();
        frame(fe, in);
    };
    auto tap = [&](SDL_GamepadButton b) { button(b, true), button(b, false); };

    // Real MATCHSEL.INC navigation and its Quick Match action (0x4EC313), without the mouse.
    CHECK(fe.screen().focus() == fe.screen().find("QKBN"));
    fe.keyboardKey(0x4B, false, false, false, false, true); // keyboard and pad hold the same direction
    button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
    fe.keyboardKeyUp(0x4B);
    frame(fe, in);
    CHECK(fe.screen().focus() == fe.screen().find("QKBN")); // one device is still holding it
    button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
    CHECK(fe.screen().focus() == fe.screen().find("FRBN"));
    tap(SDL_GAMEPAD_BUTTON_EAST);
    CHECK(fe.currentName() == "FTEAM");
    tap(SDL_GAMEPAD_BUTTON_BACK);
    CHECK(fe.currentName() == "MATCHSEL");
    tap(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    CHECK(fe.screen().focus() == fe.screen().find("ESBN"));
    tap(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    CHECK(fe.screen().focus() == fe.screen().find("QKBN"));
    tap(SDL_GAMEPAD_BUTTON_SOUTH);
    CHECK(fe.currentName() == "FCONTROL" && fe.inputMode() == 1);

    // Stick right: the direction is latched (0x480AD4) and reported on release; SM 0x20 puts key 2 on the away side.
    CHECK(SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFTX, 0x7000));
    SDL_UpdateJoysticks();
    frame(fe, in), frame(fe, in);
    CHECK(game.selection.controllers.find(0, 2) < 0); // still held: nothing yet
    CHECK(SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFTX, 0));
    SDL_UpdateJoysticks();
    frame(fe, in), frame(fe, in);
    const int e = game.selection.controllers.find(0, 2);
    CHECK(e >= 0 && game.selection.controllers.entries[0][std::size_t(e)].side == 1);

    button(SDL_GAMEPAD_BUTTON_START, true);
    CHECK(!fe.takeMatchRequest());
    button(SDL_GAMEPAD_BUTTON_START, false);
    frame(fe, in); // FLOAD -> kick-off request
    auto m = fe.takeMatchRequest();
    CHECK(m.has_value());
    bool bound = false;
    for (const auto& c : m->controllers) bound = bound || (c.machine == 0 && c.side == 1 && c.key == 2 && c.devType == 6);
    CHECK(bound);

    // In session-driven menus the owner's input, not the local render frame, moves the focus.
    fe.resetInput();
    fe.gotoScreen("MATCHSEL");
    fe.tick(20);
    fe.setFrameDriven(true);
    tap(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    CHECK(fe.screen().focus() == fe.screen().find("QKBN"));
    const auto right = fe.frameRecord();
    const auto neutral = fe.frameRecord();
    fe.runFrame({right, neutral}, 1);
    CHECK(fe.screen().focus() == fe.screen().find("QKBN"));
    fe.runFrame({neutral, right}, 1);
    fe.runFrame({neutral, neutral}, 1);
    CHECK(fe.screen().focus() == fe.screen().find("ESBN"));

    // PMREPLAY.INC has mouse controls but no directional messages. Verify the port's focus
    // path against the actual transport and camera buttons rather than a fabricated layout.
    const auto screens = ui::listScreens(root);
    const auto replay = std::ranges::find(screens, std::string_view("PMREPLAY"), &ui::ScreenRef::name);
    CHECK(replay != screens.end());
    auto menu = ui::Screen::load(res, *replay);
    CHECK(menu.name(menu.focus()) == "BUT5");
    ui::navigateReplay(menu, "FEJ_RIGHT");
    CHECK(menu.name(menu.focus()) == "BUT4");
    ui::navigateReplay(menu, "FEJ_UP");
    CHECK(menu.name(menu.focus()) == "LAR1");
    ui::navigateReplay(menu, "FEJ_RIGHT");
    CHECK(menu.name(menu.focus()) == "RAR1");
    ui::navigateReplay(menu, "FEJ_DOWN");
    CHECK(menu.name(menu.focus()) == "BUT5");

    fe.setFrameDriven(false);
    button(SDL_GAMEPAD_BUTTON_EAST, true);
    SDL_CloseJoystick(joy);
    CHECK(SDL_DetachVirtualJoystick(jid));
    frame(fe, in);
    CHECK(fe.currentName() == "MATCHSEL"); // unplug isn't a confirmation
    SDL_Quit();
    std::puts("test_frontend_gamepad: ok");
}
