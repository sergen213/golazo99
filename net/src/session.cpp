#include "f99/net/session.hpp"

#include "f99/net/p2p.hpp"

#include <algorithm>
#include <chrono>
#include <thread>

namespace f99::net {

namespace {

std::size_t frameSize(const Frame& f) {
    std::size_t n = 1;
    for (const Record& r : f) n += 1 + 4 * r.size();
    return n;
}

// Constant time (one xor, no early exit on the first differing byte): a wrong guess learns nothing from the timing.
bool sameKey(std::uint64_t a, std::uint64_t b) { return (a ^ b) == 0; }
constexpr const char* kWrongKey = "wrong or expired join code";
constexpr const char* kIncompatible = "Match setup or physics mismatch. Use the same build and game data.";

std::vector<std::uint8_t> barrierMessage(std::uint32_t counter, std::uint64_t fingerprint) {
    std::vector<std::uint8_t> data(12);
    for (int i = 0; i < 4; ++i) data[std::size_t(i)] = std::uint8_t(counter >> (8 * i));
    for (int i = 0; i < 8; ++i) data[4 + std::size_t(i)] = std::uint8_t(fingerprint >> (8 * i));
    return data;
}

} // namespace
std::uint64_t nowMs() {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}


Session::Session(Transport& t, const SessionConfig& cfg, Sides localSides, const Addr* host, std::uint32_t id)
    : t_(t), cfg_(cfg), host_(host == nullptr), state_(host ? State::Joining : State::Lobby), id_(id) {
    cfg_.maxMachines = std::clamp(cfg_.maxMachines, 2, kMaxMachines);
    cfg_.lead = std::max(1, cfg_.lead);
    localSides.resize(std::min<std::size_t>(localSides.size(), kMaxPads));
    if (host_) {
        session_ = id;
        cfg_.key = randomKey(); // fresh per hosted game: last game's code never opens this one
        roster_.push_back({cfg_.machineName, std::move(localSides)});
        peers_.resize(1); // slot 0 = ourselves
    } else {
        roster_.push_back({cfg_.machineName, std::move(localSides)}); // provisional, replaced by the host's Roster
        peers_.resize(1);
        peers_[0].addr = *host;
        peers_[0].used = true;
        machine_ = kNoMachine;
    }
}

void Session::end(State s, std::string why) {
    if (state_ == State::Ended) return;
    state_ = s;
    if (endReason_.empty()) endReason_ = std::move(why);
}

void Session::sendCtl(Ctl kind, std::vector<std::uint8_t> data) {
    for (std::size_t i = host_ ? 1 : 0; i < peers_.size(); ++i) {
        Peer& p = peers_[i];
        if (!p.used) continue;
        std::size_t o = 0;
        for (; data.size() - o > kCtlChunk; o += kCtlChunk) // leading pieces as Part messages (ordered channel)
            p.out.push_back({p.outSeq++, Ctl::Part, {data.begin() + std::ptrdiff_t(o), data.begin() + std::ptrdiff_t(o + kCtlChunk)}});
        if (o == 0 && i + 1 == peers_.size()) p.out.push_back({p.outSeq++, kind, std::move(data)});
        else p.out.push_back({p.outSeq++, kind, {data.begin() + std::ptrdiff_t(o), data.end()}});
        p.dirty = true;
    }
}

void Session::start(std::vector<std::uint8_t> setup) {
    if (!host_ || state_ != State::Lobby) return;
    setup_ = std::move(setup);
    sendCtl(Ctl::Roster, encodeRoster(roster_)); // final roster first: the control channel is ordered
    sendCtl(Ctl::Start, setup_);
    state_ = State::Running;
    started_ = true;
}

bool Session::canSubmit() const {
    return state_ == State::Running && local_ < nextExec_ + std::uint32_t(cfg_.lead);
}

void Session::submit(Record pads) {
    if (!canSubmit()) return;
    pads.resize(kRecordWords);
    if (host_) {
        peers_[0].records[local_] = std::move(pads);
        ++local_;
        buildFrames();
    } else {
        mine_[local_++] = std::move(pads);
        peers_[0].dirty = true;
    }
}

void Session::buildFrames() {
    for (;;) {
        Frame f(roster_.size());
        for (std::size_t m = 0; m < roster_.size(); ++m) {
            auto it = peers_[m].records.find(nextBuild_);
            if (it == peers_[m].records.end()) return;
            f[m] = it->second;
        }
        for (std::size_t m = 0; m < roster_.size(); ++m) peers_[m].records.erase(nextBuild_);
        frames_[nextBuild_++] = std::move(f);
        for (std::size_t m = 1; m < peers_.size(); ++m) peers_[m].dirty = true;
    }
}

std::optional<Frame> Session::nextFrame() {
    if (state_ != State::Running) return std::nullopt;
    auto it = frames_.find(nextExec_);
    if (it == frames_.end()) return std::nullopt; // the FUN_0042E618 stall
    Frame f = it->second;
    ++nextExec_;
    if (!host_) frames_.erase(it);
    else { // keep until every client has acknowledged it
        std::uint32_t low = nextExec_;
        for (std::size_t m = 1; m < peers_.size(); ++m) low = std::min(low, peers_[m].remoteAck);
        frames_.erase(frames_.begin(), frames_.lower_bound(low));
    }
    return f;
}

std::uint32_t Session::ready() const {
    std::uint32_t n = 0;
    while (frames_.count(nextExec_ + n)) ++n;
    return n;
}

int Pacer::step(Session& s, int due, std::uint64_t nowMs, const std::function<Record()>& sample,
                const std::function<void(const Frame&)>& run) {
    auto fill = [&] { // submitted == executed + delay (submitting on execution keeps every machine's slack constant)
        bool sent = false;
        while (s.submitted() < s.executed() + std::uint32_t(delay_) && s.canSubmit()) s.submit(sample()), sent = true;
        if (sent) s.poll(nowMs); // goes out now
    };
    s.poll(nowMs);
    resync_ = false;
    owed_ = late_ ? 1 : owed_ + due; // while late the clock slips: only the waited-for tick stays owed
    fill();
    int n = 0;
    while (owed_ > 0) {
        const auto f = s.nextFrame();
        if (!f) break;
        if (late_) late_ = false, resync_ = true;
        --owed_, ++n;
        ahead_ = std::min(ahead_, s.ready());
        run(*f);
        fill();
        if (++quiet_ >= kQuietTicks) { // frames were a tick early all along: one tick less input delay
            if (ahead_ >= 1 && delay_ > 1) --delay_;
            quiet_ = 0, ahead_ = ~0u;
        }
    }
    if (owed_ > 0 && !late_) {
        late_ = true, owed_ = 1, ++lateEvents;
        delay_ = std::min(delay_ + 1, s.lead()), quiet_ = 0, ahead_ = ~0u;
        fill();
    }
    if (late_) ++lateFrames;
    return n;
}

void Session::reportHash(std::uint32_t tick, std::uint64_t hash, const HashGroups& groups) {
    if (state_ != State::Running) return;
    const TickHash report{tick, hash, groups};
    if (!host_) return sendCtl(Ctl::Hash, encodeHash(report));
    peers_[0].hashes.push_back(report);
    checkHashes();
}

void Session::checkHashes() {
    // All clients use the ordered control stream. Compare in tick order even if one peer is slower.
    while (state_ == State::Running) {
        for (const auto& peer : peers_) {
            if (peer.hashes.size() > 64) return rejectSetup();
            if (peer.hashes.empty()) return;
        }
        const auto& own = peers_[0].hashes.front();
        for (std::size_t m = 1; m < peers_.size(); ++m) {
            const auto& remote = peers_[m].hashes.front();
            if (remote.tick != own.tick) return rejectSetup();
            if (remote.value == own.value) continue;
            std::uint8_t group = 0;
            while (group < own.groups.size() && own.groups[group] == remote.groups[group]) ++group;
            desync_ = DesyncInfo{own.tick, std::uint8_t(m), own.value, remote.value, group};
            sendCtl(Ctl::Desync, encodeDesync(*desync_));
            end(State::Desynced, "game out of sync at tick " + std::to_string(own.tick));
            // The game loop may stop polling immediately after reportHash.
            for (int repeat = 0; repeat < 3; ++repeat)
                for (std::size_t i = 1; i < peers_.size(); ++i) send(peers_[i], now_);
            return;
        }
        for (auto& peer : peers_) peer.hashes.pop_front();
    }
}

void Session::chat(std::string text) {
    if (text.size() > 200) text.resize(200);
    if (state_ == State::Ended || state_ == State::Joining) return;
    chat_.push_back({machine_, text});
    std::vector<std::uint8_t> d{std::uint8_t(machine_)};
    d.insert(d.end(), text.begin(), text.end());
    sendCtl(Ctl::Chat, std::move(d));
}


bool Session::settled() const {
    for (std::size_t i = host_ ? 1 : 0; i < peers_.size(); ++i) {
        const Peer& p = peers_[i];
        if (!p.used) continue;
        if (!p.out.empty() || (host_ && p.remoteAck < nextBuild_)) return false;
    }
    return host_ || mine_.empty();
}
std::vector<ChatLine> Session::takeChat() { return std::exchange(chat_, {}); }

void Session::event(std::uint32_t word) {
    if (state_ == State::Ended || state_ == State::Joining) return;
    std::vector<std::uint8_t> d{std::uint8_t(word), std::uint8_t(word >> 8), std::uint8_t(word >> 16), std::uint8_t(word >> 24)};
    if (host_) events_.push_back(word); // the host's own word goes into its queue like everyone's (server merge)
    sendCtl(Ctl::Event, std::move(d)); // client: to the host, which delivers and relays it
}

std::vector<std::uint32_t> Session::takeEvents() { return std::exchange(events_, {}); }

void Session::shareFile(const std::string& tag, const std::vector<std::uint8_t>& bytes) {
    if (!host_ || tag.size() > 255) return;
    std::vector<std::uint8_t> d{std::uint8_t(tag.size())};
    d.insert(d.end(), tag.begin(), tag.end());
    d.insert(d.end(), bytes.begin(), bytes.end());
    sendCtl(Ctl::File, std::move(d));
}

void Session::enterBarrier(std::uint64_t fingerprint) {
    ++barrier_;
    fingerprints_[0] = fingerprint;
    if (!host_) return sendCtl(Ctl::Barrier, barrierMessage(barrier_, fingerprint));
    reached_[0] = barrier_;
    checkBarrier();
}

void Session::checkBarrier() { // host: release the lowest barrier every machine has reached
    std::uint32_t low = reached_[0];
    for (std::size_t m = 1; m < peers_.size() && m < reached_.size(); ++m)
        if (peers_[m].used) low = std::min(low, reached_[m]);
    if (low <= released_ || state_ != State::Running) return;
    for (std::size_t m = 1; m < peers_.size(); ++m)
        if (fingerprints_[m] != fingerprints_[0]) return rejectSetup();
    released_ = low;
    sendCtl(Ctl::Barrier, barrierMessage(low, fingerprints_[0]));
}

std::optional<std::vector<std::uint8_t>> Session::takeFile(const std::string& tag) {
    const auto it = files_.find(tag);
    if (it == files_.end()) return std::nullopt;
    auto b = std::move(it->second);
    files_.erase(it);
    return b;
}

void Session::dropMachine(std::size_t m) {
    if (m == 0 || m >= peers_.size()) return;
    roster_.erase(roster_.begin() + std::ptrdiff_t(m));
    peers_.erase(peers_.begin() + std::ptrdiff_t(m));
    for (std::size_t i = m; i < peers_.size(); ++i) { // renumbered: tell each its new id before the roster
        Peer& p = peers_[i];
        p.out.push_back({p.outSeq++, Ctl::Assign, {std::uint8_t(i)}});
        p.dirty = true;
    }
    sendCtl(Ctl::Roster, encodeRoster(roster_));
}

void Session::rejectSetup() {
    if (state_ == State::Ended) return;
    sendBye(now_, {1});
    end(State::Ended, kIncompatible);
}

void Session::hangUp(std::uint64_t nowMs) {
    if (state_ == State::Ended) return;
    sendBye(nowMs, {});
    end(State::Ended, "hung up");
}

void Session::sendBye(std::uint64_t nowMs, std::vector<std::uint8_t> reason) {
    sendCtl(Ctl::Bye, std::move(reason));
    for (int k = 0; k < 3; ++k) // nobody acknowledges a Bye once we are gone: repeat it
        for (std::size_t i = host_ ? 1 : 0; i < peers_.size(); ++i)
            if (peers_[i].used && (machine_ != kNoMachine)) send(peers_[i], nowMs);
}

void Session::send(Peer& p, std::uint64_t now) {
    Packet pk;
    pk.machine = std::uint8_t(machine_);
    pk.session = session_;
    Sync s;
    s.ctlAck = p.inSeq;
    std::size_t size = 40;
    for (const CtlMsg& c : p.out) {
        if (size + 7 + c.data.size() > kMaxPacket || s.ctl.size() == 255) break;
        size += 7 + c.data.size();
        s.ctl.push_back(c);
    }
    s.ack = p.ack;
    if (host_) { // frames the client has not acknowledged
        s.first = p.remoteAck;
        for (auto it = frames_.lower_bound(p.remoteAck); it != frames_.end() && it->first == s.first + s.ticks.size(); ++it) {
            if (size + frameSize(it->second) > kMaxPacket - 16 || s.ticks.size() == 255) break;
            size += frameSize(it->second);
            s.ticks.push_back(it->second);
        }
    } else { // own records the host has not acknowledged
        s.first = p.remoteAck;
        for (auto it = mine_.lower_bound(p.remoteAck); it != mine_.end() && it->first == s.first + s.ticks.size(); ++it) {
            const Frame f{it->second};
            if (size + frameSize(f) > kMaxPacket - 16 || s.ticks.size() == 255) break;
            size += frameSize(f);
            s.ticks.push_back(f);
        }
    }
    pk.body = std::move(s);
    t_.send(p.addr, encode(pk));
    p.lastSend = now;
    p.dirty = false;
    ++packetsSent;
}

void Session::handleCtl(int m, const CtlMsg& c) {
    switch (c.kind) {
    case Ctl::Roster:
        if (!host_)
            if (auto r = decodeRoster(c.data)) roster_ = std::move(*r);
        break;
    case Ctl::Start:
        if (!host_ && state_ == State::Lobby && machine_ < int(roster_.size())) {
            setup_ = c.data;
            state_ = State::Running;
            started_ = true;
        }
        break;
    case Ctl::Chat:
        if (!c.data.empty()) {
            ChatLine l{m, std::string(c.data.begin() + 1, c.data.end())};
            chat_.push_back(l);
            if (host_) { // relay to the other clients (star topology, like the frame stream)
                for (std::size_t i = 1; i < peers_.size(); ++i)
                    if (int(i) != m && peers_[i].used) peers_[i].out.push_back({peers_[i].outSeq++, Ctl::Chat, c.data}), peers_[i].dirty = true;
            } else chat_.back().machine = c.data[0];
        }
        break;
    case Ctl::Bye:
        if (state_ == State::Desynced) break;
        if (state_ == State::Running && c.data.size() == 1 && c.data[0] == 1) {
            if (host_) rejectSetup(); // relay to the other machines
            else end(State::Ended, kIncompatible);
            break;
        }
        if (host_ && state_ == State::Lobby) drops_.push_back(std::size_t(m)); // net_killplayer: the game stays open
        else lostMachine_ = host_ ? m : 0, end(State::Ended, host_ ? "machine " + std::to_string(m) + " hung up" : "host hung up");
        break;
    case Ctl::Event:
        if (c.data.size() == 4) {
            const std::uint32_t w = c.data[0] | c.data[1] << 8 | c.data[2] << 16 | std::uint32_t(c.data[3]) << 24;
            events_.push_back(w);
            if (host_) // relay to every client, the sender included: the server's frame queue reaches all machines
                for (std::size_t i = 1; i < peers_.size(); ++i)
                    if (peers_[i].used) peers_[i].out.push_back({peers_[i].outSeq++, Ctl::Event, c.data}), peers_[i].dirty = true;
        }
        break;
    case Ctl::Assign:
        if (!host_ && c.data.size() == 1 && c.data[0] < kMaxMachines) machine_ = c.data[0];
        break;
    case Ctl::Desync:
        if (!host_)
            if (auto d = decodeDesync(c.data)) {
                desync_ = *d;
                end(State::Desynced, "game out of sync at tick " + std::to_string(d->tick));
            }
        break;
    case Ctl::File:
        if (!host_ && !c.data.empty() && c.data.size() >= 1u + c.data[0])
            files_[std::string(c.data.begin() + 1, c.data.begin() + 1 + c.data[0])].assign(c.data.begin() + 1 + c.data[0], c.data.end());
        break;
    case Ctl::Barrier: {
        if (state_ != State::Running) break;
        if (c.data.size() != 12) return rejectSetup();
        const auto counter = c.data[0] | c.data[1] << 8 | c.data[2] << 16 | std::uint32_t(c.data[3]) << 24;
        std::uint64_t fingerprint = 0;
        for (int i = 0; i < 8; ++i) fingerprint |= std::uint64_t(c.data[4 + std::size_t(i)]) << (8 * i);
        if (counter != released_ + 1) return rejectSetup();
        if (!host_) {
            if (counter != barrier_ || fingerprints_[0] != fingerprint) return rejectSetup();
            released_ = counter;
        } else {
            const auto machine = std::size_t(m);
            if (reached_[machine] >= counter) return rejectSetup();
            reached_[machine] = counter;
            fingerprints_[machine] = fingerprint;
            checkBarrier();
        }
        break;
    }
    case Ctl::Hash:
        if (host_ && state_ == State::Running) {
            const auto report = decodeHash(c.data);
            auto& hashes = peers_[std::size_t(m)].hashes;
            if (!report || hashes.size() >= 64) return rejectSetup();
            hashes.push_back(*report);
            checkHashes();
        }
        break;
    case Ctl::Part: break; // reassembled before dispatch
    }
}

void Session::handle(const Addr& from, const Packet& p, std::uint64_t now) {
    if (const auto* d = std::get_if<Discover>(&p.body)) {
        if (!host_) return;
        Packet o;
        o.machine = 0, o.session = session_;
        o.body = Offer{
            d->nonce,         std::uint8_t(roster_.size()), std::uint8_t(cfg_.maxMachines), started_, cfg_.gameName,
            cfg_.machineName, isLocal(from) ? cfg_.key : 0}; // the key only to this network: from the Internet only the
                                                             // join code has it
        t_.send(from, encode(o));
        return;
    }
    if (const auto* h = std::get_if<Hello>(&p.body)) {
        if (!host_) return;
        int m = 0;
        for (std::size_t i = 1; i < peers_.size(); ++i)
            if (peers_[i].used && peers_[i].nonce == h->nonce) {
                if (!(peers_[i].addr == from))
                    return; // the same joiner by a second path (LAN and public): one address only
                m = int(i);
            }
        Packet r;
        r.machine = 0, r.session = session_;
        if (m == 0) {
            if (!sameKey(h->key, cfg_.key)) {
                r.body = Reject{h->nonce, 4};
                t_.send(from, encode(r));
                return;
            }
            if (state_ == State::Lobby && h->simVersion != cfg_.simVersion) {
                r.body = Reject{h->nonce, 5};
                t_.send(from, encode(r));
                return;
            }
            if (state_ == State::Lobby && h->dataHash != cfg_.dataHash) {
                r.body = Reject{h->nonce, 3};
                t_.send(from, encode(r));
                return;
            }
            if (state_ != State::Lobby || int(roster_.size()) >= cfg_.maxMachines) {
                r.body = Reject{h->nonce, std::uint8_t(state_ == State::Lobby ? 1 : 2)};
                t_.send(from, encode(r));
                return;
            }
            m = int(roster_.size());
            roster_.push_back({h->machineName, h->sides});
            peers_.emplace_back();
            Peer& np = peers_.back();
            np.addr = from, np.used = true, np.nonce = h->nonce, np.lastRecv = now;
            sendCtl(Ctl::Roster, encodeRoster(roster_));
        }
        r.body = Welcome{h->nonce, std::uint8_t(m)};
        t_.send(from, encode(r));
        return;
    }
    // client, joining: the host as addressed or a LAN address that offered the same key
    const bool fromHost = from == peers_[0].addr || std::ranges::find(lanHosts_, from) != lanHosts_.end();
    if (const auto* o = std::get_if<Offer>(&p.body)) {
        if (host_ || state_ != State::Joining || o->nonce != id_) return;
        if (cfg_.key == 0 && from == peers_[0].addr) {
            if (o->key == 0) return end(State::Ended, kWrongKey); // not on this network: only its join code gets in
            cfg_.key = o->key;
        } else if (o->key == 0 || !sameKey(o->key, cfg_.key) || fromHost)
            return;
        else
            lanHosts_.push_back(
                from);  // the code's host on this network (a router without NAT hairpin drops the public path)
        lastHello_ = 0; // Hello at once
        return;
    }
    if (const auto* w = std::get_if<Welcome>(&p.body)) {
        if (host_ || state_ != State::Joining || w->nonce != id_ || !fromHost) return;
        machine_ = w->machine;
        session_ = p.session;
        peers_[0].addr = from; // the path that answered; the session takes packets from this address only
        peers_[0].lastRecv = now;
        state_ = State::Lobby;
        return;
    }
    if (const auto* rj = std::get_if<Reject>(&p.body)) {
        if (!host_ && state_ == State::Joining && rj->nonce == id_ && fromHost)
            end(State::Ended, rj->reason == 1   ? "game full"
                              : rj->reason == 2 ? "game already started"
                              : rj->reason == 3 ? "different game data"
                              : rj->reason == 4 ? kWrongKey
                              : rj->reason == 5 ? "different simulation version; install the same build"
                                                : "rejected");
        return;
    }
    const auto* s = std::get_if<Sync>(&p.body);
    if (!s || p.session != session_ || state_ == State::Joining) return;
    const int m = host_ ? int(p.machine) : 0;
    if (m <= 0 && host_) return;
    if (m >= int(peers_.size()) || !peers_[std::size_t(m)].used || !(peers_[std::size_t(m)].addr == from)) return;
    Peer& peer = peers_[std::size_t(m)];
    peer.lastRecv = now;
    // control channel: drop what the peer acknowledged, take the next in-order messages
    // a bulk transfer goes on at once when the peer acknowledged part of it
    if (std::erase_if(peer.out, [&](const CtlMsg& c) { return c.seq < s->ctlAck; }) && !peer.out.empty()) peer.dirty = true;
    for (const CtlMsg& c : s->ctl)
        if (c.seq == peer.inSeq) {
            ++peer.inSeq;
            peer.dirty = true;
            if (c.kind == Ctl::Part) {
                if (peer.partial.size() + c.data.size() > kMaxCtlData) return end(State::Ended, "oversized control message");
                peer.partial.insert(peer.partial.end(), c.data.begin(), c.data.end());
            } else if (!peer.partial.empty()) {
                CtlMsg whole{c.seq, c.kind, std::exchange(peer.partial, {})};
                whole.data.insert(whole.data.end(), c.data.begin(), c.data.end());
                handleCtl(host_ ? m : int(p.machine), whole);
            } else handleCtl(host_ ? m : int(p.machine), c);
        }
    peer.remoteAck = std::max(peer.remoteAck, s->ack);
    if (host_) {
        const std::size_t want = kRecordWords;
        for (std::size_t i = 0; i < s->ticks.size(); ++i) {
            const std::uint32_t tick = s->first + std::uint32_t(i);
            if (tick < peer.ack || s->ticks[i].size() != 1 || s->ticks[i][0].size() != want) continue;
            peer.records.emplace(tick, s->ticks[i][0]);
        }
        const std::uint32_t before = peer.ack;
        while (peer.records.count(peer.ack)) ++peer.ack;
        if (peer.ack != before) peer.dirty = true;
        buildFrames();
    } else {
        std::erase_if(mine_, [&](const auto& kv) { return kv.first < peer.remoteAck; });
        for (std::size_t i = 0; i < s->ticks.size(); ++i) {
            const std::uint32_t tick = s->first + std::uint32_t(i);
            if (tick < peer.ack || s->ticks[i].size() != roster_.size()) continue;
            frames_.emplace(tick, s->ticks[i]);
        }
        const std::uint32_t before = peer.ack;
        while (frames_.count(peer.ack)) ++peer.ack;
        if (peer.ack != before) peer.dirty = true;
    }
}

void Session::poll(std::uint64_t nowMs) {
    now_ = nowMs;
    if (state_ == State::Ended) return;
    while (auto d = t_.recv()) {
        ++packetsReceived;
        if (auto p = decode(d->second)) handle(d->first, *p, nowMs);
        if (state_ == State::Ended) return;
    }
    std::ranges::sort(drops_, std::greater{});
    for (std::size_t i = 0; i < drops_.size(); ++i)
        if (i == 0 || drops_[i] != drops_[i - 1]) dropMachine(drops_[i]);
    drops_.clear();
    if (state_ == State::Joining) {
        if (lastHello_ == 0 || nowMs - lastHello_ >= cfg_.helloMs) {
            Packet d;
            d.body = Discover{id_};
            const auto discover = encode(d);
            if (cfg_.key == 0)
                t_.send(peers_[0].addr, discover); // no code: ask for the key, which only a local host gives
            else {
                Packet h;
                h.body = Hello{id_, cfg_.machineName, roster_[0].sides, cfg_.dataHash, cfg_.key, cfg_.simVersion};
                const auto hello = encode(h);
                t_.send(peers_[0].addr, hello);
                for (const Addr& a : lanHosts_) t_.send(a, hello);
                if (!isLocal(peers_[0].addr)) { // a public code: the host may be on this network too (LAN and public in
                                                // parallel)
                    t_.broadcast(peers_[0].addr.port(), discover);
                    if (peers_[0].addr.port() != kDefaultPort) t_.broadcast(kDefaultPort, discover);
                }
            }
            lastHello_ = nowMs;
            if (peers_[0].lastRecv == 0) peers_[0].lastRecv = nowMs;
        }
        if (nowMs - peers_[0].lastRecv > cfg_.timeoutMs)
            end(State::Ended, "no answer from host; check address, UDP port and protocol version " + std::to_string(kVersion));
        return;
    }
    for (std::size_t i = host_ ? 1 : 0; i < peers_.size(); ++i) {
        Peer& p = peers_[i];
        if (!p.used) continue;
        if (p.lastRecv == 0) p.lastRecv = nowMs;
        if (nowMs - p.lastRecv > cfg_.timeoutMs) {
            if (host_ && state_ == State::Lobby) { // a silent machine leaves the lobby, the game stays open
                dropMachine(i);
                return;
            }
            lostMachine_ = int(i), end(State::Ended, host_ ? "connection to machine " + std::to_string(i) + " lost" : "connection to host lost");
            return;
        }
        if (p.dirty || nowMs - p.lastSend >= cfg_.resendMs) send(p, nowMs);
    }
}

void Browser::refresh() {
    games_ = std::exchange(round_, {});
    nonce_ = std::uint32_t(std::chrono::steady_clock::now().time_since_epoch().count()) | 1;
    Packet d;
    d.body = Discover{nonce_};
    const auto bytes = encode(d);
    t_.broadcast(port_, bytes);
    for (const Addr& a : direct_) t_.send(a, bytes);
}

void Browser::poll() {
    while (auto r = t_.recv()) {
        auto p = decode(r->second);
        const auto* o = p ? std::get_if<Offer>(&p->body) : nullptr;
        if (!o || o->nonce != nonce_) continue;
        if (std::none_of(round_.begin(), round_.end(), [&](const GameInfo& g) { return g.session == p->session; }))
            round_.push_back({r->first, p->session, *o});
    }
}

std::vector<GameInfo> discover(UdpTransport& t, std::uint16_t port, std::uint64_t waitMs) {
    using clock = std::chrono::steady_clock;
    const std::uint32_t nonce = std::uint32_t(clock::now().time_since_epoch().count());
    Packet d;
    d.body = Discover{nonce};
    const auto bytes = encode(d);
    std::vector<GameInfo> out;
    const auto end = clock::now() + std::chrono::milliseconds(waitMs);
    auto next = clock::now();
    while (clock::now() < end) {
        if (clock::now() >= next) t.broadcast(port, bytes), next += std::chrono::milliseconds(200);
        while (auto r = t.recv()) {
            auto p = decode(r->second);
            const auto* o = p ? std::get_if<Offer>(&p->body) : nullptr;
            if (!o || o->nonce != nonce) continue;
            if (std::none_of(out.begin(), out.end(), [&](const GameInfo& g) { return g.session == p->session; }))
                out.push_back({r->first, p->session, *o});
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return out;
}

std::vector<PadRef> controllerMap(const std::vector<RosterEntry>& roster) {
    std::vector<PadRef> out;
    for (std::size_t m = 0; m < roster.size(); ++m)
        for (std::size_t s = 0; s < roster[m].sides.size(); ++s) out.push_back({int(m), int(s), roster[m].sides[s]});
    return out;
}

} // namespace f99::net
