// f99_net without game data: packet encode/decode (incl. malformed input), two/three in-process
// sessions over UDP loopback running a deterministic toy state, packet loss / duplication / reordering,
// the lockstep stall (FUN_0042E618 semantics), desync detection, discovery, chat and hang-up.
#include "check.hpp"
#include "f99/net/session.hpp"

#include <atomic>
#include <chrono>
#include <thread>

using namespace f99::net;

namespace {

std::uint64_t ms() {
    using namespace std::chrono;
    return std::uint64_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void protocol() {
    Packet p;
    p.machine = 1, p.session = 0xDEADBEEF;
    Sync s;
    s.ctlAck = 7;
    s.ctl.push_back({7, Ctl::Chat, {1, 'h', 'i'}});
    s.ack = 10, s.first = 12;
    s.ticks = {Frame{{0x20, 0x101}}, Frame{{0x40, 0}}};
    s.hashes = {{30, 0x0123456789ABCDEFull}};
    p.body = s;
    const auto bytes = encode(p);
    const auto d = decode(bytes);
    CHECK(d && d->machine == 1 && d->session == 0xDEADBEEF);
    const auto& ds = std::get<Sync>(d->body);
    CHECK(ds.ctlAck == 7 && ds.ctl.size() == 1 && ds.ctl[0].kind == Ctl::Chat && ds.ctl[0].data.size() == 3);
    CHECK(ds.ack == 10 && ds.first == 12 && ds.ticks.size() == 2 && ds.ticks[0][0][1] == 0x101 && ds.hashes[0].second == 0x0123456789ABCDEFull);

    p.body = Hello{42, "Machine Name", {0, 1}};
    auto h = decode(encode(p));
    CHECK(h && std::get<Hello>(h->body).machineName == "Machine Name" && std::get<Hello>(h->body).sides == Sides({0, 1}));
    p.body = Offer{5, 1, 2, true, "Game Name", "Host"};
    auto o = decode(encode(p));
    CHECK(o && std::get<Offer>(o->body).running && std::get<Offer>(o->body).gameName == "Game Name");
    for (auto b : {Packet{0, 0, Discover{9}}, Packet{0, 3, Welcome{9, 3}}, Packet{0, 3, Reject{9, 2}}}) {
        auto r = decode(encode(b));
        CHECK(r && r->body.index() == b.body.index());
    }

    // Untrusted input: every truncation, a bad magic, a bad version, a bad side and too many pads fail.
    for (std::size_t n = 0; n < bytes.size(); ++n) CHECK(!decode(std::span(bytes).first(n)));
    auto bad = bytes;
    bad[0] = 'X';
    CHECK(!decode(bad));
    bad = bytes;
    bad[4] = 99;
    CHECK(!decode(bad));
    auto withTrailing = bytes;
    withTrailing.push_back(0);
    CHECK(!decode(withTrailing));
    p.body = Hello{1, "x", {0, 1}};
    auto hb = encode(p);
    hb[hb.size() - 9] = 5; // last side = 5 (the u64 data hash follows)
    CHECK(!decode(hb));
    p.body = Sync{0, {}, 0, 0, {Frame{Record(kRecordWords + 1, 1)}}, {}}; // longer than a record
    CHECK(!decode(encode(p)));

    const std::vector<RosterEntry> roster{{"A", {0}}, {"B", {1, 0}}};
    auto rr = decodeRoster(encodeRoster(roster));
    CHECK(rr && rr->size() == 2 && (*rr)[1].sides == Sides({1, 0}));
    const auto cm = controllerMap(roster); // 0x466600 order: machine-major, device-minor
    CHECK(cm.size() == 3 && cm[1].machine == 1 && cm[1].slot == 0 && cm[1].side == 1 && cm[2].slot == 1 && cm[2].side == 0);
    auto di = decodeDesync(encodeDesync({90, 1, 5, 6}));
    CHECK(di && di->tick == 90 && di->peerHash == 6);
}

// Toy deterministic "simulation": folds every frame into a 64-bit state.
struct Toy {
    std::uint64_t state = 0xCBF29CE484222325ull;
    void step(const Frame& f) {
        for (const Record& r : f)
            for (std::uint32_t v : r) state = (state ^ v) * 0x100000001B3ull;
        state = (state ^ 0xFF) * 0x100000001B3ull;
    }
};

std::uint32_t padOf(int machine, std::uint32_t tick, int slot) { return (tick * 2654435761u >> (machine * 3 + slot)) & 0x3FFF; }

struct Peer {
    Transport& t;
    Session s;
    Toy toy;
    std::vector<std::uint64_t> hashes;
    bool corrupt = false; // report a wrong hash at tick 60
};

// Runs every peer until each has executed `ticks` ticks (or `limitMs` passes).
void run(std::vector<Peer*> peers, std::uint32_t ticks, std::uint64_t limitMs = 20000) {
    const std::uint64_t end = ms() + limitMs;
    auto finished = [&] {
        for (Peer* p : peers)
            if (p->s.executed() < ticks && p->s.state() == State::Running) return false;
        return true;
    };
    while (!finished() && ms() < end) {
        for (Peer* p : peers) {
            p->s.poll(ms());
            if (p->s.submitted() < ticks && p->s.canSubmit()) {
                Record r(kRecordWords);
                for (std::size_t k = 0; k < r.size(); ++k) r[k] = padOf(p->s.machine(), p->s.submitted(), int(k));
                p->s.submit(r);
            }
            while (auto f = p->s.nextFrame()) {
                const std::uint32_t t = p->s.executed() - 1;
                CHECK(f->size() == p->s.roster().size());
                for (std::size_t m = 0; m < f->size(); ++m) // every machine sees every machine's pads
                    for (std::size_t k = 0; k < (*f)[m].size(); ++k) CHECK((*f)[m][k] == padOf(int(m), t, int(k)));
                p->toy.step(*f);
                p->hashes.push_back(p->toy.state);
                p->s.reportHash(t, p->corrupt && t == 60 ? ~p->toy.state : p->toy.state);
            }
        }
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    // let the last acknowledgements through
    for (int i = 0; i < 50; ++i) {
        for (Peer* p : peers) p->s.poll(ms());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void connect(Peer& host, std::vector<Peer*> clients, int machines) {
    const std::uint64_t end = ms() + 5000;
    while (int(host.s.roster().size()) < machines && ms() < end) {
        host.s.poll(ms());
        for (Peer* c : clients) c->s.poll(ms());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(int(host.s.roster().size()) == machines);
    host.s.start({1, 2, 3});
    while (ms() < end) {
        host.s.poll(ms());
        bool all = true;
        for (Peer* c : clients) c->s.poll(ms()), all = all && c->s.state() == State::Running;
        if (all) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    for (Peer* c : clients) CHECK(c->s.state() == State::Running && c->s.setup() == std::vector<std::uint8_t>({1, 2, 3}));
    for (Peer* c : clients) CHECK(c->s.roster().size() == std::size_t(machines));
}

Addr loopback(const UdpTransport& t) { return *Addr::parse("127.0.0.1", t.port()); }

void twoPeers(double drop, double dup, double reorder) {
    UdpTransport ht(0), ct(0);
    LossyTransport hl(ht, drop, dup, reorder, 1), cl(ct, drop, dup, reorder, 2);
    SessionConfig cfg;
    cfg.machineName = "Host";
    Peer host{hl, Session(hl, cfg, {0}, nullptr, 0x1234), {}, {}};
    cfg.machineName = "Client";
    const Addr ha = loopback(ht);
    Peer client{cl, Session(cl, cfg, {1, 0}, &ha, 77), {}, {}};
    connect(host, {&client}, 2);
    CHECK(client.s.machine() == 1 && client.s.roster()[0].name == "Host" && client.s.roster()[1].name == "Client");
    run({&host, &client}, 600);
    CHECK(host.s.executed() == 600 && client.s.executed() == 600);
    CHECK(host.hashes == client.hashes);
    CHECK(host.s.state() == State::Running && client.s.state() == State::Running && !host.s.desync());
    std::fprintf(stderr, "loss %.2f dup %.2f reorder %.2f: host sent %zu, client sent %zu; dropped %zu/%zu, reordered %zu/%zu\n", drop, dup, reorder,
                 host.s.packetsSent, client.s.packetsSent, hl.dropped, cl.dropped, hl.reordered, cl.reordered);
    if (drop > 0) CHECK(hl.dropped > 0 && cl.dropped > 0 && hl.reordered > 0);

    // F9 chat both ways, then hang-up reaches the other machine.
    client.s.chat("hello");
    host.s.chat("hi");
    for (int i = 0; i < 2000; ++i) {
        host.s.poll(ms()), client.s.poll(ms());
        if (host.s.settled() && client.s.settled()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    auto hc = host.s.takeChat(), cc = client.s.takeChat();
    CHECK(hc.size() == 2 && cc.size() == 2);
    CHECK(hc[0].text == "hi" && hc[1].machine == 1 && hc[1].text == "hello");
    CHECK(cc[0].text == "hello" && cc[1].machine == 0 && cc[1].text == "hi");
    { // bulk file (0x1F / 0x21): several control chunks, reassembled in order, by tag
        std::vector<std::uint8_t> file(2500);
        for (std::size_t i = 0; i < file.size(); ++i) file[i] = std::uint8_t(i * 7);
        client.s.shareFile("x", {1}); // only the host sends files
        host.s.shareFile("game", file);
        std::optional<std::vector<std::uint8_t>> got;
        for (int i = 0; i < 5000 && !got; ++i) {
            host.s.poll(ms()), client.s.poll(ms());
            got = client.s.takeFile("game");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(got && *got == file && !client.s.takeFile("game") && !host.s.takeFile("x"));
    }
    if (drop > 0) return; // a Bye is repeated 3 times, not acknowledged: checked on the lossless link only
    host.s.hangUp(ms());
    for (int i = 0; i < 2000 && client.s.state() != State::Ended; ++i) {
        client.s.poll(ms());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(client.s.state() == State::Ended && client.s.endReason() == "host hung up");
}

void stallAndDesync() {
    UdpTransport ht(0), ct(0);
    SessionConfig cfg;
    Peer host{ht, Session(ht, cfg, {0}, nullptr, 9), {}, {}};
    const Addr ha = loopback(ht);
    Peer client{ct, Session(ct, cfg, {1}, &ha, 10), {}, {}};
    client.corrupt = true;
    connect(host, {&client}, 2);
    // Stall: without the client's records the host submits `lead` records and then stops; no frame runs.
    for (int i = 0; i < 20; ++i) {
        host.s.poll(ms());
        if (host.s.canSubmit()) {
            Record r(kRecordWords);
            for (std::size_t k = 0; k < r.size(); ++k) r[k] = padOf(0, host.s.submitted(), int(k));
            host.s.submit(r);
        }
    }
    CHECK(host.s.submitted() == 5 && !host.s.canSubmit() && !host.s.nextFrame() && host.s.executed() == 0);
    run({&host, &client}, 120);
    CHECK(host.s.state() == State::Desynced && host.s.desync() && host.s.desync()->tick == 60 && host.s.desync()->machine == 1);
    CHECK(client.s.state() == State::Desynced && client.s.desync() && client.s.desync()->tick == 60);
    CHECK(client.s.desync()->peerHash == ~client.s.desync()->hostHash);
}

void threeMachinesAndDiscovery() {
    UdpTransport ht(0), at(0), bt(0), dt(0);
    SessionConfig cfg;
    cfg.maxMachines = 3, cfg.gameName = "Net Cup";
    Peer host{ht, Session(ht, cfg, {0, 1}, nullptr, 50), {}, {}};
    std::atomic<bool> stop = false;
    std::thread answer([&] { // the host answers Discover from its poll loop
        while (!stop) host.s.poll(ms()), std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    const auto found = discover(dt, ht.port(), 300);
    stop = true;
    answer.join();
    bool seen = false;
    for (const auto& g : found) seen = seen || (g.session == 50 && g.offer.gameName == "Net Cup" && g.offer.machines == 1 && g.offer.maxMachines == 3);
    CHECK(seen);
    const Addr ha = loopback(ht);
    Peer a{at, Session(at, cfg, {1}, &ha, 51), {}, {}}, b{bt, Session(bt, cfg, {0}, &ha, 52), {}, {}};
    connect(host, {&a, &b}, 3);
    CHECK(controllerMap(host.s.roster()).size() == 4);
    run({&host, &a, &b}, 300);
    CHECK(host.hashes.size() == 300 && host.hashes == a.hashes && host.hashes == b.hashes);
    // A fourth machine is turned away (game running).
    UdpTransport xt(0);
    Session late(xt, cfg, {0}, &ha, 53);
    for (int i = 0; i < 1000 && late.state() == State::Joining; ++i) {
        late.poll(ms()), host.s.poll(ms());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(late.state() == State::Ended && late.endReason() == "game already started");
}

// MLTIPLYR lobby: the browser finds the game by unicast, event words reach every machine (the sender too), a
// machine that hangs up in the lobby is dropped and the later machines are renumbered (Assign before the roster).
void lobby() {
    UdpTransport ht(0), at(0), bt(0), dt(0);
    SessionConfig cfg;
    cfg.maxMachines = 8, cfg.gameName = "Lobby";
    Session host(ht, cfg, {0}, nullptr, 70);
    Browser br(dt, 1, {loopback(ht)}); // port 1: nothing listens on the broadcast; the unicast address answers
    br.refresh();
    for (int i = 0; i < 300 && br.games().empty(); ++i) {
        host.poll(ms()), br.poll();
        if (i % 50 == 49) br.refresh();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(br.games().size() == 1 && br.games()[0].session == 70 && br.games()[0].offer.gameName == "Lobby");
    const Addr ha = loopback(ht);
    Session a(at, cfg, {1}, &ha, 71), b(bt, cfg, {1}, &ha, 72);
    auto pump = [&](auto done) {
        for (int i = 0; i < 3000 && !done(); ++i) {
            host.poll(ms()), a.poll(ms()), b.poll(ms());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    pump([&] { return host.roster().size() == 3 && a.roster().size() == 3 && b.roster().size() == 3; });
    CHECK(a.machine() == 1 && b.machine() == 2);
    b.event(0x30001);
    std::vector<std::uint32_t> eh, ea, eb;
    pump([&] {
        for (auto w : host.takeEvents()) eh.push_back(w);
        for (auto w : a.takeEvents()) ea.push_back(w);
        for (auto w : b.takeEvents()) eb.push_back(w);
        return !eh.empty() && !ea.empty() && !eb.empty();
    });
    CHECK(eh == std::vector<std::uint32_t>{0x30001} && ea == eh && eb == eh);
    a.hangUp(ms()); // machine 1 leaves: b becomes machine 1
    pump([&] { return host.roster().size() == 2 && b.machine() == 1 && b.roster().size() == 2; });
    CHECK(host.state() == State::Lobby && b.state() == State::Lobby && b.machine() == 1 && host.roster().size() == 2);
    host.start({9});
    pump([&] { return b.state() == State::Running; });
    CHECK(b.state() == State::Running && b.roster().size() == 2);
}

} // namespace

int main() {
    protocol();
    twoPeers(0, 0, 0);
    twoPeers(0.3, 0.1, 0.2);
    stallAndDesync();
    threeMachinesAndDiscovery();
    lobby();
    std::puts("test_net: ok");
    return 0;
}
