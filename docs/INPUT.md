# Input (`input/`, library `f99_input`)

`f99::input::Input` turns SDL3 keyboard, mouse and gamepad events into the 32-bit pad word that
FIFA99.EXE's device readers assemble, and writes it to the simulation's
`f99::sim::ControllerState::padBits` (contract agreed with the simulation: the input layer fills
`padBits` and `devType`; edges, hold counters, direction vectors and gestures are computed by the
sim's `Input_processController` 0x4668AC / `Input_buttonGesture` 0x4E1690). No SDL type reaches the
simulation; `f99_input` uses only the header-only `ControllerState` definition.

## Pad word (exe layout)

| Bits | Source in the exe | Default keyboard | Default gamepad |
|---|---|---|---|
| 0x1 up, 0x2 down, 0x8 left, 0x4 right | key table 0x57E188 (scancodes 0x48/0x50/0x4B/0x4D) | arrows | d-pad, left stick |
| 0x10 lob | table 0x57E130 (`A` -> 1, shifted << 4 by 0x42E32E) | A | X (west) |
| 0x20 pass | `S` -> 2 | S | A (south) |
| 0x40 shoot | `D` -> 4 | D | B (east) |
| 0x80 evade (L1) | `Q` -> 8 | Q | left shoulder |
| 0x100 sprint | `W` -> 0x10 | W | Y (north) |
| 0x200 through pass (R1) | `E` -> 0x20 | E | right shoulder |
| 0x400 skill 1 (L2) | `LCtrl`/`LShift` -> 0x40 | Ctrl | left trigger |
| 0x800 skill 2 (R2) | `LAlt`/`Ins` -> 0x80 | Alt | right trigger |
| 0x1000 IGM (Space; the sim moves it to 0x20000) | `Space` -> 0x100 | Space | back |
| 0x2000 pause | pad word layout (`Input_readPadBits` 0x4664F8) | Escape | start |
| 0x4000 / 0x8000 (orientation 0..3) | pad record byte +2 (`Input_readPadBits` 0x4664F8), see below | added by the match loop | added by the match loop |
| 0x40000 / 0x80000 / 0x100000 / 0x200000 | tactics keys table 0x57E1A8 (record +4, read only in match mode 2): Z X C V | Z wing back, X through run, C offside, V press | — |
| 0x400000 / 0x800000 | same table: F, R; on the ball `Input_selectContext` 0x4E0E24 runs action 0x2A (1-2 pass back, 0x4E2684) / 0x2B (1-2 off-ball run, 0x4E2488); for the 1-2 runner (context 9) either key cancels it (0x2C) | F pass back, R off-ball run | — (pad: L2+R2 with L1/R1, context 3) |

The action -> key/button assignment comes from `f99::config` (`[controls.keyboard]`,
`[controls.gamepad]`, `[controls.gamepad.<GUID>]`); any number of inputs may be bound to one
action, the bit is set while any of them is active. Every device reports in the keyboard layout.
`devType` (controller +0xC) is 1 for the keyboard, as in the exe's controller table, and 0 for
gamepads: rows 0 and 1 of the button masks 0x58BAE8 and contexts 0x58C648 are identical, and
0x4E0E24 reads the keyboard-only keys Z X C V F R only for device type 1; a gamepad's own row (6)
would swap the 0x80 / 0x100 gesture buttons its bindings already place.

## D-pad orientation (screen-relative directions)

The sim turns the d-pad into a world direction through the remap table 0x580D8E indexed by the
orientation in pad bits 14-15 (`Input_processController` 0x4668AC). The exe fills it when the
match frame is built (0x460CC0, match mode only): callback 0x6605F0 = 0x42E660 reads the camera
[0x5A3E4C] and 0x45A448 returns, from its active mode (cam+8) and yaw (cam+0x94, 65536/turn):
modes 0, 1, 0x18 (tele, sideline, throw-in) -> 1; mode 6 (ball) -> 2 for yaw in (0x4000, 0xC000],
else 0; modes 4, 5 -> 0; any other mode by yaw quadrant: <= 0x2000 0, <= 0x6000 1, <= 0xA000 2,
<= 0xE000 3, else 0. With that remap up is the camera's forward direction and right the screen's
right, whatever the half or the human's team (no attacking-side or half-time flip exists). The
port computes it with `presentation::padOrientation` and `MatchPlay::padOrientation()` ORs it into
every locally sampled pad (also into the network record, like the exe's per-machine byte);
scripted pad words are passed through unchanged.

## Joystick / analog stick

PC FIFA 99 has no analog movement: the analog reader slot 0x580D64 holds a stub (0x466F48,
`Input_setAnalogReader` is called with 0) and `ControllerState::analogDevice` stays 0. Joysticks are
digitised by `Input_readJoystick` 0x42E4B4 from `joyGetPosEx` positions 0..0xFFFF:
`Y < 0x4000` up, `Y > 0xC000` down, `X < 0x4000` left, `X > 0xC000` right (strict compares), i.e.
an 8-way d-pad with a dead zone of half the travel. SDL axis values are mapped as
`p = value + 0x8000` with the same thresholds (`leftx-` active for `value < -0x4000`,
`leftx+` for `value > 0x4000`). Triggers (absent on 1998 pads) count as pressed above half travel
(`> 0x4000`). Joystick buttons were `dwButtons << 4`; on SDL gamepads the configured bindings
replace that fixed order.

## Timing: taps, double taps, holds

The sim samples the pad once per simulation step; the gesture machine 0x4E1690 counts frames per
button (`GestureButton::frames += dt`) and compares them with 12 frames (0.2 s at 60 Hz;
compares at 0x4E17FF / 0x4E1878 / 0x4E18F5): a press held for 12 frames becomes a hold, a re-press
within 12 frames continues a tap sequence (double tap -> skill moves, volleys). The exe read the
key-state array 0x57F608 at sampling time, so a tap shorter than one step could be lost.
`Input::sample()` instead queues every level change per bit and reports at most one transition per
bit per call: a tap shorter than a tick is reported for exactly one tick, and two taps inside one
tick become press/release/press/release on consecutive ticks (2-frame gaps at 30 Hz ticks, well
inside the 12-frame window). Holds are reported every tick while held. Queues of devices that are
never sampled are capped at 8 transitions.

## Menus and pause

- The d-pad and left stick move menu focus. Shoot (East by default) sends the original `FEJ_BUTC`
  confirm, Lob (West) sends `FEJ_BUTA` used by pause screens, and Through Pass (right shoulder)
  sends `FEJ_BUTZ` for the icon bar. As a port shortcut Pass (South) confirms unless the focused
  control already uses `FEJ_BUTB`; Back acts like Esc unless the layout uses `FEJ_SELECT`.
- In Controller Select, choose a side with Left/Right and start with **Start** on an assigned host
  pad. Both gestures act on release, not on press (`Input_latchSide` 0x480AD4,
  `Input_latchButton` 0x480A40, slot-processing branch 0x465EDA of `ControllerSelect_handleScreen` 0x465E48). Unplugging cancels
  the gesture. In a match, Start on any assigned pad pauses; Start again backs out. In network
  play this uses the same synchronized pause request as Esc and the menu follows its input owner.
- Changes in Pause → Controllers take effect when leaving the screen, without restarting the
  match. `Pause_handleControls` (0x42B928, purge call at 0x42BA6B) invokes
  `Input_rebuildControllerMap` (0x466600): unbind all 20 controllers, then use
  `Input_assignController` (0x4554C0) in machine and slot order for every selected device.
  The names describe the recovered behavior, not original source symbols.
- In Instant Replay, move between the transport controls with Left/Right and switch between
  transport and camera controls with Up/Down. Use South, East or West to activate a button and
  Start or Back to exit. This directional navigation is a port addition: the original PC
  `PMREPLAY.INC` has no directional focus links.
- Taps made in menus are discarded at kick-off and resume. Release a held menu control before
  pressing it in play. Controls held continuously from play through pause resume with the match;
  releases and unplug events during pause still take effect.

## Devices, hot-plug, controller select

- Device 1 is the keyboard. A gamepad gets the next id when `SDL_EVENT_GAMEPAD_ADDED` arrives;
  unplugging (`SDL_EVENT_GAMEPAD_REMOVED`) releases everything it held (the release reaches the
  sim) and marks it disconnected; re-plugging a pad with the same GUID reuses its id, bindings and
  side.
- `assign(id, Side::Home | Side::Away | Side::None)` is the original Controller Select screen choice;
  `humans()` lists connected devices with a side (the match's human controllers, several per side
  allowed). `fill(id, controllerState)` sets `padBits`/`devType` for the controller that device
  drives.
- The mouse is tracked for the front end (`mouse()`: window coordinates and left/right buttons,
  cf. `Input_readMouse` 0x42E3E4, which packed the cursor clamped to 0x26E x 0x1D0 into its
  record); it does not drive players, as in the original.

Not reproduced: the exe's per-device registry type detection (`Input_registerDevices` 0x42E170,
names from table 0x57DFAC, button counts 0x57E004) only selected `devType`, which the bindings make
unnecessary.

## Tests

`tests/test_input.cpp` (registered in `tests/inputaudio.cmake`): keyboard words through
`SDL_PushEvent`, tap/double-tap/hold latching, an `SDL_AttachVirtualJoystick` gamepad (buttons,
stick thresholds at exactly 0x4000/0x4001, trigger), controller select, `ControllerState` output,
unplug while held, same-id reconnect, kick-off handoff and second-player pause edges.
`tests/test_frontend_gamepad.cpp` exercises navigation, Quick Match, side selection and Start with a
virtual pad on the game data, plus session input ownership and replay focus. Both run headless
(`SDL_VIDEO_DRIVER=dummy`).
`tests/test_matchplay.cpp` (game data) drives a human with pad words end to end: `screenDirections`
checks every arrow under each orientation against the camera's forward/right, that the Tele
camera's real yaw gives the hard-wired orientation 1, and that holding up moves the controlled
player into the screen in both halves for a home and an away human; `oneTwoKeys` checks R / F on
the ball (control passes to the 1-2 runner / team +0x1B8 = the passer).
