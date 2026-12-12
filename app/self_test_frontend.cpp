// SPDX-License-Identifier: GPL-3.0-or-later
#include "self_test.hpp"
#include "match_play.hpp"
#include "f99/gameplay/save.hpp"
#include "f99/ui/frontend.hpp"

#include <chrono>
#include <format>
#include <stdexcept>
#include <string_view>

namespace f99::app {
namespace {

// Use the original layouts for hit testing, without loading the user's options or team edits.
void click(ui::FrontEnd& menu, std::string_view screen, std::string_view button) {
    if (menu.currentName() != screen)
        throw std::runtime_error(std::format("Expected {}, reached {}", screen, menu.currentName()));
    const int object = menu.screen().find(button);
    if (object < 0) throw std::runtime_error(std::format("No {} button on {}", button, screen));
    const auto box = menu.screen().bounds(object);
    const int x = box.x + box.w / 2, y = box.y + box.h / 2;
    menu.pointerMove(x, y);
    menu.pointerDown(x, y);
    menu.tick();
    menu.pointerUp(x, y);
    menu.tick();
}

struct TemporarySave {
    std::filesystem::path directory = std::filesystem::temp_directory_path() /
        std::format("golazo99-self-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::path file = directory / "season.f99s";

    TemporarySave() {
        if (!std::filesystem::create_directory(directory)) throw std::runtime_error("Temporary save directory already exists");
    }
    ~TemporarySave() {
        std::error_code ec;
        std::filesystem::remove(file, ec);
        std::filesystem::remove(directory, ec);
    }
};

} // namespace

void testMenus(SelfTest& test) {
    const char* step = "menus";
    try {
        auto game = gameplay::Game::load(test.root);
        game.seed = 1234;
        ui::Resources resources(test.root, ui::Language::English);
        ui::FrontEnd menu(resources, game);
        menu.gotoScreen("MATCHSEL");
        menu.tick();
        click(menu, "MATCHSEL", "FRBN");
        const int initialAway = game.selection.sides[1].team;
        click(menu, "FTEAM", "BTR4");
        const int home = game.selection.sides[0].team, away = game.selection.sides[1].team;
        click(menu, "FTEAM", "IC03");
        const int initialStadium = game.matchOptions[gameplay::opt::Stadium];
        click(menu, "FSTADIUM", "STA1");
        const int stadium = game.selection.stadium;
        click(menu, "FSTADIUM", "IC03");
        menu.key(ui::FEJ_LEFT); // Controller Select assigns the keyboard on release (0x465FA9).
        menu.tick();
        menu.tick();
        click(menu, "FCONTROL", "IC03");
        const auto setup = menu.takeMatchRequest();
        if (!setup) throw std::runtime_error("Controller Select did not request kick-off");
        if (setup->mode != std::uint8_t(gameplay::GameMode::Friendly) || away == initialAway || stadium == initialStadium ||
            setup->teams[0] != home || setup->teams[1] != away || setup->stadium != stadium || setup->controllers.size() != 1 ||
            setup->controllers[0].side != 0 || setup->controllers[0].key != 0 || setup->controllers[0].devType != 1)
            throw std::runtime_error("Friendly did not carry the selected teams, stadium and home keyboard to kick-off");
        {
            audio::match::SessionStatics session;
            MatchPlay match(test.root, *setup, netBindings(setup->controllers));
            match.setAudioSession(session);
            const auto& world = match.world();
            const auto before = world.time.totalFrames;
            const bool live = match.tick();
            const auto& sheets = world.data->sheets;
            test.check(step, live && world.time.totalFrames > before && game.data.teamIndex(sheets[0].team.id) == std::size_t(home) &&
                                 game.data.teamIndex(sheets[1].team.id) == std::size_t(away),
                       std::format("Friendly teams {} vs {}, stadium {}, simulation frames {} -> {}", sheets[0].team.id,
                                   sheets[1].team.id, stadium, before, world.time.totalFrames));
        }
        menu.matchFinished(false);
        menu.tick();

        step = "competition";
        click(menu, "MATCHSEL", "SEBN");
        click(menu, "SEASMENU", "LEG1");
        click(menu, "SPFTEAM", "BTN1");
        click(menu, "SPFTEAM", "IC03");
        click(menu, "SLEASTND", "IC10");
        const auto& season = game.competition;
        const auto* current = season.currentMatch();
        if (!current || !current->user || current->played) throw std::runtime_error("No pending human league fixture");
        const auto pending = *current; // currentMatch() reuses one record when the screen advances.
        click(menu, "SFIXTURE", "SIMU");
        click(menu, "MESSAGE", "BTN1"); // Confirm simulation; the game generates the result (0x4AB5CC).
        click(menu, "MESSAGE", "BTN1"); // Dismiss score.
        const auto result = season.match(pending.index);
        test.check(step, result.played && result.home == pending.home && result.away == pending.away &&
                             (season.waitingForTable() || season.currentMatch()->index != pending.index),
                   std::format("League fixture {}: team {} vs {}, played={}, score {}-{}", pending.index, result.home,
                               result.away, result.played, result.homeGoals, result.awayGoals));

        step = "save_load";
        TemporarySave save;
        gameplay::writeSave(save.file, game, gameplay::competitionTitle(game));
        auto restored = gameplay::Game::load(test.root);
        gameplay::readSave(save.file, restored);
        test.check(step, restored.mode == game.mode && restored.competition.active() && restored.competition.match(pending.index).played &&
                             restored.competition.save(restored) == season.save(game) && restored.competition.stats == season.stats,
                   std::format("Native season save: match day {} -> {}, {} player records -> {}", season.matchDay(),
                               restored.competition.matchDay(), season.stats.size(), restored.competition.stats.size()));
    } catch (const std::exception& e) {
        test.check(step, false, e.what());
    }
}

} // namespace f99::app
