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
| 0x40000 / 0x80000 / 0x100000 / 0x200000 | tactics keys table 0x57E1A8 (record +4, read only in match mode 2): Z X C V (F 0x400000, R 0x800000 have no action in the settings) | Z wing back, X through run, C offside, V press | — |

The action -> key/button assignment comes from `f99::config` (`[controls.keyboard]`,
`[controls.gamepad]`, `[controls.gamepad.<GUID>]`); any number of inputs may be bound to one
action, the bit is set while any of them is active. Every device reports in the keyboard layout and
`devType` is 0, so the sim uses button-mask row 0 of table 0x58BAE8 for all of them.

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
unplug while held and re-plug with the same id and side. Runs headless (`SDL_VIDEO_DRIVER=dummy`).
