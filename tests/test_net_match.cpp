// Multiplayer with the real simulation (needs F99_GAME_DIR):
// 1. Local multi-controller play: two virtual SDL gamepads through f99_input, Controller Select sides
//    (2v0 and 1v1), bindings as 0x466600 / Input_assignController 0x4554C0, per-tick pad words; the
//    same input sequence gives the same sim state hash, and the pads change the match.
// 2. Two in-process lockstep peers over UDP loopback run a match with identical hashes, equal to a
//    local run fed the same per-tick pad words (the network adds no semantics of its own).
#include "check.hpp"
#include "match_play.hpp"

#include "f99/gameplay/game.hpp"
#include "f99/input/input.hpp"
#include "f99/sim/world.hpp"
#include "f99/ui/frontend.hpp"

#include <SDL3/SDL.h>

#include <chrono>
#include <cstdio>
#include <thread>

using namespace f99;
using namespace f99::app;

namespace {

std::filesystem::path gGame;

void pump(input::Input& in) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) in.handle(e);
}

SDL_Joystick* attachPad(const char* name, std::uint16_t product) {
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1;
    d.button_mask = (1u << (SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1)) - 1;
    d.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    d.vendor_id = 0x1234, d.product_id = product;
    d.name = name;
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
    CHECK(id != 0);
    SDL_Joystick* j = SDL_OpenJoystick(id);
    CHECK(j);
    return j;
}

gameplay::MatchSetup setup() {
    gameplay::NetRecipe r;
    r.seed = 7, r.halfIndex = 0;
    r.ballPhysics = sim::BallPhysics::Original;
    gameplay::MatchSetup s = gameplay::netRecipeSetup(gameplay::Game::load(gGame), r);
    s.options.rules &= ~0x40; // Cinemas off: keeps the kick-off walk-out scene out of the scripted window
    return s;
}

// Scripted virtual buttons for pad k at tick t (SDL gamepad buttons; default bindings: south = pass,
// east = shoot, north = sprint, d-pad = direction).
void drive(SDL_Joystick* pad, int k, long t, bool on) {
    auto set = [&](SDL_GamepadButton b, bool down) { CHECK(SDL_SetJoystickVirtualButton(pad, b, on && down)); };
    if (k == 0) {
        set(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, t < 150);
        set(SDL_GAMEPAD_BUTTON_NORTH, t >= 30 && t < 120);
        set(SDL_GAMEPAD_BUTTON_SOUTH, t == 90 || t == 91);
    } else {
        set(SDL_GAMEPAD_BUTTON_DPAD_UP, t >= 20 && t < 200);
        set(SDL_GAMEPAD_BUTTON_DPAD_LEFT, t >= 100 && t < 140);
        set(SDL_GAMEPAD_BUTTON_EAST, t == 160 || t == 161);
    }
}

struct LocalRun {
    std::uint64_t hash = 0;
    std::vector<std::uint32_t> words; // every sampled pad word, in order
    std::array<int, 2> firstPlayer{-1, -1};
};

// Controller Select table with `sides[i]` (-1 home, 0 none, 1 away) for device i (0 keyboard, then pads; registry
// keys 0, 2.. as the mouse holds key 1).
std::vector<gameplay::ControllerRef> table(std::span<const std::int8_t> sides) {
    gameplay::ControllerTable t;
    for (std::size_t i = 0; i < sides.size(); ++i)
        if (sides[i]) t.place(0, i ? int(i) + 1 : 0, i ? 6 : 1, sides[i] > 0);
    return t.bindings();
}

LocalRun localMatch(input::Input& in, std::span<const std::int8_t> sides, std::span<SDL_Joystick* const> pads, bool withInput, long ticks) {
    const gameplay::MatchSetup s = setup();
    std::vector<std::uint32_t> ids;
    const auto humans = bindHumans(in, table(sides), ids);
    MatchPlay m(gGame, s, humans);
    LocalRun out;
    for (std::size_t c = 0; c < humans.size() && c < 2; ++c) out.firstPlayer[c] = m.world().controllers[c].player - 1;
    // The kick-off sequence holds on SeqTrigger_busy(0x14) (0x474A44) for ~170 ticks; script the input after it.
    constexpr long kLead = 200;
    for (long t = -kLead; t < ticks; ++t) {
        for (std::size_t k = 0; k < pads.size(); ++k) drive(pads[k], int(k), t, withInput && t >= 0);
        SDL_UpdateJoysticks();
        pump(in);
        for (std::size_t c = 0; c < ids.size(); ++c) {
            const std::uint32_t w = in.sample(ids[c]);
            out.words.push_back(w);
            m.setPad(int(c), w);
        }
        m.tick();
    }
    for (std::size_t k = 0; k < pads.size(); ++k) drive(pads[k], int(k), 0, false);
    SDL_UpdateJoysticks();
    pump(in);
    for (std::uint32_t id : ids) while (in.sample(id)) {} // drain the release transitions
    out.hash = sim::stateHash(m.world());
    return out;
}

void localMultiplayer() {
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x1234/0x0001,0x1234/0x0002"); // only the virtual pads
    CHECK(SDL_Init(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD));
    config::Settings settings;
    input::Input in(settings);
    SDL_Joystick* pads[2] = {attachPad("Pad A", 1), attachPad("Pad B", 2)};
    pump(in);
    CHECK(in.devices().size() == 3); // keyboard 1, pad A 2, pad B 3

    // 2v0: both pads on the home side, keyboard not playing (Controller Select: -1 home, 0 none, 1 away).
    const std::int8_t twoHome[3] = {0, -1, -1};
    const LocalRun a = localMatch(in, twoHome, pads, true, 240);
    const LocalRun b = localMatch(in, twoHome, pads, true, 240);
    const LocalRun idle = localMatch(in, twoHome, pads, false, 240);
    std::fprintf(stderr, "2v0: hash %016llx (repeat %016llx, idle %016llx), players %d %d\n", (unsigned long long)a.hash, (unsigned long long)b.hash,
                 (unsigned long long)idle.hash, a.firstPlayer[0], a.firstPlayer[1]);
    CHECK(a.words == b.words && a.hash == b.hash); // deterministic
    CHECK(a.hash != idle.hash);                    // the two controllers drive the match
    CHECK(a.firstPlayer[0] >= 0 && a.firstPlayer[1] >= 0 && a.firstPlayer[0] != a.firstPlayer[1]);
    CHECK(a.firstPlayer[0] < 11 && a.firstPlayer[1] < 11); // both on the home team (players 0..10)
    bool padA = false, padB = false; // words interleave controller 0 (pad A), 1 (pad B)
    for (std::size_t i = 0; i + 1 < a.words.size(); i += 2) padA = padA || (a.words[i] & input::kRight), padB = padB || (a.words[i + 1] & input::kUp);
    CHECK(padA && padB);

    // 1v1: pad A home, pad B away.
    const std::int8_t oneEach[3] = {0, -1, 1};
    const LocalRun c = localMatch(in, oneEach, pads, true, 240);
    const LocalRun d = localMatch(in, oneEach, pads, true, 240);
    std::fprintf(stderr, "1v1: hash %016llx, players %d %d\n", (unsigned long long)c.hash, c.firstPlayer[0], c.firstPlayer[1]);
    CHECK(c.hash == d.hash && c.hash != a.hash);
    CHECK(c.firstPlayer[0] >= 0 && c.firstPlayer[0] < 11 && c.firstPlayer[1] >= 11 && c.firstPlayer[1] < 22);
    for (SDL_Joystick* p : pads) SDL_CloseJoystick(p);
    SDL_Quit();
}

std::uint32_t scriptPad(int machine, std::uint32_t t) {
    if (machine == 0) return t < 100 ? 0x4 | (t >= 40 && t < 80 ? 0x100 : 0) : (t == 120 || t == 121 ? 0x40 : 0x1);
    return t < 150 ? 0x8 | (t == 60 || t == 61 ? 0x20 : 0) : 0x2;
}

std::uint64_t ms() {
    using namespace std::chrono;
    return std::uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void recipeValidation() {
    gameplay::NetRecipe r;
    r.ballPhysics = sim::BallPhysics::Jolt;
    r.surface = 2;
    r.tieBreak = 1;
    const auto bytes = gameplay::encodeNetRecipe(r);
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        auto bad = bytes;
        bad[i] ^= 1;
        CHECK(!gameplay::decodeNetRecipe(bad));
        CHECK(!gameplay::decodeNetRecipe(std::span(bytes).first(i)));
    }
    // Even a valid checksum must not admit unknown physics or invalid options.
    r.ballPhysics = static_cast<sim::BallPhysics>(2);
    CHECK(!gameplay::decodeNetRecipe(gameplay::encodeNetRecipe(r)));
    r.ballPhysics = sim::BallPhysics::Original;
    r.options.resize(1);
    CHECK(!gameplay::decodeNetRecipe(gameplay::encodeNetRecipe(r)));
    r.options.clear();
    r.surface = 5;
    CHECK(!gameplay::decodeNetRecipe(gameplay::encodeNetRecipe(r)));
    sim::World w;
    const auto original = sim::stateHash(w);
    w.opt.ballPhysics = sim::BallPhysics::Jolt;
    auto jolt = sim::stateHash(w);
    CHECK(jolt != original);
    w.ball.omegaRing[4].y = 1;
    CHECK(sim::stateHash(w) != jolt);
    w.ball.omegaRing[4].y = 0;
    ++w.pitch.goalHalfWidth;
    CHECK(sim::stateHash(w) != jolt);
}

void rejectedFrontendStart() {
    auto game = gameplay::Game::load(gGame);
    ui::Resources resources(gGame, ui::Language::English);
    ui::FrontEnd fe(resources, game);
    fe.netGame = std::make_unique<ui::FrontEnd::NetGame>();
    auto& link = *fe.netGame;
    link.transport = std::make_unique<net::UdpTransport>(0);
    net::UdpTransport hostTransport(0);
    const net::Addr address = *net::Addr::parse("127.0.0.1", hostTransport.port());
    net::SessionConfig cfg;
    net::Session host(hostTransport, cfg, {0}, nullptr, 9);
    link.session = std::make_unique<net::Session>(*link.transport, cfg, net::Sides{1}, &address, 10);
    const auto deadline = ms() + 2000;
    while (host.roster().size() < 2 && ms() < deadline) link.session->poll(ms()), host.poll(ms());
    CHECK(host.roster().size() == 2);
    auto recipe = gameplay::netStartRecipe(game);
    const auto initial = game.options[gameplay::opt::Difficulty];
    recipe.options[gameplay::opt::Difficulty] = 2;
    recipe.userTables[0] = 0; // valid envelope but damaged roster table
    host.start(gameplay::encodeNetRecipe(recipe));
    link.started = true;
    while (fe.netGame && ms() < deadline) host.poll(ms()), fe.tick(0);
    CHECK(!fe.netGame && !fe.net.gameRunning && !fe.takeMatchRequest());
    CHECK(game.options[gameplay::opt::Difficulty] == initial);
    host.poll(ms());
    CHECK(host.state() == net::State::Ended && host.endReason().find("physics") != std::string::npos);
}

void lockstepMatch(sim::BallPhysics physics) {
    constexpr std::uint32_t kTicks = 300;
    net::UdpTransport ht(0), ct(0);
    net::SessionConfig cfg;
    { // a joining machine with other game data is refused (Reject 3)
        net::UdpTransport xt(0);
        net::Session h2(ht, cfg, {0}, nullptr, 7);
        net::SessionConfig other = cfg;
        other.dataHash = 1;
        const net::Addr a = *net::Addr::parse("127.0.0.1", ht.port());
        net::Session c2(xt, other, {1}, &a, 8);
        for (int i = 0; i < 2000 && c2.state() == net::State::Joining; ++i) h2.poll(ms()), c2.poll(ms()), std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(c2.state() == net::State::Ended && c2.endReason() == "different game data" && h2.roster().size() == 1);
    }
    const bool lossy = physics == sim::BallPhysics::Jolt;
    net::LossyTransport hostLink(ht, 0.05, 0.10, 0.15, 71), clientLink(ct, 0.05, 0.10, 0.15, 72);
    net::Session host(lossy ? static_cast<net::Transport&>(hostLink) : ht, cfg, {0}, nullptr, 1);
    const net::Addr ha = *net::Addr::parse("127.0.0.1", ht.port());
    net::Session client(lossy ? static_cast<net::Transport&>(clientLink) : ct, cfg, {1}, &ha, 2);
    auto pumpUntil = [&](auto ready) {
        const auto end = ms() + 5000;
        while (!ready() && ms() < end) {
            host.poll(ms()), client.poll(ms());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(ready());
    };
    pumpUntil([&] { return host.roster().size() == 2; });
    gameplay::Game hostGame = gameplay::Game::load(gGame);
    hostGame.selection.sides[0].team = 5, hostGame.selection.sides[1].matchTeam = 7;
    hostGame.options[gameplay::opt::Difficulty] = 2, hostGame.options[gameplay::opt::MusicVolume] = 3;
    gameplay::NetRecipe r = gameplay::netStartRecipe(hostGame);
    r.seed = 11, r.halfIndex = 0;
    r.ballPhysics = physics;
    r.surface = 2, r.tieBreak = 1;
    const std::size_t tables = r.userTables.size();
    r.userTables.resize(tables + 3 * net::kCtlChunk, 0); // forces Ctl::Part pieces
    host.start(gameplay::encodeNetRecipe(r));
    pumpUntil([&] { return client.state() == net::State::Running; });
    auto recipe = gameplay::decodeNetRecipe(client.setup());
    CHECK(recipe && recipe->seed == 11 && recipe->userTables == r.userTables && recipe->picks == r.picks);
    { // 0x477D00 client side: selection block, the 0x477C20 option fields only, the user tables
        recipe->userTables.resize(tables);
        gameplay::Game cg = gameplay::Game::load(gGame);
        cg.options[gameplay::opt::MusicVolume] = 9;
        gameplay::applyNetStart(cg, *recipe);
        CHECK(cg.selection.sides[0].team == 5 && cg.selection.sides[1].matchTeam == 7);
        CHECK(cg.options[gameplay::opt::Difficulty] == 2 && cg.options[gameplay::opt::MusicVolume] == 9);
    }
    const auto controllers = rosterControllers(client.roster());
    const auto humans = netBindings(controllers);
    CHECK(humans.size() == 2 && humans[0].team == 0 && humans[1].team == 1);
    const gameplay::MatchSetup rs = gameplay::netRecipeSetup(gameplay::Game::load(gGame), *recipe);
    auto hostRecipe = gameplay::decodeNetRecipe(host.setup());
    CHECK(hostRecipe && hostRecipe->ballPhysics == physics && recipe->ballPhysics == physics);
    const auto hs = gameplay::netRecipeSetup(gameplay::Game::load(gGame), *hostRecipe);
    CHECK(hs.options.surfaceColumn == 2 && rs.options.tieBreak == 1);
    MatchPlay hm(gGame, hs, netBindings(rosterControllers(host.roster()))), cm(gGame, rs, humans);
    CHECK(hm.world().opt.ballPhysics == physics && cm.world().opt.ballPhysics == physics);
    CHECK(sim::stateHash(hm.world()) == sim::stateHash(cm.world()));
    host.enterBarrier(sim::stateHash(hm.world()));
    client.enterBarrier(sim::stateHash(cm.world()));
    pumpUntil([&] { return client.barrierPassed(); });
    CHECK(host.barrierPassed() && client.barrierPassed());
    const std::uint64_t end = ms() + 60000;
    while ((host.executed() < kTicks || client.executed() < kTicks) && ms() < end) {
        for (auto [s, m] : {std::pair{&host, &hm}, std::pair{&client, &cm}}) {
            net::Record rec(net::kRecordWords);
            rec[net::kPadWord] = scriptPad(s->machine(), s->submitted());
            netAdvance(*m, *s, controllers, s->submitted() < kTicks ? &rec : nullptr, ms());
        }
        CHECK(host.state() == net::State::Running && client.state() == net::State::Running); // no desync reported
    }
    CHECK(hm.ticks() == kTicks && cm.ticks() == kTicks);
    pumpUntil([&] { return host.settled() && client.settled(); });
    CHECK(!host.desync() && !client.desync());
    if (lossy) CHECK(hostLink.dropped && clientLink.duplicated && clientLink.reordered);
    const std::uint64_t h = sim::stateHash(hm.world());
    CHECK(h == sim::stateHash(cm.world()));
    // Local reference: the same pad words without the network.
    MatchPlay lm(gGame, rs, humans);
    for (std::uint32_t t = 0; t < kTicks; ++t) {
        lm.setPad(0, scriptPad(0, t));
        lm.setPad(1, scriptPad(1, t));
        lm.tick();
    }
    std::fprintf(stderr, "lockstep: %u ticks, hash %016llx (local %016llx), packets host %zu client %zu\n", kTicks, (unsigned long long)h,
                 (unsigned long long)sim::stateHash(lm.world()), host.packetsSent, client.packetsSent);
    CHECK(sim::stateHash(lm.world()) == h);
}

} // namespace

int main() {
    gGame = gameDirOrSkip();
    localMultiplayer();
    recipeValidation();
    rejectedFrontendStart();
    lockstepMatch(sim::BallPhysics::Original);
    lockstepMatch(sim::BallPhysics::Jolt);
    std::puts("test_net_match: ok");
    return 0;
}
