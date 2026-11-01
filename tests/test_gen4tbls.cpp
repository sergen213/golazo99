// GEN4TBLS.T formation tables: member sizes, AT/DF arrays, sample zones, loadFormationTables.
#include "check.hpp"
#include "f99/file.hpp"
#include "f99/formats/big.hpp"
#include "f99/formats/gen4tbls.hpp"
#include "f99/sim/data.hpp"
#include <algorithm>
#include <array>
#include <memory>
#include <string_view>

using namespace f99::formats;

static std::array<int, 4> zone(const std::array<std::int8_t, 17 * 299 * 4>& t, int slot, int row) {
    const int o = (slot * kFormationZones + 6 + 13 * row) * 4;
    return {t[o], t[o + 1], t[o + 2], t[o + 3]};
}

int main() {
    const auto game = gameDirOrSkip();
    const auto path = f99::findCaseInsensitive(game, "DATA/CMN/AI/GEN4TBLS.T");
    CHECK(!path.empty());
    auto bytes = f99::readFile(path);

    const auto big = BigArchive::parse(bytes);
    CHECK(big.entries.size() == 7);
    CHECK(big.find("G99KO.FMT")->size == 68 && big.find("G99PL.FMT")->size == 20332);
    CHECK(big.find("G99PK.FMT")->size == 136 && big.find("G99FK.FMT")->size == 20332);

    const auto t = Gen4Tables::parse(bytes);
    CHECK(t.header == "400\r\n");
    CHECK((t.at == std::array<std::int32_t, 25>{0, 80, 0, 0, 0, 0, 87, 30, 16, 19, 0, 94, 55, 26, 48,
                                                0, 101, 88, 52, 77, 0, 108, 119, 92, 119}));
    CHECK((t.df == std::array<std::int32_t, 5>{74, 56, 35, 16, 0}));
    CHECK((zone(t.pl, 12, 1) == std::array{34, -14, 28, -11}));
    CHECK((zone(t.pl, 12, 11) == std::array{36, 43, 34, -7}));
    CHECK((zone(t.pl, 12, 21) == std::array{23, 72, 40, 55}));
    for (int row : {1, 11, 21}) CHECK((zone(t.pl, 0, row) == std::array{0, -84, 0, -83}));
    CHECK((zone(t.fk, 12, 1) == std::array{32, -4, 29, 41}));
    CHECK(t.ko[0] == 0 && t.ko[1] == -76 && t.ko[2] == 0 && t.ko[3] == -78);
    CHECK(t.pk[0] == 8 && t.pk[1] == -2773);

    // .FMM fallback, then a missing member throws.
    auto renamed = bytes;
    auto at = std::ranges::search(renamed, std::string_view("G99KO.FMT")).begin();
    CHECK(at != renamed.end());
    at[8] = 'M';
    CHECK(Gen4Tables::parse(renamed).ko == t.ko);
    at[4] = 'X';
    CHECK_THROWS(Gen4Tables::parse(renamed));

    auto d = std::make_unique<f99::sim::MatchData>();
    CHECK(f99::sim::loadFormationTables(*d, game));
    CHECK(d->formations.pl == t.pl && d->formations.df == t.df);
    CHECK(!f99::sim::loadFormationTables(*d, game / "nonexistent"));
}
