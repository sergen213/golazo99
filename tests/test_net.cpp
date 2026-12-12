// f99_net without game data: packet encode/decode (incl. malformed input), two/three in-process
// sessions over UDP loopback running a deterministic toy state, packet loss / duplication / reordering,
// the lockstep stall (FUN_0042E618 semantics), desync detection, discovery, chat and hang-up.
#include "check.hpp"
#include "f99/net/p2p.hpp"
#include "f99/net/session.hpp"

#include "sock.hpp" // net/src: the portable socket subset (POSIX / Winsock)

#include <mutex>

#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <random>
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
    s.ctl.push_back({8, Ctl::Hash, encodeHash({30, 0x0123456789ABCDEFull, {1, 42}})});
    p.body = s;
    const auto bytes = encode(p);
    const auto d = decode(bytes);
    CHECK(d && d->machine == 1 && d->session == 0xDEADBEEF);
    const auto& ds = std::get<Sync>(d->body);
    CHECK(ds.ctlAck == 7 && ds.ctl.size() == 2 && ds.ctl[0].kind == Ctl::Chat && ds.ctl[0].data.size() == 3);
    CHECK(ds.ack == 10 && ds.first == 12 && ds.ticks.size() == 2 && ds.ticks[0][0][1] == 0x101);
    const auto hash = decodeHash(ds.ctl[1].data);
    CHECK(hash && hash->tick == 30 && hash->value == 0x0123456789ABCDEFull && hash->groups[1] == 42);

    // Fuzz the whole datagram, including both length-prefixed sections.
    // A mutation can be a valid different command; it must survive forwarding.
    auto mutated = bytes;
    for (auto& byte : mutated) {
        for (unsigned mask = 1; mask < 256; mask <<= 1) {
            byte ^= std::uint8_t(mask);
            if (auto packet = decode(mutated)) {
                const auto canonical = encode(*packet);
                const auto forwarded = decode(canonical);
                CHECK(forwarded && encode(*forwarded) == canonical);
                CHECK(forwarded->session == packet->session && forwarded->machine == packet->machine);
                CHECK(forwarded->body.index() == packet->body.index());
            }
            byte ^= std::uint8_t(mask);
        }
    }

    p.body = Hello{42, "Machine Name", {0, 1}, 7, 0xFEDCBA9876543210ull};
    auto h = decode(encode(p));
    CHECK(h && std::get<Hello>(h->body).machineName == "Machine Name" &&
          std::get<Hello>(h->body).sides == Sides({0, 1}));
    CHECK(std::get<Hello>(h->body).dataHash == 7 && std::get<Hello>(h->body).key == 0xFEDCBA9876543210ull);
    p.body = Offer{5, 1, 2, true, "Game Name", "Host", 0x1122334455667788ull};
    auto o = decode(encode(p));
    CHECK(o && std::get<Offer>(o->body).running && std::get<Offer>(o->body).gameName == "Game Name" &&
          std::get<Offer>(o->body).key == 0x1122334455667788ull);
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
    hb[hb.size() - 21] = 5; // last side = 5 (data hash, key and simulation version follow)
    CHECK(!decode(hb));
    p.body = Sync{0, {}, 0, 0, {Frame{Record(kRecordWords + 1, 1)}}}; // longer than a record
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
    bool corrupt = false; // disagree for just one tick between the old one-second checks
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
                const bool divergent = p->corrupt && t == 61;
                p->s.reportHash(t, divergent ? ~p->toy.state : p->toy.state, {0, std::uint32_t(divergent)});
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
    CHECK(host.s.submitted() == std::uint32_t(cfg.lead) && !host.s.canSubmit() && !host.s.nextFrame() &&
          host.s.executed() == 0);
    run({&host, &client}, 120);
    CHECK(host.s.state() == State::Desynced && host.s.desync() && host.s.desync()->tick == 61 && host.s.desync()->machine == 1);
    CHECK(client.s.state() == State::Desynced && client.s.desync() && client.s.desync()->tick == 61 && client.s.desync()->group == 1);
    CHECK(client.s.desync()->peerHash == ~client.s.desync()->hostHash);
}

void interruptedMatch() {
    UdpTransport ht(0), ct(0);
    SessionConfig cfg;
    Peer host{ht, Session(ht, cfg, {0}, nullptr, 9), {}, {}};
    const Addr ha = loopback(ht);
    Peer client{ct, Session(ct, cfg, {1}, &ha, 10), {}, {}};
    connect(host, {&client}, 2);
    const auto now = ms();
    host.s.poll(now);
    host.s.poll(now + cfg.timeoutMs + 1); // the client stops servicing UDP
    CHECK(host.s.state() == State::Ended && host.s.lostMachine() == 1);
    CHECK(!host.s.canSubmit() && !host.s.nextFrame());
}

void incompatibleSetup() {
    UdpTransport ht(0), ct(0);
    SessionConfig cfg;
    Peer host{ht, Session(ht, cfg, {0}, nullptr, 9), {}, {}};
    const Addr ha = loopback(ht);
    cfg.key = host.s.key();
    auto other = cfg;
    ++other.simVersion;
    Session incompatible(ct, other, {1}, &ha, 11);
    for (int i = 0; i < 1000 && incompatible.state() == State::Joining; ++i) incompatible.poll(ms()), host.s.poll(ms());
    CHECK(incompatible.state() == State::Ended && incompatible.endReason().find("simulation version") != std::string::npos);
    CHECK(host.s.roster().size() == 1);
    Peer client{ct, Session(ct, cfg, {1}, &ha, 12), {}, {}};
    connect(host, {&client}, 2);
    client.s.enterBarrier(17);
    client.s.poll(ms());
    host.s.poll(ms()); // a client can finish loading before the host
    host.s.enterBarrier(18);
    for (int i = 0; i < 1000 && client.s.state() == State::Running; ++i) host.s.poll(ms()), client.s.poll(ms());
    CHECK(host.s.state() == State::Ended && client.s.state() == State::Ended);
    CHECK(!host.s.barrierPassed() && !client.s.barrierPassed());
    CHECK(host.s.endReason().find("physics") != std::string::npos && client.s.endReason() == host.s.endReason());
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

// Latency / jitter / loss on a virtual clock: outgoing datagrams wait base ± jitter ms (uniform), `loss` are dropped.
struct DelayLink final : Transport {
    DelayLink(Transport& inner, const std::uint64_t& now, double base, double jitter, double loss, std::uint32_t seed)
        : inner_(inner), now_(now), base_(base), jitter_(jitter), loss_(loss), rng_(seed) {}
    void send(const Addr& to, std::span<const std::uint8_t> data) override {
        std::uniform_real_distribution<double> u(0, 1);
        if (u(rng_) < loss_) return;
        const double d = std::max(0.0, base_ + (u(rng_) * 2 - 1) * jitter_);
        q_.emplace(now_ + std::uint64_t(std::lround(d)),
                   std::pair{to, std::vector<std::uint8_t>(data.begin(), data.end())});
    }
    std::optional<std::pair<Addr, std::vector<std::uint8_t>>> recv() override { return inner_.recv(); }
    void pump() {
        for (; !q_.empty() && q_.begin()->first <= now_; q_.erase(q_.begin()))
            inner_.send(q_.begin()->second.first, q_.begin()->second.second);
    }

  private:
    Transport& inner_;
    const std::uint64_t& now_;
    double base_, jitter_, loss_;
    std::mt19937 rng_;
    std::multimap<std::uint64_t, std::pair<Addr, std::vector<std::uint8_t>>> q_;
};

struct Smoothness {
    std::size_t frames = 0, hitches = 0, backwards = 0, late = 0;
    int delay = 0;
};

// Two machines rendering at 60 Hz (virtual clock, 1 ms steps) play `ticks` ticks over UDP loopback through DelayLink.
// Per render frame the shown sim time is executed + alpha; a frame whose step differs from the wall time step by more
// than a quarter tick is a hitch, one that goes back is a backwards step. paced = net::Pacer, else the 0.8.1 match loop
// (one record per clock tick, every arrived frame runs at once, alpha from the local clock).
Smoothness smoothness(double base, double jitter, double loss, bool paced, std::uint32_t ticks, std::uint32_t seed,
                      bool fastClient = false) {
    std::uint64_t now = ms();
    UdpTransport ht(0), ct(0);
    DelayLink hl(ht, now, base, jitter, loss, seed), cl(ct, now, base, jitter, loss, seed + 1);
    SessionConfig cfg;
    Session host(hl, cfg, {0}, nullptr, 0x5151);
    const Addr ha = loopback(ht);
    Session client(cl, cfg, {1}, &ha, 0x5252);
    const std::uint64_t limit = now + 120'000;
    auto tick = [&] { ++now, hl.pump(), cl.pump(); };
    while (host.roster().size() < 2 && now < limit) host.poll(now), client.poll(now), tick();
    host.start({1});
    while (client.state() != State::Running && now < limit) host.poll(now), client.poll(now), tick();
    struct M {
        Session& s;
        std::uint64_t phase;
        Toy toy{};
        Pacer pacer{};
        std::uint64_t acc = 0, last = 0, next = 0; // 30 Hz clock: ms * 30
        int frame = 0;
        bool started = false;
        double shown = -1;
        std::uint64_t hashAt = 0;
    } ms_[2] = {{host, 0}, {client, 7}};
    host.enterBarrier(), client.enterBarrier();
    Smoothness out;
    for (; (host.executed() < ticks || client.executed() < ticks) && now < limit; tick()) {
        for (M& m : ms_) {
            if (!m.started) { // netBarrier: polled every ms until released, then the clock starts
                m.s.poll(now);
                if (m.s.barrierPassed()) m.started = true, m.last = now, m.next = now + m.phase;
                continue;
            }
            if (now < m.next) continue;
            ++m.frame;
            m.next += fastClient && !m.s.isHost() ? 5 : (m.frame % 3 ? 17 : 16); // 200 vs 60 Hz
            const std::uint64_t dt = now - m.last;
            m.last = now, m.acc += dt * 30;
            const int due = int(m.acc / 1000);
            m.acc %= 1000;
            auto sample = [&] {
                Record r(kRecordWords);
                r[kPadWord] = padOf(m.s.machine(), m.s.submitted(), 0);
                return r;
            };
            auto run = [&](const Frame& f) {
                m.toy.step(f);
                const std::uint32_t t = m.s.executed() - 1;
                m.s.reportHash(t, m.toy.state);
                if (t + 1 == ticks) m.hashAt = m.toy.state;
            };
            double alpha = double(m.acc) / 1000;
            if (paced) {
                m.pacer.step(m.s, due, now, sample, run);
                if (m.pacer.resync()) m.acc = 0, alpha = 0;
                if (m.pacer.late()) alpha = 1, ++out.late;
            } else {
                m.s.poll(now);
                for (int k = 0; k < std::max(due, 1); ++k) {
                    if (due && m.s.canSubmit()) m.s.submit(sample()), m.s.poll(now);
                    while (auto f = m.s.nextFrame()) run(*f);
                }
            }
            const double shown = double(m.s.executed()) + alpha;
            if (m.s.executed() > 60 && m.shown >= 0) {
                const double d = shown - m.shown;
                ++out.frames;
                out.backwards += d < -1e-6;
                out.hitches += std::abs(d - double(dt) * 0.03) > 0.25;
            }
            m.shown = shown;
        }
    }
    CHECK(host.executed() >= ticks && client.executed() >= ticks && host.state() == State::Running &&
          client.state() == State::Running);
    CHECK(ms_[0].hashAt == ms_[1].hashAt && ms_[0].hashAt != 0); // the timing never changes what runs
    out.delay = std::max(ms_[0].pacer.delay(), ms_[1].pacer.delay());
    std::fprintf(
        stderr,
        "%-6s %4.0f ms ± %2.0f ms, %.0f%% loss: %zu frames, %zu hitches (%.1f%%), %zu backwards, %zu late, delay %d\n",
        paced ? "paced" : "0.8.1", base, jitter, loss * 100, out.frames, out.hitches,
        100.0 * double(out.hitches) / double(out.frames), out.backwards, out.late, paced ? out.delay : 0);
    return out;
}

void pacing() {
    // The common tick hash is checked inside smoothness, independent of either render clock.
    CHECK(smoothness(16, 4, 0.02, true, 300, 17, true).backwards == 0);
    for (const auto& [base, jitter, loss] : {std::tuple{1.0, 2.0, 0.0}, std::tuple{60.0, 20.0, 0.02}}) {
        const Smoothness before = smoothness(base, jitter, loss, false, 900, 5);
        const Smoothness after = smoothness(base, jitter, loss, true, 900, 5);
        CHECK(after.backwards == 0);
        CHECK(after.hitches * 4 < before.hitches + 4);
        CHECK(after.hitches * 100 <
              after.frames * (base < 10 ? 1 : 5)); // LAN: under 1 % of frames, internet: under 5 %
    }
}

// Every hosted game draws its own random key: a joiner presenting another game's key is refused, the right key gets
// in, and a joiner without a key learns it only from a host on this network (loopback here); a local Discover gets it.
void keys() {
    UdpTransport ht(0), ot(0), wt(0), rt(0), nt(0), dt(0);
    SessionConfig cfg;
    cfg.maxMachines = 3;
    Session host(ht, cfg, {0}, nullptr, 80), other(ot, cfg, {0}, nullptr, 81);
    CHECK(host.key() != 0 && other.key() != 0 && host.key() != other.key());
    const Addr ha = loopback(ht);
    SessionConfig wrong = cfg, right = cfg;
    wrong.key = other.key(), right.key = host.key();
    Session w(wt, wrong, {1}, &ha, 82), r(rt, right, {1}, &ha, 83), n(nt, cfg, {1}, &ha, 84);
    dt.send(ha, encode(Packet{kNoMachine, 0, Discover{5}}));
    std::optional<Packet> offer;
    for (int i = 0; i < 3000 && (w.state() == State::Joining || r.state() == State::Joining ||
                                 n.state() == State::Joining || !offer);
         ++i) {
        host.poll(ms()), w.poll(ms()), r.poll(ms()), n.poll(ms());
        if (auto d = dt.recv()) offer = decode(d->second);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(offer && std::holds_alternative<Offer>(offer->body) && std::get<Offer>(offer->body).key == host.key());
    CHECK(w.state() == State::Ended && w.endReason() == "wrong or expired join code");
    CHECK(r.state() == State::Lobby && n.state() == State::Lobby && n.key() == host.key() && host.roster().size() == 3);
}

} // namespace

// Internet play helpers (net/p2p.hpp): join codes, STUN, UPnP text parsing, STUN set aside by the transport.
void p2p() {
    // Join codes: round trip, the documented form, lenient reading, typo and old-code rejection, fresh keys.
    const std::uint64_t k = 0x0123456789ABCDEFull;
    for (auto [ip, port] :
         {std::pair{0x7F000001u, std::uint16_t(1106)}, {0xC0A80201u, 65535}, {0xFFFFFFFFu, 1}, {0x01020304u, 5000}}) {
        const std::string c = encodeJoinCode({ip, port, k});
        CHECK(c.size() == 27 && c[6] == '-' && c[13] == '-' && c[20] == '-');
        const auto d = decodeJoinCode(c);
        CHECK(d && d->ipv4 == ip && d->port == port && d->key == k);
    }
    const std::string code = encodeJoinCode({0x7F000001u, 1106, k});
    std::string sloppy = code; // lower case, spaces for dashes, O for 0 and L for 1
    for (auto& ch : sloppy) ch = ch == '-' ? ' ' : ch == '0' ? 'o' : ch == '1' ? 'l' : char(std::tolower(ch));
    CHECK(decodeJoinCode(sloppy) && decodeJoinCode(sloppy)->key == k);
    int typos = 0;
    for (std::size_t i = 0; i < code.size(); ++i) // the CRC-8 catches every one-symbol mistake
        for (char s : std::string_view("0123456789ABCDEFGHJKMNPQRSTVWXYZ"))
            if (code[i] != '-' && s != code[i]) {
                std::string m = code;
                m[i] = s;
                typos += !decodeJoinCode(m);
            }
    CHECK(typos == 24 * 31);
    CHECK(!decodeJoinCode(code.substr(0, 26)) && !decodeJoinCode(code + "0")); // short, long
    CHECK(!decodeJoinCode(code.substr(0, 26) + "U"));                          // U is not a Crockford symbol
    CHECK(!decodeJoinCode("3Z000-0212J"));                                     // an old address-only code
    CHECK(!decodeJoinCode(encodeJoinCode({0x7F000001u, 1106, 0})) && !decodeJoinCode(encodeJoinCode({0, 1106, k})) &&
          !decodeJoinCode(encodeJoinCode({0x7F000001u, 0, k})));
    const std::uint64_t k1 = randomKey(), k2 = randomKey();
    CHECK(k1 && k2 && k1 != k2);
    auto t = parseJoinTarget(" " + code + " ", 1);
    CHECK(t && t->addr.str() == "127.0.0.1:1106" && t->key == k && joinText(t->addr, k) == code);
    t = parseJoinTarget("127.0.0.1:2000", 1106);
    CHECK(t && t->addr.port() == 2000 && t->key == 0);
    t = parseJoinTarget("[::1]", 1106);
    CHECK(t && t->addr.port() == 1106 && t->key == 0);
    const std::string v6 = joinText(t->addr, k);
    CHECK(v6 == "[::1]:1106/" + encodeJoinKey(k) && encodeJoinKey(k).size() == 13);
    t = parseJoinTarget(v6, 1);
    CHECK(t && t->addr.port() == 1106 && t->key == k);
    CHECK(!parseJoinTarget("127.0.0.1/ABC", 1106) && !parseJoinTarget("", 1106));
    for (const char* a : {"192.168.2.2", "10.1.2.3", "172.16.0.1", "127.0.0.1", "169.254.1.1", "[::1]", "[fe80::1]",
                          "[fd00::1]", "[::ffff:192.168.1.1]"})
        CHECK(isLocal(*Addr::parse(a, 1)));
    for (const char* a : {"74.171.0.190", "172.32.0.1", "100.64.0.1", "[2001:db8::1]", "[::ffff:8.8.8.8]"})
        CHECK(!isLocal(*Addr::parse(a, 1)));

    // STUN: request bytes, constructed Binding success responses (RFC 5389 section 15.2 / RFC 5769 style).
    const StunTxn txn = {0xB7, 0xE7, 0xA7, 0x01, 0xBC, 0x34, 0xD6, 0x86, 0xFA, 0x87, 0xDF, 0xAE};
    const auto req = stunRequest(txn);
    CHECK(req.size() == 20 && req[0] == 0 && req[1] == 1 && req[4] == 0x21 && req[7] == 0x42 && isStun(req));
    CHECK(!isStun(encode(Packet{})) && !isStun(std::vector<std::uint8_t>(20, 0)));
    auto response = [&](std::vector<std::uint8_t> attrs) {
        std::vector<std::uint8_t> m = {0x01, 0x01, std::uint8_t(attrs.size() >> 8), std::uint8_t(attrs.size()), 0x21, 0x12, 0xA4, 0x42};
        m.insert(m.end(), txn.begin(), txn.end());
        m.insert(m.end(), attrs.begin(), attrs.end());
        return m;
    };
    // 192.0.2.1:32853 (RFC 5769 2.2): XOR port 0xA147, XOR address 0xE112A643; preceded by a SOFTWARE attribute (padded).
    auto r4 = response({0x80, 0x22, 0x00, 0x03, 'a', 'b', 'c', 0x00, 0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0xA1, 0x47, 0xE1, 0x12, 0xA6, 0x43});
    auto a4 = stunMappedAddress(r4, txn);
    CHECK(a4 && a4->str() == "192.0.2.1:32853");
    StunTxn other = txn;
    other[0] ^= 1;
    CHECK(!stunMappedAddress(r4, other)); // another transaction
    r4[2] ^= 4;
    CHECK(!isStun(r4) && !stunMappedAddress(r4, txn)); // length mismatch
    // 2001:db8:1234:5678:11:2233:4455:6677 port 32853 (RFC 5769 2.3).
    const std::vector<std::uint8_t> x6 = {0x01, 0x13, 0xA9, 0xFA, 0xA5, 0xD3, 0xF1, 0x79, 0xBC, 0x25, 0xF4, 0xB5, 0xBE, 0xD2, 0xB9, 0xD9};
    std::vector<std::uint8_t> attr6 = {0x00, 0x20, 0x00, 0x14, 0x00, 0x02, 0xA1, 0x47};
    attr6.insert(attr6.end(), x6.begin(), x6.end());
    auto a6 = stunMappedAddress(response(attr6), txn);
    CHECK(a6 && a6->str() == "[2001:db8:1234:5678:11:2233:4455:6677]:32853");
    CHECK(!stunMappedAddress(response({0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0xA1}), txn)); // truncated attribute
    // The transport sets STUN aside: the game never sees it, takeStun() does.
    {
        UdpTransport a(0), b(0);
        auto to = Addr::parse("127.0.0.1", b.port());
        a.send(*to, response({0x00, 0x20, 0x00, 0x08, 0x00, 0x01, 0xA1, 0x47, 0xE1, 0x12, 0xA6, 0x43}));
        a.send(*to, encode(Packet{}));
        std::optional<std::pair<Addr, std::vector<std::uint8_t>>> game;
        for (int i = 0; i < 200 && !game; ++i) game = b.recv(), std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(game && !isStun(game->second));
        auto st = b.takeStun();
        CHECK(st && stunMappedAddress(st->second, txn) && !b.takeStun());
    }

    // UPnP: SSDP answer, device description (relative and absolute controlURL, URLBase), SOAP answers.
    CHECK(ssdpSearch("ssdp:all").starts_with("M-SEARCH * HTTP/1.1\r\n") && ssdpSearch("x").find("ST: x\r\n") != std::string::npos);
    CHECK(ssdpLocation("HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
                       "location:  http://192.168.1.1:5000/rootDesc.xml \r\n\r\n") == "http://192.168.1.1:5000/rootDesc.xml");
    CHECK(!ssdpLocation("NOTIFY * HTTP/1.1\r\nLOCATION: http://x/\r\n\r\n"));
    const std::string desc = R"(<?xml version="1.0"?><root xmlns="urn:schemas-upnp-org:device-1-0"><device><serviceList>
<service><serviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType><controlURL>/ctl/L3F</controlURL></service>
</serviceList><deviceList><device><deviceList><device><serviceList>
<service><serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1</serviceType><controlURL>/ctl/PPP</controlURL></service>
<service>
  <serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>
  <serviceId>urn:upnp-org:serviceId:WANIPConn1</serviceId>
  <controlURL>ctl/IPConn?a=1&amp;b=2</controlURL>
</service></serviceList></device></deviceList></device></deviceList></device></root>)";
    auto svc = igdService(desc, "http://192.168.1.1:5000/desc/rootDesc.xml");
    CHECK(svc && svc->serviceType == "urn:schemas-upnp-org:service:WANIPConnection:1" && svc->controlUrl == "http://192.168.1.1:5000/desc/ctl/IPConn?a=1&b=2");
    auto ppp = igdService("<root><URLBase>http://10.0.0.1:49000</URLBase><service><serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1"
                          "</serviceType><controlURL>/upnp/control/wanpppconn1</controlURL></service></root>",
                          "http://10.0.0.1:49000/igddesc.xml");
    CHECK(ppp && ppp->controlUrl == "http://10.0.0.1:49000/upnp/control/wanpppconn1");
    CHECK(!igdService("<root><service><serviceType>urn:x:service:Other:1</serviceType><controlURL>/a</controlURL></service></root>", "http://1.2.3.4/"));
    auto u = parseHttpUrl("http://[fe80::1]:8080/x/y.xml");
    CHECK(u && u->host == "fe80::1" && u->port == "8080" && u->path == "/x/y.xml");
    CHECK(parseHttpUrl("http://router")->port == "80" && !parseHttpUrl("https://router/") && !parseHttpUrl("http://h:p/"));
    const std::string body = soapBody("urn:schemas-upnp-org:service:WANIPConnection:1", "AddPortMapping", {{"NewExternalPort", "1106"}, {"NewProtocol", "UDP"}});
    CHECK(body.find("<u:AddPortMapping xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\"><NewExternalPort>1106</NewExternalPort>"
                    "<NewProtocol>UDP</NewProtocol></u:AddPortMapping>") != std::string::npos);
    const std::string ok = "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\n\r\n<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"x\"><s:Body>"
                           "<u:GetExternalIPAddressResponse xmlns:u=\"y\"><NewExternalIPAddress>203.0.113.7</NewExternalIPAddress>"
                           "</u:GetExternalIPAddressResponse></s:Body></s:Envelope>";
    CHECK(httpStatus(ok) == 200 && xmlText(httpBody(ok), "NewExternalIPAddress") == "203.0.113.7");
    const std::string fault = "HTTP/1.1 500 Internal Server Error\r\n\r\n<s:Envelope><s:Body><s:Fault><detail><UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\">"
                              "<errorCode>718</errorCode><errorDescription>ConflictInMappingEntry</errorDescription></UPnPError></detail></s:Fault></s:Body></s:Envelope>";
    CHECK(httpStatus(fault) == 500 && xmlText(httpBody(fault), "errorCode") == "718" && xmlText(fault, "Fault") == "");
    CHECK(xmlText("<a:Body><b:Val>1</b:Val></a:Body>", "Val") == "1" && !xmlText("<ValX>1</ValX>", "Val") && httpStatus("garbage") == 0);
}

// P2pHost end to end on loopback: a fake IGD (HTTP description + SOAP control) and a fake STUN server answering on a
// second UdpTransport. The real request / response code runs: AddPortMapping with a finite lease, GetExternalIPAddress,
// the Binding exchange over the game's socket, DeletePortMapping when the host goes. `v2`: an IGD:2-only router with a
// chunked description that refuses lease 0 and AddPortMapping, and whose AddAnyPortMapping reserves port 50123.
void p2pHostLoopback(bool v2) {
    const sock::Handle ls = sock::open(AF_INET, SOCK_STREAM);
    sockaddr_in la{};
    la.sin_family = AF_INET, la.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(bind(ls, reinterpret_cast<sockaddr*>(&la), sizeof la) == 0 && listen(ls, 8) == 0);
    SockLen ll = sizeof la;
    getsockname(ls, reinterpret_cast<sockaddr*>(&la), &ll);
    const int igdPort = ntohs(la.sin_port);
    std::mutex m;
    std::vector<std::string> requests;
    std::atomic<bool> stop{false};
    std::thread igd([&] {
        while (!stop) {
            if (sock::wait(ls, false, 50) <= 0) continue;
            const sock::Handle c = accept(ls, nullptr, nullptr);
            if (c == sock::kInvalid) continue;
            std::string req;
            char buf[4096];
            for (;;) { // headers, then Content-Length bytes of body
                if (sock::wait(c, false, 2000) <= 0) break; // accepted sockets are non-blocking on Windows
                const auto n = recv(c, buf, sizeof buf, 0);
                if (n <= 0) break;
                req.append(buf, std::size_t(n));
                const auto h = req.find("\r\n\r\n");
                if (h == std::string::npos) continue;
                const auto cl = req.find("Content-Length: ");
                if (cl == std::string::npos || req.size() >= h + 4 + std::stoul(req.substr(cl + 16))) break;
            }
            std::string body;
            const std::string svcType = std::format("urn:schemas-upnp-org:service:WANIPConnection:{}", v2 ? 2 : 1);
            int status = 200;
            if (req.starts_with("GET /desc.xml"))
                body = "<root><device><serviceList><service><serviceType>" + svcType + "</serviceType>"
                       "<controlURL>/ctl</controlURL></service></serviceList></device></root>";
            else if (req.find("#GetExternalIPAddress") != std::string::npos)
                body = "<s:Envelope><s:Body><u:GetExternalIPAddressResponse><NewExternalIPAddress>203.0.113.9</NewExternalIPAddress>"
                       "</u:GetExternalIPAddressResponse></s:Body></s:Envelope>";
            else if (v2 && (req.find("<NewLeaseDuration>0<") != std::string::npos || req.find("#AddPortMapping") != std::string::npos))
                status = 500, body = "<s:Envelope><s:Body><s:Fault><detail><UPnPError><errorCode>402</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>";
            else if (v2 && req.find("#AddAnyPortMapping") != std::string::npos)
                body = "<s:Envelope><s:Body><u:AddAnyPortMappingResponse><NewReservedPort>50123</NewReservedPort></u:AddAnyPortMappingResponse></s:Body></s:Envelope>";
            else body = "<s:Envelope><s:Body/></s:Envelope>";
            std::string resp;
            if (v2 && req.starts_with("GET")) // chunked, split inside a tag
                resp = std::format("HTTP/1.1 200 OK\r\nTransfer-Encoding: Chunked\r\n\r\n{:x}\r\n{}\r\n{:x}\r\n{}\r\n0\r\n\r\n", 40, body.substr(0, 40),
                                   body.size() - 40, body.substr(40));
            else resp = std::format("HTTP/1.1 {} X\r\nContent-Length: {}\r\n\r\n{}", status, body.size(), body);
            send(c, resp.data(), int(resp.size()), sock::kNoSignal);
            sock::close(c);
            std::lock_guard l(m);
            requests.push_back(req);
        }
    });
    UdpTransport game(0), stun(0);
    {
        P2pConfig cfg;
        cfg.stunServers = {std::format("127.0.0.1:{}", stun.port())};
        cfg.igdDescription = std::format("http://127.0.0.1:{}/desc.xml", igdPort);
        P2pHost host(game, cfg);
        const std::uint64_t until = ms() + 8000;
        for (;;) {
            while (game.recv() || stun.recv()) {} // STUN is set aside by recv() (the lobby's session / browser poll it)
            host.poll(ms());
            while (auto q = stun.takeStun()) { // Binding success: XOR-MAPPED-ADDRESS 198.51.100.4:4242
                CHECK(q->second.size() == 20 && q->second[1] == 1);
                std::vector<std::uint8_t> r = {0x01, 0x01, 0x00, 0x0C, 0x21, 0x12, 0xA4, 0x42};
                r.insert(r.end(), q->second.begin() + 8, q->second.end());
                const std::uint16_t xp = 4242 ^ 0x2112;
                const std::uint8_t ip[4] = {198, 51, 100, 4};
                r.insert(r.end(), {0x00, 0x20, 0x00, 0x08, 0x00, 0x01, std::uint8_t(xp >> 8), std::uint8_t(xp)});
                for (int i = 0; i < 4; ++i) r.push_back(std::uint8_t(ip[i] ^ std::array<std::uint8_t, 4>{0x21, 0x12, 0xA4, 0x42}[std::size_t(i)]));
                stun.send(q->first, r);
            }
            const auto i = host.info();
            if (i.upnp != P2pHost::Upnp::Searching && i.stunDone) break;
            CHECK(ms() < until);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        const auto i = host.info();
        CHECK(i.upnp == P2pHost::Upnp::Mapped && i.routerIp == "203.0.113.9" && i.mappedPort == (v2 ? 50123 : game.port()));
        CHECK(i.public4 && i.public4->str() == "198.51.100.4:4242");
        const auto r4 = host.reachable4(); // the mapped port replaces the STUN one
        CHECK(r4 && r4->str() == std::format("198.51.100.4:{}", i.mappedPort) &&
              joinText(*r4, 7) == encodeJoinCode({0xC6336404u, i.mappedPort, 7}));
        std::lock_guard l(m);
        CHECK(requests.size() == 3 && requests[1].find(v2 ? "WANIPConnection:2#AddAnyPortMapping" : "WANIPConnection:1#AddPortMapping") != std::string::npos);
        CHECK(requests[1].find(std::format("<NewExternalPort>{0}</NewExternalPort><NewProtocol>UDP</NewProtocol><NewInternalPort>{0}</NewInternalPort>"
                                           "<NewInternalClient>127.0.0.1</NewInternalClient>", game.port())) != std::string::npos);
        CHECK(requests[1].find("<NewLeaseDuration>7200</NewLeaseDuration>") != std::string::npos);
    }
    stop = true;
    igd.join();
    sock::close(ls);
    CHECK(requests.size() == 4 && requests[3].find("#DeletePortMapping") != std::string::npos &&
          requests[3].find(std::format("<NewExternalPort>{}</NewExternalPort>", v2 ? 50123 : game.port())) != std::string::npos);
}

// PCP / NAT-PMP wire formats (RFC 6887 / RFC 6886).
void pmpCodec() {
    const PcpNonce nonce{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const auto q = pcpMapRequest(nonce, 0xC0A80117u, 1106, 7200); // from 192.168.1.23
    CHECK(q.size() == 60 && q[0] == 2 && q[1] == 1 && q[6] == 0x1C && q[7] == 0x20 && q[18] == 0xFF && q[19] == 0xFF);
    CHECK(q[20] == 192 && q[21] == 168 && q[22] == 1 && q[23] == 23 && std::equal(nonce.begin(), nonce.end(), q.begin() + 24) && q[36] == 17);
    CHECK(q[40] == 0x04 && q[41] == 0x52 && q[42] == 0x04 && q[43] == 0x52 && q[54] == 0xFF && q[55] == 0xFF && q[59] == 0);
    auto r = q; // the server's answer: port 40000 on 203.0.113.5 for an hour
    r[1] = 0x81, r[3] = 0, r[6] = 0x0E, r[7] = 0x10, r[42] = 0x9C, r[43] = 0x40, r[56] = 203, r[57] = 0, r[58] = 113, r[59] = 5;
    const auto a = pmpAnswer(r, nonce, 1106);
    CHECK(a && a->version == 2 && a->result == 0 && a->externalPort == 40000 && a->lifetime == 3600 && a->externalIp == 0xCB007105u);
    PcpNonce other = nonce;
    other[0] = 99;
    CHECK(!pmpAnswer(r, other, 1106) && !pmpAnswer(r, nonce, 1107) && !pmpAnswer(q, nonce, 1106)); // another mapping's, a request
    r[3] = 8; // NO_RESOURCES
    CHECK(pmpAnswer(r, nonce, 1106)->result == 8);
    CHECK(natPmpMapRequest(1106, 7200) == std::vector<std::uint8_t>({0, 1, 0, 0, 0x04, 0x52, 0x04, 0x52, 0, 0, 0x1C, 0x20}));
    CHECK(natPmpMapRequest(1106, 0) == std::vector<std::uint8_t>({0, 1, 0, 0, 0x04, 0x52, 0, 0, 0, 0, 0, 0})); // delete
    CHECK(natPmpAddressRequest() == std::vector<std::uint8_t>({0, 0}));
    const std::vector<std::uint8_t> map = {0, 129, 0, 0, 0, 0, 0, 9, 0x04, 0x52, 0x9C, 0x40, 0, 0, 0x0E, 0x10};
    const auto m = pmpAnswer(map, nonce, 1106);
    CHECK(m && m->version == 0 && m->result == 0 && m->externalPort == 40000 && m->lifetime == 3600 && !m->externalIp && !pmpAnswer(map, nonce, 1107));
    const auto ip = pmpAnswer(std::vector<std::uint8_t>{0, 128, 0, 0, 0, 0, 0, 9, 203, 0, 113, 5}, nonce, 1106);
    CHECK(ip && ip->externalIp == 0xCB007105u && ip->externalPort == 0);
    const auto old = pmpAnswer(std::vector<std::uint8_t>{0, 129, 0, 1, 0, 0, 0, 9}, nonce, 1106); // NAT-PMP-only: unsupported version
    CHECK(old && old->version == 0 && old->result == 1);
    CHECK(!pmpAnswer(std::vector<std::uint8_t>{7, 129, 0, 0, 0, 0, 0, 0}, nonce, 1106) && !pmpAnswer(std::vector<std::uint8_t>{0, 129}, nonce, 1106));
}

// P2pHost without UPnP (the IGD refuses the connection): a fake gateway on loopback answering PCP, or only NAT-PMP
// (refusing version 2 as RFC 6886 says), maps the port, renews nothing in the test's time, and deletes it at the end.
void pmpHostLoopback(bool pcp) {
    const sock::Handle fd = sock::open(AF_INET, SOCK_DGRAM);
    sockaddr_in la{};
    la.sin_family = AF_INET, la.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(bind(fd, reinterpret_cast<sockaddr*>(&la), sizeof la) == 0);
    SockLen ll = sizeof la;
    getsockname(fd, reinterpret_cast<sockaddr*>(&la), &ll);
    std::mutex mu;
    std::vector<std::vector<std::uint8_t>> requests;
    std::atomic<bool> stop{false};
    std::thread gw([&] {
        while (!stop) {
            if (sock::wait(fd, false, 50) <= 0) continue;
            std::uint8_t buf[1100];
            sockaddr_in from{};
            SockLen fl = sizeof from;
            const auto n = recvfrom(fd, reinterpret_cast<char*>(buf), sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &fl);
            if (n <= 0) continue;
            std::vector<std::uint8_t> q(buf, buf + n), r;
            if (q[0] == 2 && pcp && q.size() == 60) { // MAP answer: port 40000 on 203.0.113.5
                r = q;
                r[1] = 0x81, r[3] = 0;
                std::fill(r.begin() + 8, r.begin() + 24, 0);
                r[42] = 0x9C, r[43] = 0x40, r[56] = 203, r[57] = 0, r[58] = 113, r[59] = 5;
            } else if (q[0] == 2) r = {0, 129, 0, 1, 0, 0, 0, 9};
            else if (q.size() == 2) r = {0, 128, 0, 0, 0, 0, 0, 9, 203, 0, 113, 5};
            else if (q.size() == 12) r = {0, 129, 0, 0, 0, 0, 0, 9, q[4], q[5], 0x9C, 0x40, q[8], q[9], q[10], q[11]};
            if (!r.empty()) sendto(fd, reinterpret_cast<const char*>(r.data()), int(r.size()), 0, reinterpret_cast<sockaddr*>(&from), fl);
            std::lock_guard l(mu);
            requests.push_back(q);
        }
    });
    UdpTransport game(0);
    {
        P2pConfig cfg;
        cfg.stunServers = {};
        cfg.igdDescription = "http://127.0.0.1:1/desc.xml"; // connection refused: no UPnP
        cfg.pcpServer = std::format("127.0.0.1:{}", ntohs(la.sin_port));
        P2pHost host(game, cfg);
        const std::uint64_t until = ms() + 8000;
        while (host.info().upnp == P2pHost::Upnp::Searching) {
            host.poll(ms());
            CHECK(ms() < until);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        const auto i = host.info();
        CHECK(i.upnp == P2pHost::Upnp::Mapped && i.mapper == (pcp ? "PCP" : "NAT-PMP") && i.mappedPort == 40000 && i.routerIp == "203.0.113.5");
        const auto r4 = host.reachable4(); // no STUN: the router's address with the port it assigned
        CHECK(r4 && r4->str() == "203.0.113.5:40000");
    }
    for (const std::uint64_t until = ms() + 2000; ms() < until;) { // the delete reaches the gateway
        std::lock_guard l(mu);
        if (requests.size() >= (pcp ? 2u : 4u)) break;
    }
    stop = true;
    gw.join();
    sock::close(fd);
    const std::uint16_t port = game.port();
    if (pcp) {
        CHECK(requests.size() == 2 && requests[0].size() == 60 && requests[0][40] == port >> 8 && requests[0][41] == (port & 0xFF));
        CHECK(requests[1].size() == 60 && requests[1][4] == 0 && requests[1][5] == 0 && requests[1][6] == 0 && requests[1][7] == 0); // lifetime 0
    } else { // PCP refused, NAT-PMP map, address, delete
        CHECK(requests.size() == 4 && requests[0][0] == 2 && requests[1].size() == 12 && requests[2].size() == 2);
        CHECK(requests[3] == natPmpMapRequest(port, 0));
    }
}

int main() {
    p2p();
    p2pHostLoopback(false);
    p2pHostLoopback(true);
    pmpCodec();
    pmpHostLoopback(true);
    pmpHostLoopback(false);
    protocol();
    twoPeers(0, 0, 0);
    twoPeers(0.3, 0.1, 0.2);
    stallAndDesync();
    incompatibleSetup();
    interruptedMatch();
    threeMachinesAndDiscovery();
    lobby();
    keys();
    pacing();
    std::puts("test_net: ok");
    return 0;
}
