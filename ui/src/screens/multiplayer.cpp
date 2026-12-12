// MLTIPLYR 0x4FBA58: the multiplayer lobby (docs/FRONTEND.md, docs/reverse/NETWORK.md section 8). The exe's state
// block [0x67990C] is `Lobby` below; its IPX "service" (net commands 5 / 6, 0x45936C / 0x459598) is the f99_net UDP
// transport + game browser, NET_newgame / NET_opengame (0x4E5FFC / 0x4E60AC) are a hosted / joined net::Session.
// Serial and modem connections are kept as the exe runs them on a machine where they fail: no TAPI modem is ever
// enumerated (net command 0x22, so DIAL / WAIT / ARRL / ARRR stay disabled, 0x4FADC7) and opening a COM port
// (net command 7 after 0x24) fails, ending in "Error Establishing Connection" (FCLG 0x333).
// Port additions: a 4th connection type "Internet" (direct join by join code or address, hosting with a UPnP router
// mapping and a STUN-learned public address, net/p2p.hpp), the lobby opening on Network without mltset.dat (the exe
// opens on Modem), and the port / last address / names shared with settings.ini [network] (the launcher's page).
#include "f99/config/settings.hpp"
#include "f99/gameplay/save.hpp"
#include "f99/log.hpp"
#include "f99/net/p2p.hpp"
#include "f99/ui/frontend.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>

namespace f99::ui {

namespace {

constexpr std::size_t kSetSize = 0x68, kDirSize = 0x18C0, kDirEntries = 0x63; // mltset.dat / mltdir.dat (0x4FBAE4 / 0x4FBB4E)
constexpr std::uint32_t kEventGone = 0x10000, kEventStart = 0x20000, kEventEject = 0x30000;

// Connection types, table 0x58E31C (0x64 bytes each): FCLG name, net command 2 type, the objects shown (0x4FAA08).
struct ConnType {
    int text, netType;
    std::array<const char*, 20> objects;
};
constexpr std::array<ConnType, 4> kTypes = {{
    {0x5A6, 2, {"DIAL", "DILT", "WAIT", "WATT", "NAME", "NAML", "NUMB", "SLST", "ARRL", "ARRR", "MODM", "MDTP", "MOBR", "ENAM", "ENUM",
                "SAVE", "SAVT", "DELE", "DELT", "DOTS"}},                                                              // modem
    {0x629, 3, {"GAME", "GNAM", "GBAR", "INIT", "INTT", "JOIN", "JONT", "EJCT", "EJTT", "GAMS", "SLST", "CHAT", "CHT1", "CHTB", "GAML",
                "NAM2", "SLS2", "SLS3", "DOTS"}},                                                                      // IPX -> UDP
    {0x88E, 1, {"SERL", "SERT", "AR01", "AR02", "COMP", "CMPT", "CMBR"}},                                              // serial
    // Port addition: the network type's objects plus the modem directory's edit boxes and their labels as the address
    // and port entries (setupEntry); no FCLG string names it (text -1: "Internet").
    {-1, 3, {"GAME", "GNAM", "GBAR", "INIT", "INTT", "JOIN", "JONT", "EJCT", "EJTT", "GAMS", "CHAT", "CHT1", "CHTB", "NAM2", "SLS2",
             "DOTS", "NAME", "NUMB", "ENAM", "ENUM"}},                                                                 // Internet (UDP)
}};
constexpr int kNetwork = 1, kInternet = 3;

struct Lobby {
    std::array<std::uint8_t, kSetSize> set{}; // +0 type, +1 machine name [0x33], +0x47 game name [0x20], +0x67 COM port
    std::vector<std::uint8_t> dir;            // 99 x 32 names, then 99 x 32 numbers at +0xC60
    bool connected = false;                   // +8
    int modemCursor = 0, modems = 0;          // +9, +0xA
    int game = -1, player = -1;               // +0xB GAML, +0xC NAM2
    bool dirDirty = false;                    // +0xD
    int dirSel = -1;                          // +0xF
    bool starting = false, startSent = false; // 0x679904
    std::uint32_t startAt = 0, refreshAt = 0; // +4, +0
    bool serviceOpen = false;                 // net command 4 / 0x4E615C
    std::vector<net::GameInfo> games;         // +0x14 / +0x18 / +0x418
    int dialog = -1;                          // the code pushed with the 0x487710 call
    // Port additions (Internet type): the address entry's text, the hosting helper (router mapping / public address,
    // destroyed before the transport it sends on) and how far its progress was reported in the chat box.
    std::string address;
    std::unique_ptr<net::P2pHost> p2p;
    bool upnpShown = false, codeShown = false;
};
Lobby g;

std::string cstr(const std::uint8_t* p, std::size_t n) { return {reinterpret_cast<const char*>(p), strnlen(reinterpret_cast<const char*>(p), n)}; }
void putStr(std::uint8_t* p, std::size_t n, std::string_view s) { // 0x484ED8 (bounded copy, NUL-terminated)
    std::memset(p, 0, n);
    std::memcpy(p, s.data(), std::min(s.size(), n - 1));
}
std::string machineName() { return cstr(&g.set[1], 0x33); }
std::string gameName() { return cstr(&g.set[0x47], 0x20); }
int type() { return std::int8_t(g.set[0]); }
std::string str(FrontEnd& fe, int i) { return fe.game().data.string(std::size_t(i)); }

// ---- settings.ini [network] (port addition: shared with the launcher's Network page) --------------------------
config::Settings loadSettings() {
    try {
        return config::load(config::defaultPath()).settings;
    } catch (const std::exception& e) {
        log::warn("mltiplyr: {}", e.what());
        return {};
    }
}
// Load the file fresh (the launcher or the user may have changed it), change one key, save atomically.
void saveSetting(std::string_view key, std::string value) {
    try {
        auto s = config::load(config::defaultPath()).settings;
        if (config::networkSetting(s, key) == value) return;
        config::setNetworkSetting(s, key, std::move(value));
        config::save(config::defaultPath(), s);
    } catch (const std::exception& e) {
        log::warn("mltiplyr: cannot save settings: {}", e.what());
    }
}
std::optional<std::uint16_t> parsePort(std::string_view t) {
    unsigned v = 0;
    const auto [p, ec] = std::from_chars(t.data(), t.data() + t.size(), v);
    if (ec != std::errc() || p != t.data() + t.size() || v < 1 || v > 0xFFFF) return std::nullopt;
    return std::uint16_t(v);
}

// Port addition: ENAM / ENUM are the modem directory's in-place edit boxes (no INC messages, text offset onto the list
// row). The Internet type makes them the address / port entries set up like MNAM: its VIS font / colours and its INC
// messages (CR / Esc -> SM_PROCESS_SELECTION and OM_SWITCHMODE, click -> OM_SWITCHMODE, cursor keys).
void setupEntry(Screen& s, std::string_view name, int length, int align) {
    if (s.find(name) < 0 || s.find("MNAM") < 0) return;
    const auto like = s.object("MNAM");
    auto& o = s.object(name);
    for (const char* k : {"FONTID", "NORMALTEXTCOLOURID", "HILITEDTEXTCOLOURID", "DEPRESSEDTEXTCOLOURID", "DISABLEDTEXTCOLOURID", "ALPHABLEND"})
        if (const std::string* v = like.prop(k)) o.props[k] = *v;
    o.props["TEXTOFFSET"] = "1, 2";
    o.props["TEXTWIDTH"] = std::to_string(o.width - 1);
    o.props["TEXTLENGTH"] = std::to_string(length);
    o.props["ALIGN"] = std::to_string(align);
    o.messages.clear();
    for (auto m : like.messages) {
        if (m.target == "MNAM") m.target = std::string(name);
        o.messages.push_back(std::move(m));
    }
}

// Port addition: progress of an Internet host, one line each in the chat history (drawn by CHT1 like chat lines).
void addLine(FrontEnd& fe, std::string text) {
    log::info("mltiplyr: {}", text); // the log is what a player sends when Internet play fails
    Screen& s = fe.screen();
    if (s.find("CHT1") < 0) return;
    auto& c = s.chat("CHT1");
    c.lines.push_back(std::move(text));
    if (c.lines.size() > 100) c.lines.erase(c.lines.begin());
}
// P2P host test switch (two-process ctest on loopback): F99_NET_P2P=0 skips the router and STUN.
bool p2pEnabled() {
    const char* e = std::getenv("F99_NET_P2P");
    return !e || std::strcmp(e, "0") != 0;
}
std::filesystem::path userFile(const char* n) { return gameplay::dataDir() / "user" / n; }

bool loadFile(const char* name, std::uint8_t* p, std::size_t n) { // FCDB_loadFile (0x4FA88C)
    std::ifstream f(userFile(name), std::ios::binary);
    std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
    if (!f.is_open() || b.size() < n) return false;
    std::memcpy(p, b.data(), n);
    return true;
}
void saveFile(const char* name, const std::uint8_t* p, std::size_t n) { // 0x4ADE28
    std::error_code ec;
    std::filesystem::create_directories(userFile(name).parent_path(), ec);
    std::ofstream f(userFile(name), std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(p), std::streamsize(n));
    if (!f) log::warn("mltiplyr: cannot write {}", userFile(name).string());
}

void step(int& v, int delta, int count) { // 0x4FA8D8: += delta, wraps to 0 at count and to count - 1 below 0
    v += delta;
    if (count <= v) v = 0;
    else if (v < 0) v = count - 1;
}
void stepByte(std::uint8_t& b, int delta, int count) {
    int v = std::int8_t(b);
    step(v, delta, count);
    b = std::uint8_t(v);
}

FrontEnd::NetGame& netGame(FrontEnd& fe) {
    if (!fe.netGame) fe.netGame = std::make_unique<FrontEnd::NetGame>();
    return *fe.netGame;
}

// Net command 6: close the service (the session hangs up, the transport goes).
void closeService(FrontEnd& fe) {
    g.p2p.reset(); // deletes the router mapping; sends on the transport, so goes first
    if (fe.netGame && fe.netGame->session && fe.netGame->session->state() != net::State::Ended) fe.netGame->session->hangUp(FrontEnd::NetGame::now());
    fe.netGame.reset();
    g.serviceOpen = false;
}
// Net command 5 on IPX (0x4E6178): the socket on port 0x452 (another local instance may hold it: then an ephemeral
// port, which can still browse and join) and the browser (direct addresses asked by unicast as well).
void openService(FrontEnd& fe) {
    closeService(fe);
    auto& ng = netGame(fe);
    try {
        try {
            ng.transport = std::make_unique<net::UdpTransport>(fe.netConfig.port);
        } catch (const std::exception& e) {
            log::warn("mltiplyr: UDP port {} busy ({}), using an ephemeral port", fe.netConfig.port, e.what());
            ng.transport = std::make_unique<net::UdpTransport>(0);
        }
    } catch (const std::exception& e) {
        log::error("mltiplyr: network unavailable: {}", e.what());
        fe.netGame.reset();
        return;
    }
    if (fe.netConfig.port == 0) fe.netConfig.port = ng.transport->port(); // --net-port 0: the picked port from now on
    std::vector<net::Addr> direct;
    for (const auto& a : fe.netConfig.direct)
        if (auto ad = net::parseJoinTarget(a, fe.netConfig.port))
            direct.push_back(ad->addr);
        else
            log::warn("mltiplyr: cannot resolve {}", a);
    ng.browser = std::make_unique<net::Browser>(*ng.transport, fe.netConfig.port, std::move(direct));
    g.serviceOpen = true;
    log::info("mltiplyr: UDP port {} open", ng.transport->port());
}

net::Session* session(FrontEnd& fe) { return fe.netGame ? fe.netGame->session.get() : nullptr; }
bool server(FrontEnd& fe) { auto* s = session(fe); return s && s->isHost(); } // net command 0xA

// 0x4FAEC8: widget states of the network type, connected or not.
void networkWidgets(FrontEnd& fe) {
    Screen& s = fe.screen();
    const bool c = g.connected;
    s.show("BTL1", !c), s.show("BTR1", !c);
    const bool up = c || g.serviceOpen; // 0x4E615C
    for (const char* n : {"GNAM", "MNAM", "INIT", "INTT"}) s.enable(n, !c && up);
    s.show("GAML", !c && up);
    for (const char* n : {"NAM2", "CHAT", "CHT1"}) s.show(n, c);
    for (const char* n : {"JOIN", "JONT", "EJCT", "EJTT"}) s.enable(n, false);
    s.setTextId("GAMS", c ? 0x531 : 0x530); // "List of Machines" / "List of Games"
    if (type() == kInternet) { // port addition: the address / port entries until connected, then the machine list
        s.show("GAML", false);
        s.show("GAMS", c);
        for (const char* n : {"NAME", "NUMB", "ENAM", "ENUM"}) s.show(n, !c);
        s.enable("ENAM", !c), s.enable("ENUM", !c);
        const bool join = !c && up && !g.address.empty();
        s.enable("JOIN", join), s.enable("JONT", join);
        if (!c) s.setTextId("CHAT", 0x1FC); // "Chat" (the join code replaces it while hosting)
    }
    fe.net.lobbyBusy = c;
}

// 0x4FAA80: EJCT / EJTT enabled for a selected machine other than the host.
void ejectEnable(FrontEnd& fe) {
    auto* ss = session(fe);
    const int n = ss ? int(ss->roster().size()) : 0;
    const bool on = n > 1 && g.player > 0 && g.player < n;
    fe.screen().enable("EJCT", on), fe.screen().enable("EJTT", on);
}

// 0x4FABF8: show the current type's objects, reset the connection state, (re)open the service for the type.
void refresh(FrontEnd& fe) {
    Screen& s = fe.screen();
    for (int t = 0; t < int(kTypes.size()); ++t)
        if (t != type())
            for (const char* n : kTypes[std::size_t(t)].objects) if (n) s.show(n, false);
    g.connected = false;
    g.game = g.player = -1;
    s.enable("GNAM"), s.enable("MNAM");
    s.enable("IC03", false);
    for (const char* n : kTypes[std::size_t(type())].objects) if (n) s.show(n, true);
    closeService(fe); // net command 6, then command 2 with the type's net type
    switch (type()) {
    case 0: // modem: edit boxes hidden; nothing to dial with when no modem was enumerated
        s.show("ENAM", false), s.show("ENUM", false);
        if (g.modems < 1)
            for (const char* n : {"DIAL", "WAIT", "ARRR", "ARRL"}) s.enable(n, false);
        break;
    case kNetwork: // network: 0x4FAEC8, names to the service (0x4E59E4 / 0x4E59FC), command 5
    case kInternet: // port addition: the same UDP service; its port from the ENUM entry
        openService(fe);
        networkWidgets(fe);
        break;
    default: break;
    }
    fe.net.lobbyBusy = false;
}

// 0x4FB3C4: GAML from the service's game list, "%s (%d)" game name / machines; JOIN with a selected game. The timed
// refresh also starts the next discovery round (`discover`); a selection only rebuilds from the list it has.
void refreshGames(FrontEnd& fe, bool discover) {
    Screen& s = fe.screen();
    if (fe.netGame && fe.netGame->browser) {
        if (discover) fe.netGame->browser->refresh();
        g.games = fe.netGame->browser->games();
    } else g.games.clear();
    auto& l = s.list("GAML");
    const int sel = l.selected, top = l.top;
    l.reset();
    for (const auto& gi : g.games) l.add({std::format("{} ({})", gi.offer.gameName, int(gi.offer.machines))});
    l.selected = std::clamp(sel, 0, std::max(0, l.size() - 1)), l.top = std::clamp(top, 0, std::max(0, l.size() - 1));
    const bool on = !g.games.empty() && g.game >= 0 && g.game < int(g.games.size());
    s.enable("JOIN", on), s.enable("JONT", on);
    if (!on) g.game = -1;
    else l.status[std::size_t(g.game)] = 2; // OMLIST_SETITEMSTATUS 2 on the chosen game
}

// 0x4FB598: NAM2 from the session's machines (0x4E5C48), IC03 with more than one, then 0x4FAA80.
void refreshPlayers(FrontEnd& fe) {
    auto* ss = session(fe);
    if (!ss) return;
    Screen& s = fe.screen();
    auto& l = s.list("NAM2");
    std::vector<std::vector<std::string>> rows;
    for (const auto& r : ss->roster()) rows.push_back({r.name});
    if (rows == l.items) return; // 0x4E5C48 reports no change
    const int sel = l.selected;
    l.reset();
    for (auto& r : rows) l.add(std::move(r));
    l.selected = std::clamp(sel, 0, std::max(0, l.size() - 1));
    if (g.player >= 0 && g.player < l.size()) l.status[std::size_t(g.player)] = 2;
    s.enable("IC03", l.size() > 1);
    ejectEnable(fe);
}

// 0x4FB11C: the list's chosen item = its cursor item, shown depressed (status 2).
void choose(Screen::ListModel& l, int& chosen) {
    if (chosen >= 0 && chosen < l.size()) l.status[std::size_t(chosen)] = 0; // OMLIST_RESETITEMSTATUS
    chosen = l.selected;
    if (chosen >= 0 && chosen < l.size()) l.status[std::size_t(chosen)] = 2;
}

// 0x4FB9C8: names to the service, close and reopen it (before NET_newgame / NET_opengame).
void reopen(FrontEnd& fe) {
    const auto keep = g.games;
    openService(fe);
    g.games = keep;
}

// dataHash: gameplay::dataIdentity, refused by the host when it differs (the exe only compares build version strings,
// 0x477AAC, and warns with FCLG 0x42; the port refuses since differing data cannot stay in lockstep).
net::SessionConfig sessionConfig(FrontEnd& fe) {
    net::SessionConfig c;
    c.gameName = gameName(), c.machineName = machineName();
    c.maxMachines = net::kMaxMachines; // 8 machine slots (0x459814)
    c.dataHash = gameplay::dataIdentity(fe.game().gameDir);
    c.simVersion = gameplay::kNetSimulationVersion;
    return c;
}
std::uint32_t sessionId(FrontEnd& fe) { return std::uint32_t(FrontEnd::NetGame::now() * 2654435761u) ^ fe.netGame->transport->port(); }

void connectFailed(FrontEnd& fe,
                   std::string text = {}) { // 0x4FAAFC + 0x4FABF8 + "Error Establishing Connection" (dialog 0xA)
    refresh(fe);
    g.dialog = 0xA;
    fe.messageBox(text.empty() ? str(fe, 0x333) : text, 0);
}
// SERL / DIAL / WAIT: net command 0x24 (COM port) or 0x23 (number), then the set-6 box whose callback 0x4FAB48
// starts the connection (command 7). There is no serial / TAPI transport, so it fails like an unanswered port.
void startLink(FrontEnd& fe, int text) {
    g.dialog = 8;
    fe.messageBox(str(fe, text), 6, 10, [&fe](int) { connectFailed(fe); });
}

void addChat(FrontEnd& fe, int machine, const std::string& text) { // 0x51E630: "%s: %s" with the sender's name
    auto* ss = session(fe);
    std::string name = ss && machine >= 0 && machine < int(ss->roster().size()) ? ss->roster()[std::size_t(machine)].name : std::string();
    Screen& s = fe.screen();
    if (s.find("CHT1") < 0) return;
    auto& c = s.chat("CHT1");
    c.lines.push_back(std::format("{}: {}", name, text));
    if (c.lines.size() > 100) c.lines.erase(c.lines.begin()); // 100 history elements (0x51D514)
}

// 0x4FB8B0: one event word per tick (net command 0x1C peek / 0x1B take).
void events(FrontEnd& fe) {
    auto* ss = session(fe);
    if (!ss) return;
    for (std::uint32_t w : ss->takeEvents()) {
        if (w & 0x80000000) continue;
        switch (w & 0x7FFF0000) {
        case kEventStart: // 0x4E606C, then Match Select with the network game running
            fe.netGame->started = true;
            fe.net.gameRunning = true;
            if (ss->isHost() && ss->state() == net::State::Lobby) { // the session runs from here: the front end goes lockstep
                // start setup = the host's 0x477D00 sync data: seed, options, selection block, user tables (FrontEnd::beginLockstep)
                auto recipe = gameplay::netStartRecipe(fe.game());
                recipe.ballPhysics = fe.netConfig.hostPhysics;
                ss->start(gameplay::encodeNetRecipe(recipe));
            }
            // Start may span several packets. Only beginLockstep enters MATCHSEL, after validation.
            return;
        case kEventGone: break; // server: 0x4E5A30(1) [a machine lost its game; nothing for the UDP session to do]
        case kEventEject: {
            g.player = int(w & 0xFFFF);
            const int n = int(ss->roster().size());
            std::string who = g.player >= 0 && g.player < n ? ss->roster()[std::size_t(g.player)].name : std::string();
            std::string q = str(fe, 0x11B); // "Are you sure you want to eject %s?"
            if (auto p = q.find("%s"); p != std::string::npos) q.replace(p, 2, who);
            g.dialog = 6;
            fe.messageBox(q, 1);
            return;
        }
        default: break;
        }
    }
}

// Port addition: an Internet host's progress into the chat box, the join code into the CHAT label once known.
void p2pTick(FrontEnd& fe) {
    if (!g.p2p) return;
    g.p2p->poll(FrontEnd::NetGame::now());
    const auto i = g.p2p->info();
    const std::uint16_t port = fe.netGame && fe.netGame->transport ? fe.netGame->transport->port() : fe.netConfig.port;
    if (!g.upnpShown && i.upnp != net::P2pHost::Upnp::Searching) {
        g.upnpShown = true;
        addLine(fe, i.upnp == net::P2pHost::Upnp::Mapped
                        ? std::format("Router port mapping done by {} (UDP {}, router port {})", i.mapper, port, i.mappedPort)
                        : std::format("Router port mapping failed ({}): friends behind other networks may not reach you unless UDP port {} "
                                      "is forwarded to this machine",
                                      i.upnpError, port));
    }
    if (g.codeShown || !g.upnpShown || !i.stunDone) return;
    g.codeShown = true;
    const std::uint64_t key = session(fe) ? session(fe)->key() : 0;
    const auto r4 = g.p2p->reachable4();
    if (r4 && key) { // without the mapping the code is only the router's address
        const std::string code = net::joinText(*r4, key);
        addLine(fe, i.upnp == net::P2pHost::Upnp::Mapped
                        ? std::format("Join code {} (address {}, new for every game)", code, r4->str())
                        : std::format("Join code {} (address {}): it works only once UDP port {} is forwarded", code,
                                      r4->str(), port));
        fe.screen().setText("CHAT", "Join code " + code);
    }
    if (auto w = net::firewallWarning(port)) addLine(fe, *w);
    if (!i.localIp.empty()) // most home routers do not loop their public address back to the LAN (no NAT hairpin): the
                            // code also asks the LAN
        addLine(fe, std::format("Players on this network: the same code works, or join {}{}", i.localIp,
                                port == net::kDefaultPort ? "" : std::format(":{}", port)));
    if (i.public6 && key) addLine(fe, std::format("IPv6: join with {}", net::joinText(*i.public6, key)));
    if (!r4 && !i.public6) addLine(fe, "No public address found: only machines on this network can join");
}

// 0x4FB670: players every tick when connected; every 2 s (0xC8) the type-1 refresh.
void lobbyTick(FrontEnd& fe) {
    if (fe.netGame && fe.netGame->browser && !fe.netGame->session) fe.netGame->browser->poll();
    p2pTick(fe);
    if (auto* ss = session(fe)) {
        ss->poll(FrontEnd::NetGame::now());
        for (const auto& c : ss->takeChat()) addChat(fe, c.machine, c.text);
        if (g.connected && ss->state() == net::State::Ended) { // the host left or the game was closed [INFERENCE]
            log::info("mltiplyr: {}", ss->endReason());
            g.connected = false;
            refresh(fe);
            return;
        }
    }
    if (g.connected) refreshPlayers(fe);
    if (fe.clock() <= g.refreshAt) return;
    g.refreshAt = fe.clock() + 0xC8;
    if (type() != kNetwork && type() != kInternet) return;
    if (!g.serviceOpen) { refresh(fe); return; } // 0x477F88(0x10) == 0
    if (type() == kInternet && !g.connected) return; // no game list: nothing to discover
    if (g.connected) {
        refreshPlayers(fe);
        if (auto* ss = session(fe); ss && ss->roster().size() > 1) fe.screen().show("CHT1");
    } else refreshGames(fe, true);
}

bool multiplayer(FrontEnd& fe, const ScreenMsg& m) {
    switch (m.id) {
    case SM_INIT: { // 0x4FBA87
        Screen& s = fe.screen();
        fe.net.lobby = true; // 0x679908
        g = Lobby{};
        if (!loadFile("mltset.dat", g.set.data(), kSetSize)) {
            g.set[0] = kNetwork; // the exe opens on Modem (0), useless here: port deviation
            putStr(&g.set[0x47], 0x20, str(fe, 0x40E)); // "Game Name"
            putStr(&g.set[1], 0x33, str(fe, 0x562));    // "Machine Name"
        }
        { // port addition: settings.ini [network] names, last address and port (--net-port wins)
            const auto cfg = loadSettings();
            if (auto v = config::networkSetting(cfg, "name"); !v.empty()) putStr(&g.set[1], 0x33, v);
            if (auto v = config::networkSetting(cfg, "game"); !v.empty()) putStr(&g.set[0x47], 0x20, v);
            g.address = config::networkSetting(cfg, "address");
            if (g.address == "lan") g.address.clear(); // the launcher's broadcast default, no address
            if (!fe.netConfig.portGiven)
                fe.netConfig.port = parsePort(config::networkSetting(cfg, "port")).value_or(net::kDefaultPort);
        }
        g.dir.assign(kDirSize, 0);
        if (!loadFile("mltdir.dat", g.dir.data(), kDirSize))
            for (std::size_t i = 0; i < kDirEntries; ++i) putStr(&g.dir[i * 0x20], 0x20, str(fe, 0x321)), putStr(&g.dir[0xC60 + i * 0x20], 0x20, str(fe, 0x321));
        if (s.find("CHT1") >= 0) s.chat("CHT1") = {}; // 0x51D4E4
        // 0x4FB198
        g.refreshAt = fe.clock();
        s.setText("GNAM", gameName()), s.setText("MNAM", machineName());
        auto& modt = s.list("MODT");
        modt.reset();
        for (const auto& t : kTypes) modt.add({t.text < 0 ? std::string("Internet") : str(fe, t.text)});
        if (type() < 0 || type() >= int(kTypes.size())) g.set[0] = kNetwork;
        setupEntry(s, "ENAM", 63, 0);
        setupEntry(s, "ENUM", 5, 1);
        s.setText("NAME", "Join code or address"), s.setText("NUMB", "Port");
        s.setText("ENAM", g.address), s.setText("ENUM", std::to_string(fe.netConfig.port));
        modt.selected = modt.top = type(); // 0x4FA8F0: OMLIST_CURRIGHT type times (one-line list: it scrolls)
        s.list("MODM").reset();
        g.modems = 0; // net command 0x22 enumerates TAPI modems: none here
        auto& naml = s.list("NAML");
        naml.reset();
        for (std::size_t i = 0; i < kDirEntries; ++i) naml.add({cstr(&g.dir[i * 0x20], 0x20), cstr(&g.dir[0xC60 + i * 0x20], 0x20)});
        auto& comp = s.list("COMP");
        comp.reset();
        for (int i = 1; i <= 8; ++i) comp.add({std::format("COM {}", i)});
        if (std::int8_t(g.set[0x67]) < 0 || g.set[0x67] > 7) g.set[0x67] = 0;
        comp.selected = g.set[0x67];
        refresh(fe);
        s.enable("DIAL", false), s.enable("SAVE", false), s.enable("DELE", false);
        return true;
    }
    case SM_PURGE: // 0x4FBE28: save mltset.dat; the service stays open only for a running network game
        saveFile("mltset.dat", g.set.data(), kSetSize);
        if (!(fe.netGame && fe.netGame->started)) closeService(fe);
        fe.net.lobby = false, fe.net.lobbyBusy = false;
        return true;
    case SM_TICK: // 0x4FBD52
        if (g.starting && !g.startSent && fe.clock() > g.startAt && server(fe)) {
            g.startSent = true;
            session(fe)->event(kEventStart);
        }
        lobbyTick(fe);
        if (fe.currentName() == "MLTIPLYR") events(fe);
        return false; // default 0x486370
    case SM_BUTTON_DOWN: { // OCHAT keys (0x51E7F4): typed into the chat line while connected and no Edit is typing
        Screen& s = fe.screen();
        const int ci = s.find("CHT1");
        if (ci < 0 || !s.visible(ci) || !session(fe)) return false;
        const int f = s.focus();
        if (f >= 0 && s.layout().objects[std::size_t(f)].type == int(formats::LayoutObjectType::Edit) && s.inputMode(f) == 1) return false;
        auto& c = s.chat("CHT1");
        const std::size_t maxLen = std::size_t(s.layout().objects[std::size_t(ci)].intProp("NUMCOLUMNS", 0x50));
        if (m.key == 0x0D) { // Enter: blob [machine] + text (0x51E5A8)
            if (!c.edit.empty()) session(fe)->chat(c.edit), addChat(fe, session(fe)->machine(), c.edit), c.edit.clear();
        } else if (m.key == 8) {
            if (!c.edit.empty()) c.edit.pop_back();
        } else if (m.key >= 0x20 && m.key < 0x100 && m.key != 0x7F && c.edit.size() < maxLen) c.edit += char(m.key);
        return false;
    }
    case SM_PROCESS_SELECTION: {
        Screen& s = fe.screen();
        if (m.from("AR01")) stepByte(g.set[0x67], -1, 8);
        else if (m.from("AR02")) stepByte(g.set[0x67], 1, 8);
        else if (m.from("ARRL")) step(g.modemCursor, -1, g.modems);
        else if (m.from("ARRR")) step(g.modemCursor, 1, g.modems);
        else if (m.from("BTL1") || m.from("BTR1")) { // type -1 / +1 (wrapping at 3; 4 with Internet), MODT cursor, 0x4FABF8
            const bool left = m.from("BTL1");
            stepByte(g.set[0], left ? -1 : 1, int(kTypes.size()));
            s.list("MODT").selected = s.list("MODT").top = type();
            refresh(fe);
        } else if (m.from("DIAL")) {
            if (g.dirSel >= 0 && g.dirSel < int(kDirEntries)) startLink(fe, 0x33F); // number of entry +0xF
        } else if (m.from("WAIT")) startLink(fe, 0x9DD);
        else if (m.from("SERL")) startLink(fe, 0x33E);
        else if (m.from("EDTB")) { /* +0xE = 1: directory in-place editing, not ported with modem play */ }
        else if (m.from("GAML")) { choose(s.list("GAML"), g.game); refreshGames(fe, false); }
        else if (m.from("NAM2")) {
            auto& l = s.list("NAM2");
            choose(l, g.player);
            auto* ss = session(fe);
            const int n = ss ? int(ss->roster().size()) : 0;
            if (n <= 1 || g.player <= 0 || g.player >= n) g.player = -1;
            ejectEnable(fe);
        } else if (m.from("NAML")) { // mouse: choose the directory entry (0x4FA5AC), DELE on
            if (m.param2 == int(FEJ_MOUSEL)) {
                choose(s.list("NAML"), g.dirSel);
                if (g.dirSel >= 0 && g.dirSel < int(kDirEntries)) s.enable("DELE");
            }
        } else if (m.from("MNAM") || m.from("GNAM")) { // 0x4FA948 (CR / mouse) or 0x4FA924 (Esc)
            const bool mach = m.from("MNAM");
            std::uint8_t* p = mach ? &g.set[1] : &g.set[0x47];
            const std::size_t n = mach ? 0x33 : 0x20;
            if (m.param2 == 0x0D || m.param2 == int(FEJ_MOUSEL)) {
                const std::string t = s.text(m.senderName);
                if (std::ranges::any_of(t, [](unsigned char c) { return std::isalnum(c) != 0; })) { // class bits 0xE0
                    putStr(p, n, t);
                    saveSetting(mach ? "name" : "game", cstr(p, n)); // port addition
                    return true;
                }
            } else if (m.param2 != 0x1B) return true;
            if (p[0]) s.setText(m.senderName, cstr(p, n));
        } else if (m.from("ENAM")) { // port addition: the address entry (CR / mouse keeps it, Esc restores it)
            if (m.param2 == 0x0D || m.param2 == int(FEJ_MOUSEL)) {
                std::string t = s.text("ENAM");
                t.erase(0, t.find_first_not_of(' '));
                g.address = t;
                saveSetting("address", t);
                networkWidgets(fe);
            } else if (m.param2 == 0x1B) s.setText("ENAM", g.address);
        } else if (m.from("ENUM")) { // port addition: the UDP port entry, the service reopened on it
            const auto port = parsePort(s.text("ENUM"));
            if ((m.param2 == 0x0D || m.param2 == int(FEJ_MOUSEL)) && port && *port != fe.netConfig.port) {
                fe.netConfig.port = *port;
                saveSetting("port", std::to_string(*port));
                refresh(fe);
            }
            s.setText("ENUM", std::to_string(fe.netConfig.port));
        } else if (m.from("INIT")) { // 0x4FC395: NET_newgame -> hosting (machine 0)
            reopen(fe);
            if (!fe.netGame) return true;
            fe.netGame->session = std::make_unique<net::Session>(*fe.netGame->transport, sessionConfig(fe), net::Sides{0}, nullptr, sessionId(fe));
            g.connected = true;
            networkWidgets(fe);
            refreshPlayers(fe);
            if (type() == kInternet && p2pEnabled()) { // port addition: router mapping + public address (p2pTick)
                g.p2p = std::make_unique<net::P2pHost>(*fe.netGame->transport);
                g.upnpShown = g.codeShown = false;
                addLine(fe, std::format("Hosting on UDP port {}...", fe.netGame->transport->port()));
            } else if (type() ==
                       kInternet) { // tests (F99_NET_P2P=0): a code for this machine, so the code path still runs
                if (auto self = net::Addr::parse("127.0.0.1", fe.netGame->transport->port()))
                    addLine(fe, std::format("Join code {} (this machine only: router mapping and STUN are off)",
                                            net::joinText(*self, fe.netGame->session->key())));
            }
        } else if (m.from("JOIN")) { // 0x4FC0C4: NET_opengame on the chosen game, else the error box
            const int chosen = g.game;
            auto games = g.games;
            if (type() == kInternet) { // port addition: the typed join code / address, asked directly
                games.clear();
                if (auto a = net::parseJoinTarget(g.address, fe.netConfig.port)) {
                    net::Offer o;
                    o.key = a->key;
                    games.push_back({a->addr, 0, o});
                } else
                    log::info("mltiplyr: cannot resolve {}", g.address);
            }
            const int pick = type() == kInternet ? 0 : chosen;
            reopen(fe);
            if (fe.netGame && pick >= 0 && pick < int(games.size())) {
                auto cfg = sessionConfig(fe);
                cfg.key = games[std::size_t(pick)].offer.key; // a LAN Offer's or the code's (0: the host is asked)
                fe.netGame->session = std::make_unique<net::Session>(*fe.netGame->transport, cfg, net::Sides{1},
                                                                     &games[std::size_t(pick)].addr, sessionId(fe));
                const std::uint64_t until =
                    FrontEnd::NetGame::now() + 3000; // the join answer (NET_opengame is synchronous)
                while (fe.netGame->session->state() == net::State::Joining && FrontEnd::NetGame::now() < until)
                    fe.netGame->session->poll(FrontEnd::NetGame::now());
                g.connected = fe.netGame->session->state() == net::State::Lobby;
            }
            if (!g.connected) {
                if (fe.netGame && fe.netGame->session)
                    log::info("mltiplyr: join failed: {}", fe.netGame->session->endReason());
                const std::string why =
                    fe.netGame && fe.netGame->session ? fe.netGame->session->endReason() : std::string();
                // Refused for different data: FCLG 0x42 "You are playing different versions of the game..." (event 6,
                // 0x4784A0).
                connectFailed(
                    fe, why == "different game data"          ? str(fe, 0x42)
                        : why == "wrong or expired join code" ? "Wrong or expired join code. Every hosted game has a "
                                                                "new code: ask the host for the current one."
                        : why.empty() && type() == kInternet ? "No answer from the host. Check the join code; the "
                                                               "host's lobby says whether its router port is open."
                                                             : why);
            }
            networkWidgets(fe);
            if (g.connected) refreshPlayers(fe);
        }
        return true;
    }
    case SM_GOTO_SCREEN: {
        if (m.from("IC01")) { g.dialog = 0; fe.messageBox(str(fe, 0x11C), 1); } // 0x487650
        else if (m.from("IC02")) { // connected or unsaved directory: "Are you sure?" (dialog 5), else 0x4FAE4C
            if (g.connected || g.dirDirty) { g.dialog = 5; fe.messageBox(str(fe, 0x121), 1); }
            else { closeService(fe); fe.gotoScreen("MATCHSEL"); }
        } else if (m.from("IC03")) { // host: start in 0.5 s (0x679904, +4)
            if (!g.starting && server(fe)) g.starting = true, g.startAt = fe.clock() + 0x32;
        } else if (m.from("SAVE")) { g.dialog = 2; fe.messageBox(str(fe, 0x121), 1); }
        else if (m.from("DELE")) {
            if (g.dirSel >= 0 && g.dirSel < int(kDirEntries)) { g.dialog = 4; fe.messageBox(str(fe, 0x121), 1); }
        } else if (m.from("EJCT")) { // 0x4FC5ED: host, a machine other than itself chosen -> event 0x30000 | machine
            auto* ss = session(fe);
            if (ss && server(fe) && g.player > 0 && g.player < int(ss->roster().size())) ss->event(kEventEject | std::uint32_t(g.player));
        }
        return true;
    }
    case SM_DIALOG_RETURN: { // jump table 0x4FBA28 by the pushed code, taken on BTN1 (ECX 1)
        const int code = std::exchange(g.dialog, -1);
        const bool yes = m.param1 == 0;
        Screen& s = fe.screen();
        if (code == 0 && yes) fe.quit();
        else if (code == 2 && yes) { // 0x4FC6B8: write mltdir.dat, "Directory Saved" (dialog 3)
            saveFile("mltdir.dat", g.dir.data(), kDirSize);
            s.enable("SAVE", false);
            g.dirDirty = false;
            g.dialog = 3;
            fe.messageBox(str(fe, 0x2E3), 0);
        } else if (code == 4 && yes && g.dirSel >= 0 && g.dirSel < int(kDirEntries)) { // 0x4FC71D: entry -> "Empty"/"Empty"
            const std::size_t e = std::size_t(g.dirSel);
            putStr(&g.dir[e * 0x20], 0x20, str(fe, 0x321)), putStr(&g.dir[0xC60 + e * 0x20], 0x20, str(fe, 0x321));
            s.list("NAML").items[e] = {cstr(&g.dir[e * 0x20], 0x20), cstr(&g.dir[0xC60 + e * 0x20], 0x20)};
            s.enable("SAVE");
            g.dirDirty = true;
        } else if (code == 5 && yes) { // 0x4FAE4C: connected -> leave the game and stay; else close and back
            if (g.connected) {
                g.connected = false;
                networkWidgets(fe);
                s.show("BTL1"), s.show("BTR1");
                refresh(fe);
            } else {
                closeService(fe);
                fe.gotoScreen("MATCHSEL");
            }
        } else if (code == 6 && yes) { // 0x4FB760: the ejected machine leaves; the box shows on every machine
            auto* ss = session(fe);
            const int n = ss ? int(ss->roster().size()) : 0;
            if (n > 1 && g.player > 0 && g.player < n) {
                auto& l = s.list("NAM2");
                if (g.player < l.size()) l.status[std::size_t(g.player)] = 0;
                if (!server(fe) && ss->machine() == g.player) {
                    refresh(fe); // service closed: Bye, the host drops this machine
                    g.dialog = -1;
                    fe.messageBox(str(fe, 0xA12), 0); // "You have been ejected from the game."
                    s.list("NAM2").reset();
                }
            }
            s.enable("EJCT", false), s.enable("EJTT", false);
            g.player = -1;
        } else if ((code == 1 || code == 9) && yes) fe.gotoScreen("MATCHSEL");
        return true;
    }
    default: return false;
    }
}

} // namespace

void registerMultiplayerScreens(Registry& r) { add(r, "MLTIPLYR", 0x4FBA58, multiplayer); }

} // namespace f99::ui
