// SPDX-License-Identifier: GPL-3.0-or-later
#include "self_test.hpp"
#include "match_play.hpp"

#include "f99/gameplay/game.hpp"
#include "f99/input/input.hpp"
#include "f99/sim/world.hpp"

#include <chrono>
#include <format>
#include <stdexcept>
#include <thread>

namespace f99::app {
namespace {

constexpr std::uint32_t kTicks = 180;

std::uint32_t scriptedPad(int machine, std::uint32_t tick) {
    if (machine == 0) {
        if (tick < 100) return input::kRight | (tick >= 40 && tick < 80 ? input::actionBit(config::Action::Sprint) : 0);
        return tick == 120 || tick == 121 ? input::actionBit(config::Action::Shoot) : input::kUp;
    }
    if (tick < 150) return input::kLeft | (tick == 60 || tick == 61 ? input::actionBit(config::Action::Pass) : 0);
    return input::kDown;
}

std::uint64_t loopbackMatch(const std::filesystem::path& root, const net::SessionConfig& config, sim::BallPhysics physics) {
    net::UdpTransport hostSocket, clientSocket;
    const auto address = net::Addr::parse("127.0.0.1", hostSocket.port());
    if (!address) throw std::runtime_error("Cannot resolve UDP loopback address");
    net::Session host(hostSocket, config, {0}, nullptr, 1);
    net::Session client(clientSocket, config, {1}, &*address, 2);

    const auto deadline = net::nowMs() + 10'000;
    auto checkProgress = [&](const char* stage) {
        for (auto* peer : {&host, &client}) {
            if (peer->state() == net::State::Ended || peer->state() == net::State::Desynced)
                throw std::runtime_error(std::format("{}: {}", stage, peer->endReason()));
        }
        if (net::nowMs() >= deadline)
            throw std::runtime_error(std::format("{} timed out (host tick {}, client tick {})", stage, host.executed(), client.executed()));
    };
    auto waitFor = [&](const char* stage, auto ready) {
        while (!ready()) {
            client.poll(net::nowMs());
            host.poll(net::nowMs());
            checkProgress(stage);
            if (!ready()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    waitFor("Join", [&] { return host.roster().size() == 2; });
    gameplay::NetRecipe recipe;
    recipe.seed = 11;
    recipe.ballPhysics = physics;
    auto options = gameplay::OptionsBlock::defaults();
    options[gameplay::opt::Cinemas] = 0; // Spend the scripted window on the pitch, not the walk-out.
    recipe.options.assign(options.raw.begin(), options.raw.end());
    host.start(gameplay::encodeNetRecipe(recipe));
    waitFor("Start", [&] { return client.state() == net::State::Running; });

    auto reconstruct = [&](const net::Session& peer) {
        std::string reason;
        const auto decoded = gameplay::decodeNetRecipe(peer.setup(), &reason);
        if (!decoded) throw std::runtime_error(reason);
        if (decoded->ballPhysics != physics || decoded->seed != recipe.seed) throw std::runtime_error("Host physics or seed changed");
        auto setup = gameplay::netRecipeSetup(gameplay::Game::load(root), *decoded);
        setup.controllers = rosterControllers(peer.roster());
        if (setup.controllers.size() != 2 || setup.controllers[0].side != 0 || setup.controllers[1].side != 1)
            throw std::runtime_error("Expected one controller per side");
        return setup;
    };
    const auto hostSetup = reconstruct(host), clientSetup = reconstruct(client);
    audio::match::SessionStatics hostAudio, clientAudio, localAudio;
    MatchPlay home(root, hostSetup, netBindings(hostSetup.controllers));
    MatchPlay away(root, clientSetup, netBindings(clientSetup.controllers));
    home.setAudioSession(hostAudio);
    away.setAudioSession(clientAudio);
    if (home.world().opt.ballPhysics != physics || away.world().opt.ballPhysics != physics)
        throw std::runtime_error("Loaded match did not use negotiated physics");
    host.enterBarrier(sim::stateHash(home.world()));
    client.enterBarrier(sim::stateHash(away.world()));
    waitFor("Kickoff", [&] { return host.barrierPassed() && client.barrierPassed(); });

    net::Record record(net::kRecordWords);
    auto advance = [&](net::Session& peer, MatchPlay& match, const gameplay::MatchSetup& setup) {
        record[net::kPadWord] = scriptedPad(peer.machine(), peer.submitted());
        return netAdvance(match, peer, setup.controllers, peer.submitted() < kTicks ? &record : nullptr, net::nowMs());
    };
    while (host.executed() < kTicks || client.executed() < kTicks) {
        const int hostFrames = advance(host, home, hostSetup);
        const int clientFrames = advance(client, away, clientSetup);
        checkProgress("Lockstep");
        if (!hostFrames && !clientFrames) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    // Wait for the final ordered tick hashes to reach the host before judging the match.
    waitFor("Hash acknowledgements", [&] { return host.settled() && client.settled(); });
    if (home.ticks() != kTicks || away.ticks() != kTicks) throw std::runtime_error("A peer skipped simulation ticks");

    // Equal peers alone would not catch both sides losing the same pad words.
    MatchPlay local(root, hostSetup, netBindings(hostSetup.controllers));
    local.setAudioSession(localAudio);
    for (std::uint32_t tick = 0; tick < kTicks; ++tick) {
        local.setPad(0, scriptedPad(0, tick));
        local.setPad(1, scriptedPad(1, tick));
        local.tick();
    }
    const auto hostHash = sim::stateHash(home.world()), clientHash = sim::stateHash(away.world()), localHash = sim::stateHash(local.world());
    if (hostHash != clientHash || localHash != hostHash)
        throw std::runtime_error(std::format("Hash mismatch: host {:016x}, client {:016x}, local {:016x}", hostHash, clientHash, localHash));
    return hostHash;
}

} // namespace

void testNet(SelfTest& test) {
    const char* stage = "Game data";
    try {
        net::SessionConfig config;
        config.dataHash = gameplay::dataIdentity(test.root);
        config.simVersion = gameplay::kNetSimulationVersion;
        stage = "Original";
        const auto original = loopbackMatch(test.root, config, sim::BallPhysics::Original);
        stage = "Jolt";
        const auto jolt = loopbackMatch(test.root, config, sim::BallPhysics::Jolt);
        if (original == jolt) throw std::runtime_error(std::format("Both physics profiles gave the same state hash {:016x}", jolt));
        test.check("multiplayer", true,
                   std::format("UDP peers and local input matched at {} ticks: Original {:016x}, Jolt {:016x}", kTicks, original, jolt));
    } catch (const std::exception& e) {
        test.check("multiplayer", false, std::format("{}: {}", stage, e.what()));
    }
}

} // namespace f99::app
