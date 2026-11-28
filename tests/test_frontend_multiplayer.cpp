// MLTIPLYR lobby settings on the original data (port additions, docs/FRONTEND.md): a fresh user dir opens on Network,
// the type cycle reaches Internet with its address / port entries, and the names, address and port come from and go
// back to settings.ini [network] (the launcher's keys kept).
#include "check.hpp"
#include "f99/config/settings.hpp"
#include "f99/ui/frontend.hpp"

#include <cstdlib>
#include <fstream>

using namespace f99;

namespace {

void click(ui::FrontEnd& fe, std::string_view obj) {
    const int o = fe.screen().find(obj);
    CHECK(o >= 0);
    const auto b = fe.screen().bounds(o);
    fe.pointerMove(b.x + b.w / 2, b.y + b.h / 2);
    fe.pointerDown(b.x + b.w / 2, b.y + b.h / 2);
    fe.tick(20);
    fe.pointerUp(b.x + b.w / 2, b.y + b.h / 2);
    fe.tick(20);
}
void type(ui::FrontEnd& fe, std::string_view text) {
    for (char c : text) fe.key(std::uint8_t(c));
}
bool shown(ui::FrontEnd& fe, std::string_view obj) { return fe.screen().visible(fe.screen().find(obj)); }

} // namespace

int main() {
    const auto root = gameDirOrSkip();
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "f99_test_frontend_multiplayer";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto ini = dir / "settings.ini";
    std::ofstream(ini) << "[network]\nmode = join\nname = Desk\nport = 47123\n";
    setenv("XDG_DATA_HOME", (dir / "data").c_str(), 1); // no mltset.dat
    setenv("F99_CONFIG", ini.c_str(), 1);
    setenv("F99_NET_P2P", "0", 1);
    auto game = gameplay::Game::load(root);
    ui::Resources res(root, ui::Language::English);
    ui::FrontEnd fe(res, game);
    fe.gotoScreen("MLTIPLYR");
    fe.tick(20);
    auto& s = fe.screen();
    CHECK(fe.currentName() == "MLTIPLYR");
    CHECK(s.list("MODT").selected == 1 && s.list("MODT").items[1][0] == "Network"); // the exe would open on Modem
    CHECK(shown(fe, "GAML") && !shown(fe, "ENAM") && !shown(fe, "ENUM"));
    CHECK(s.text("MNAM") == "Desk" && fe.netConfig.port == 47123);

    click(fe, "BTR1"); // Serial
    click(fe, "BTR1"); // Internet
    CHECK(s.list("MODT").selected == 3 && s.list("MODT").items[3][0] == "Internet");
    for (const char* n : {"ENAM", "ENUM", "NAME", "NUMB", "INIT", "JOIN"}) CHECK(shown(fe, n));
    CHECK(!shown(fe, "GAML") && !shown(fe, "GAMS") && !shown(fe, "NAML"));
    CHECK(s.text("ENUM") == "47123" && s.text("ENAM").empty() && !s.enabled(s.find("JOIN")));

    click(fe, "ENAM"); // input mode, typed, Enter keeps it
    CHECK(s.inputMode(s.find("ENAM")) == 1);
    type(fe, "3Z000-0212J");
    fe.key(0x0D);
    fe.tick(20);
    CHECK(s.text("ENAM") == "3Z000-0212J" && s.inputMode(s.find("ENAM")) == 0 && s.enabled(s.find("JOIN")));

    click(fe, "ENUM");
    for (int i = 0; i < 5; ++i) fe.key(8);
    type(fe, "47124");
    fe.key(0x0D);
    fe.tick(20);
    CHECK(s.text("ENUM") == "47124" && fe.netConfig.port == 47124);
    click(fe, "ENUM"); // an invalid port is refused: the entry shows the port in use again
    for (int i = 0; i < 5; ++i) fe.key(8);
    type(fe, "99999");
    fe.key(0x0D);
    fe.tick(20);
    CHECK(s.text("ENUM") == "47124" && fe.netConfig.port == 47124);

    click(fe, "GNAM");
    for (int i = 0; i < 30; ++i) fe.key(8);
    type(fe, "Friday Cup");
    fe.key(0x0D);
    fe.tick(20);
    fe.gotoScreen("MATCHSEL"); // SM_PURGE: mltset.dat, service closed
    fe.tick(20);

    const auto cfg = config::load(ini).settings;
    CHECK(config::networkSetting(cfg, "address") == "3Z000-0212J");
    CHECK(config::networkSetting(cfg, "port") == "47124");
    CHECK(config::networkSetting(cfg, "game") == "Friday Cup");
    CHECK(config::networkSetting(cfg, "name") == "Desk" && config::networkSetting(cfg, "mode") == "join");

    // Next visit: the saved type (Internet, mltset.dat) and the saved entries; --net-port wins over the saved port.
    fe.netConfig.port = 47125, fe.netConfig.portGiven = true;
    fe.gotoScreen("MLTIPLYR");
    fe.tick(20);
    auto& s2 = fe.screen();
    CHECK(s2.list("MODT").selected == 3 && s2.text("ENAM") == "3Z000-0212J" && s2.text("ENUM") == "47125" && s2.text("GNAM") == "Friday Cup");
    fe.gotoScreen("MATCHSEL");
    fe.tick(20);
    std::puts("test_frontend_multiplayer: ok");
    return 0;
}
