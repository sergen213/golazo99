// Match hand-off: abort and retry, two-leg aggregate, and a final decided on penalties.
#include "check.hpp"
#include "frontend.hpp"
#include "match_play.hpp"
#include "vk_test.hpp"

#include <algorithm>
#include <stdexcept>

using namespace f99;

int main() {
    const auto root = gameDirOrSkip();
    setenv("XDG_DATA_HOME", "/tmp/f99_test_competition_match", 1);
    app::FrontEndScene scene(root, "MATCHSEL");
    try {
        app::runFrontEndScript(scene, "waitmatch:0", {});
        CHECK(false);
    } catch (const std::runtime_error& e) {
        CHECK(std::string_view(e.what()).find("'waitmatch:0' timed out on MATCHSEL") != std::string_view::npos);
    }

    auto& game = scene.game();
    auto& cup = game.competition;
    const auto& db = game.data.db.teams;
    const std::uint16_t teams[] = {db[0].id, db[1].id, db[69].id, db[110].id};
    auto custom = gameplay::CompetitionSetup::make(20, teams, {1, 2, 3, 4, 5, 6});
    std::copy_n(custom.raw.begin() + 4, 8, custom.raw.begin() + 0x5C); // all four clubs human
    custom.raw[0x9C] = 2, custom.raw[0x9D] = 4; // knock-out only
    custom.raw[0xA0] = 2, custom.raw[0xA1] = 1, custom.raw[0xA2] = 8; // two-leg semis, single final
    game.mode = gameplay::GameMode(8);
    cup.create(game, custom);
    auto request = [&] {
        app::runFrontEndScript(scene, "goto:SLOAD;waitmatch:100", {});
        auto setup = scene.fe().takeMatchRequest();
        CHECK(setup && setup->competitionFixture == cup.currentMatch()->index);
        return std::move(*setup);
    };
    cup.advance(game);
    const auto first = request();
    CHECK(first.options.tieBreak == 0);
    VkTest vk;
    app::MatchOffscreen run;
    run.gameDir = root;
    run.maxTicks = 1;
    const auto partial = app::runMatchOffscreen(*vk.r, first, run);
    CHECK(!partial);
    scene.finishMatch(first, partial);
    vk.finish();
    const auto saved = cup.save(game);
    cup.load(game, saved);
    CHECK(!cup.currentMatch()->played && cup.currentMatch()->index == first.competitionFixture);

    for (int i = 0; i < 4; ++i) {
        const auto fixture = *cup.currentMatch();
        CHECK(fixture.user && !fixture.played);
        const bool second = cup.phases()[fixture.phase].playedCount != 0;
        const auto setup = request();
        CHECK(setup.options.tieBreak == (second ? 4 : 0));
        if (second) CHECK(setup.options.firstLegGoals[0] == 1 && setup.options.firstLegGoals[1] == 2);
        gameplay::MatchResult result;
        result.goals = second ? std::array{0, 0} : std::array{2, 1};
        scene.finishMatch(setup, result);
        CHECK(cup.match(fixture.index).played);
        cup.advance(game);
    }
    const auto final = request();
    CHECK(final.options.tieBreak == 1);
    const auto champion = cup.currentMatch()->home;
    app::MatchPlay match(root, final, {});
    auto& world = match.world();
    sim::Match_decidePeriodOutcome(world);
    CHECK(world.match.nextPhase == 0xE); // a draw needs another period
    sim::Match_startPeriodIndex(world, 4);
    for (int kick = 0; kick < 6; ++kick) {
        const int side = int(world.match.so.flags & 1);
        sim::Match_dispatchEvent(world, side == 0 ? 6 : 1, side); // home scores, away misses
    }
    const auto result = match.result();
    CHECK(result.penalties[0] == 3 && result.penalties[1] == 0 && result.scorers.empty());
    scene.finishMatch(final, result);
    const auto played = cup.match(std::uint16_t(final.competitionFixture));
    CHECK(played.played && played.homeGoals == 1 && played.awayGoals == 0);
    CHECK(cup.finished() && cup.bracket(game).winner == champion);
}
