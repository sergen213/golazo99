// Windowed front-end gamepad path with a virtual SDL gamepad: f99_input samples the pad, the app hands the pad
// words to the front end (setGamepadPads, devices after the keyboard = keys 2.., type 6) and Controller Select
// (FCONTROL, 0x480D24 slot words, SM_CONTROLLER_SELECT 0x465EDA) moves the pad to a side; the kick-off request
// binds it (key 2 = the first gamepad, input::Input::devices()[1]).
#include "check.hpp"
#include "f99/gameplay/team_select.hpp"
#include "f99/input/input.hpp"
#include "f99/ui/frontend.hpp"

#include <SDL3/SDL.h>

using namespace f99;

namespace {

void pump(input::Input& in) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) in.handle(e);
}

// One app frame (app/frontend.cpp): the gamepads' pad words, then the front-end tick.
void frame(ui::FrontEnd& fe, input::Input& in) {
    pump(in);
    std::vector<std::uint32_t> pads;
    for (std::size_t i = 1; i < in.devices().size(); ++i) pads.push_back(in.devices()[i].connected ? in.sample(in.devices()[i].id) : 0);
    fe.setGamepadPads(std::move(pads));
    fe.tick(20);
}

void click(ui::FrontEnd& fe, std::string_view obj) {
    const int o = fe.screen().find(obj);
    CHECK(o >= 0);
    auto b = fe.screen().bounds(o);
    fe.pointerMove(b.x + b.w / 2, b.y + b.h / 2);
    fe.pointerDown(b.x + b.w / 2, b.y + b.h / 2);
    fe.tick(20);
    fe.pointerUp(b.x + b.w / 2, b.y + b.h / 2);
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
    // QKBN (0x4EC313): default teams, one-off competition, FCONTROL
    game.mode = gameplay::GameMode(2);
    auto teams = gameplay::defaultFriendlyTeams(0);
    for (int side = 0; side < 2; ++side)
        game.selection.sides[std::size_t(side)].league = int(gameplay::leagueIndex(game.data, teams[0])),
        game.selection.sides[std::size_t(side)].team = int(game.data.teamIndex(teams[1 + std::size_t(side)]));
    gameplay::startOneOffMatch(game);
    fe.gotoScreen("FCONTROL");
    frame(fe, in);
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

    click(fe, "IC03"); // -> FLOAD -> kick-off request
    auto m = fe.takeMatchRequest();
    CHECK(m.has_value());
    bool bound = false;
    for (const auto& c : m->controllers) bound = bound || (c.machine == 0 && c.side == 1 && c.key == 2 && c.devType == 6);
    CHECK(bound);

    SDL_CloseJoystick(joy);
    SDL_DetachVirtualJoystick(jid);
    SDL_Quit();
    std::puts("test_frontend_gamepad: ok");
}
