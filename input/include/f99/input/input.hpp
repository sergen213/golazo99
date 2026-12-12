#pragma once
// SDL3 keyboard/mouse/gamepad input producing the pad word FIFA99.EXE's device readers assemble
// (Input_readKeyboard 0x42E2D0, Input_readJoystick 0x42E4B4, consumed via Input_readPadBits
// 0x4664F8) for the simulation's ControllerState. See docs/INPUT.md.
//
// One Input per process. Feed every SDL event to handle(); call sample() once per sim tick per
// human controller. Gesture timing (taps, double taps, holds) is the simulation's job
// (Input_buttonGesture 0x4E1690); this layer guarantees every physical transition reaches it as
// at least one tick of the new level, in order.
#include "f99/config/settings.hpp"
#include "f99/sim/player.hpp"
#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

union SDL_Event;
struct SDL_Gamepad;

namespace f99::input {

// Pad-word bits (exe layout; Space 0x1000 is moved to 0x20000 inside the sim).
inline constexpr std::uint32_t kUp = 1, kDown = 2, kRight = 4, kLeft = 8;
inline constexpr std::uint32_t kPause = 0x2000;
enum class Focus { FrontEnd, Match, Pause, ReplayMenu };
std::uint32_t actionBit(config::Action a); // 0 for actions without a pad bit

// Controller Select (the original's per-device side choice).
enum class Side : std::int8_t { None = -1, Home = 0, Away = 1 };

struct Device {
    std::uint32_t id = 0;            // stable: 1 = keyboard; gamepads keep theirs across re-plugs (same GUID)
    config::DeviceKind kind = config::DeviceKind::Keyboard;
    std::string name, guid;
    std::uint32_t instance = 0;      // SDL_JoystickID while connected
    bool connected = true;
    Side side = Side::None;
};

struct Mouse {
    int x = 0, y = 0;                // window coordinates
    std::uint8_t buttons = 0;        // bit 0 left, bit 1 right (record +6 bits 21..22 in 0x42E3E4)
};

class Input {
public:
    explicit Input(const config::Settings& settings);
    ~Input();
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;

    // Keyboard keys, mouse, gamepad add/remove/buttons/axes. Returns true if consumed.
    bool handle(const SDL_Event& e);

    [[nodiscard]] const std::vector<Device>& devices() const { return devices_; }
    void assign(std::uint32_t deviceId, Side side);
    // Connected devices with a side, in device order: the match's human controllers.
    [[nodiscard]] std::vector<const Device*> humans() const;

    // Do not carry taps across screens. Only uninterrupted gameplay holds survive a pause.
    void handoff(Focus focus);
    // One transition per bit per tick; pressed reports this device's rising edges.
    std::uint32_t sample(std::uint32_t deviceId, std::uint32_t* pressed = nullptr);
    // Menu levels in stable device order, null for an unplugged slot. Valid until the next sampleGamepads.
    const std::vector<std::optional<std::uint32_t>>& sampleGamepads();
    // sample() into ControllerState::padBits; devType 0 (every device reports the keyboard layout,
    // which the button-mask table 0x58BAE8 row 0 expects).
    void fill(std::uint32_t deviceId, sim::ControllerState& c);

    [[nodiscard]] const Mouse& mouse() const { return mouse_; }

private:
    struct State {
        std::uint32_t phys = 0, reported = 0;
        std::uint32_t blocked = 0, resume = 0;
        std::array<std::deque<bool>, 32> queue;
        std::vector<std::string> active; // currently active input names
        config::DeviceBindings bindings;
        SDL_Gamepad* pad = nullptr;
    };
    Device* find(std::uint32_t id);
    State& state(const Device& d) { return states_[d.id]; }
    void setInput(Device& d, const std::string& name, bool on);
    void recompute(Device& d);

    const config::Settings& settings_;
    std::vector<Device> devices_;
    std::vector<State> states_;     // indexed by device id
    std::vector<std::optional<std::uint32_t>> gamepads_;
    std::uint32_t nextId_ = 2;
    Mouse mouse_;
    bool padSystem_ = false; // SDL_INIT_GAMEPAD reference held by this object
};

} // namespace f99::input
