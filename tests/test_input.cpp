// f99_input with synthetic SDL events: keyboard pad words (exe tables 0x57E188/0x57E130/0x57E1A8),
// per-tick latching of short taps and double taps, virtual gamepad mapping incl. stick thresholds
// (0x42E4B4), hot-plug with stable ids, controller select and ControllerState output.
#include "check.hpp"
#include "f99/input/input.hpp"
#include <SDL3/SDL.h>

using namespace f99::input;

static void pump(Input& in) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) in.handle(e);
}

static void key(Input& in, SDL_Scancode sc, bool down) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.scancode = sc;
    e.key.down = down;
    CHECK(SDL_PushEvent(&e));
    pump(in);
}

static SDL_JoystickID attachPad() {
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1;
    d.button_mask = (1u << (SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1)) - 1; // virtual index == SDL button
    d.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    d.vendor_id = 0x1234, d.product_id = 0x5678;
    d.name = "Test Pad";
    SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    CHECK(id != 0);
    return id;
}

int main() {
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1234/0x5678"); // only the virtual pad, no real one
    CHECK(SDL_Init(SDL_INIT_EVENTS)); // like the game (video only): Input itself must start gamepad support
    f99::config::Settings settings;
    Input in(settings);
    CHECK(in.devices().size() == 1 && in.devices()[0].id == 1);
    const std::uint32_t kb = 1;

    // Keyboard: S pass 0x20, Up 1, W sprint 0x100, Space 0x1000, Esc pause 0x2000, Z/C tactics, F/R 1-2 keys.
    key(in, SDL_SCANCODE_S, true);
    key(in, SDL_SCANCODE_UP, true);
    CHECK(in.sample(kb) == (0x20 | kUp));
    key(in, SDL_SCANCODE_S, false);
    CHECK(in.sample(kb) == kUp);
    key(in, SDL_SCANCODE_UP, false);
    key(in, SDL_SCANCODE_W, true);
    key(in, SDL_SCANCODE_SPACE, true);
    key(in, SDL_SCANCODE_ESCAPE, true);
    key(in, SDL_SCANCODE_Z, true);
    key(in, SDL_SCANCODE_C, true);
    key(in, SDL_SCANCODE_F, true);
    key(in, SDL_SCANCODE_R, true);
    CHECK(in.sample(kb) == (0x100 | 0x1000 | 0x2000 | 0x40000 | 0x100000 | 0x400000 | 0x800000));
    f99::sim::ControllerState kcs{};
    in.fill(kb, kcs); // the keyboard is exe device type 1 (0x4E0E24 gates Z X C V F R on it)
    CHECK(kcs.devType == 1);
    for (auto sc : {SDL_SCANCODE_W, SDL_SCANCODE_SPACE, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_Z, SDL_SCANCODE_C, SDL_SCANCODE_F, SDL_SCANCODE_R}) key(in, sc, false);
    CHECK(in.sample(kb) == 0);
    // Both Ctrl keys map to Skill1 0x400; releasing one keeps it held.
    key(in, SDL_SCANCODE_LCTRL, true);
    key(in, SDL_SCANCODE_RCTRL, true);
    key(in, SDL_SCANCODE_LCTRL, false);
    CHECK(in.sample(kb) == 0x400);
    key(in, SDL_SCANCODE_RCTRL, false);
    CHECK(in.sample(kb) == 0);

    // A tap shorter than a tick is reported for exactly one tick.
    key(in, SDL_SCANCODE_D, true);
    key(in, SDL_SCANCODE_D, false);
    CHECK(in.sample(kb) == 0x40);
    CHECK(in.sample(kb) == 0);
    // A double tap inside one tick keeps both presses separated by a released tick, so the sim's
    // gesture machine (0x4E1690) sees press, release, press, release in order.
    key(in, SDL_SCANCODE_D, true);
    key(in, SDL_SCANCODE_D, false);
    key(in, SDL_SCANCODE_D, true);
    key(in, SDL_SCANCODE_D, false);
    std::uint32_t seq[5];
    for (auto& s : seq) s = in.sample(kb) & 0x40;
    CHECK(seq[0] == 0x40 && seq[1] == 0 && seq[2] == 0x40 && seq[3] == 0 && seq[4] == 0);
    // A held key spanning ticks stays pressed every tick (hold frames are counted by the sim).
    key(in, SDL_SCANCODE_D, true);
    for (int i = 0; i < 20; ++i) CHECK(in.sample(kb) == 0x40);
    key(in, SDL_SCANCODE_D, false);
    CHECK(in.sample(kb) == 0);

    // Menus use keyboard events directly. Neither a queued Esc tap nor a still-held confirm
    // may turn into a pause or shot at kick-off.
    key(in, SDL_SCANCODE_ESCAPE, true);
    key(in, SDL_SCANCODE_ESCAPE, false);
    key(in, SDL_SCANCODE_D, true);
    in.handoff(Focus::Match);
    CHECK(in.sample(kb) == 0 && in.sample(kb) == 0);
    key(in, SDL_SCANCODE_D, false);
    key(in, SDL_SCANCODE_D, true);
    CHECK(in.sample(kb) == 0x40);
    key(in, SDL_SCANCODE_D, false);
    CHECK(in.sample(kb) == 0);

    // Hot-plug a virtual gamepad.
    SDL_JoystickID jid = attachPad();
    pump(in);
    CHECK(in.devices().size() == 2);
    const Device& pad = in.devices()[1];
    std::uint32_t padId = pad.id;
    CHECK(padId == 2 && pad.connected && pad.kind == f99::config::DeviceKind::Gamepad);
    SDL_Joystick* joy = SDL_OpenJoystick(jid);
    CHECK(joy);
    auto button = [&](SDL_GamepadButton b, bool down) {
        CHECK(SDL_SetJoystickVirtualButton(joy, b, down));
        SDL_UpdateJoysticks();
        pump(in);
    };
    auto axis = [&](SDL_GamepadAxis a, Sint16 v) {
        CHECK(SDL_SetJoystickVirtualAxis(joy, a, v));
        SDL_UpdateJoysticks();
        pump(in);
    };
    button(SDL_GAMEPAD_BUTTON_SOUTH, true);   // "a" -> pass
    button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, true); // evade 0x80
    CHECK(in.sample(padId) == (0x20 | 0x80));
    button(SDL_GAMEPAD_BUTTON_SOUTH, false);
    button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, false);
    CHECK(in.sample(padId) == 0);
    // Stick digitisation: |v| must exceed 0x4000 (p < 0x4000 / p > 0xC000 with p = v + 0x8000).
    axis(SDL_GAMEPAD_AXIS_LEFTX, -0x4000);
    CHECK(in.sample(padId) == 0);
    axis(SDL_GAMEPAD_AXIS_LEFTX, -0x4001);
    CHECK(in.sample(padId) == kLeft);
    axis(SDL_GAMEPAD_AXIS_LEFTX, 0x4001);
    axis(SDL_GAMEPAD_AXIS_LEFTY, -0x7000);
    in.sample(padId); // consumes the queued left release
    CHECK(in.sample(padId) == (kRight | kUp));
    axis(SDL_GAMEPAD_AXIS_LEFTX, 0);
    axis(SDL_GAMEPAD_AXIS_LEFTY, 0);
    axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0x7FFF); // skill 1
    in.sample(padId);
    CHECK(in.sample(padId) == 0x400);
    axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 0);
    CHECK(in.sample(padId) == 0);

    // Controller select and ControllerState output.
    in.assign(kb, Side::Home);
    in.assign(padId, Side::Away);
    CHECK(in.humans().size() == 2 && in.humans()[1]->id == padId);
    button(SDL_GAMEPAD_BUTTON_NORTH, true); // "y" -> sprint
    f99::sim::ControllerState cs{};
    in.fill(padId, cs);
    CHECK(cs.padBits == 0x100 && cs.devType == 0);

    // The second human pauses; Start fires once, and holding it doesn't close the new menu.
    std::uint32_t pressed = 0;
    key(in, SDL_SCANCODE_W, true);
    key(in, SDL_SCANCODE_LEFT, true);
    button(SDL_GAMEPAD_BUTTON_START, true);
    CHECK(in.sample(kb, &pressed) == (0x100 | kLeft) && !(pressed & kPause));
    CHECK(in.sample(padId, &pressed) == (0x100 | kPause) && pressed == kPause);
    CHECK(in.sample(padId, &pressed) == (0x100 | kPause) && !pressed);
    in.handoff(Focus::Pause);
    CHECK(in.sampleGamepads().front() == 0);
    key(in, SDL_SCANCODE_W, false);
    key(in, SDL_SCANCODE_S, true);
    key(in, SDL_SCANCODE_S, false);
    button(SDL_GAMEPAD_BUTTON_START, false);
    in.handoff(Focus::Match);
    CHECK(in.sample(kb) == kLeft && in.sample(kb) == kLeft); // uninterrupted hold, no sprint or menu tap
    CHECK(in.sample(padId) == 0x100);
    key(in, SDL_SCANCODE_LEFT, false);
    in.handoff(Focus::Pause);
    button(SDL_GAMEPAD_BUTTON_START, true); // unplug before this menu press can be sampled
    // Unplug while held: the release still reaches the sim, the device drops out of the humans.
    SDL_CloseJoystick(joy);
    CHECK(SDL_DetachVirtualJoystick(jid));
    pump(in);
    CHECK(!in.devices()[1].connected);
    CHECK(!in.sampleGamepads().front().has_value());
    CHECK(in.sample(padId) == 0);
    in.handoff(Focus::Match);
    CHECK(in.sample(padId) == 0);
    CHECK(in.humans().size() == 1);
    // Re-plug: same id and side.
    jid = attachPad();
    pump(in);
    CHECK(in.devices().size() == 2 && in.devices()[1].connected && in.devices()[1].id == padId);
    CHECK(in.devices()[1].side == Side::Away && in.humans().size() == 2);
    joy = SDL_OpenJoystick(jid);
    button(SDL_GAMEPAD_BUTTON_EAST, true); // "b" -> shoot
    CHECK(in.sample(padId) == 0x40);
    SDL_CloseJoystick(joy);
    CHECK(SDL_DetachVirtualJoystick(jid));
    pump(in);
    CHECK(in.sample(padId) == 0 && in.humans().size() == 1);

    // Mouse state.
    SDL_Event m{};
    m.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    m.button.button = SDL_BUTTON_LEFT;
    m.button.down = true;
    in.handle(m);
    m.type = SDL_EVENT_MOUSE_MOTION;
    m.motion.x = 100, m.motion.y = 50;
    in.handle(m);
    CHECK(in.mouse().buttons == 1 && in.mouse().x == 100 && in.mouse().y == 50);

    SDL_Quit();
    std::puts("test_input: ok");
    return 0;
}
