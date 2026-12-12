#include "f99/net/protocol.hpp"

#include <cstring>

namespace f99::net {

namespace {

constexpr std::uint8_t kMagic[4] = {'F', '9', '9', 'N'};

struct W {
    std::vector<std::uint8_t> b;
    void u8(std::uint8_t v) { b.push_back(v); }
    void u16(std::uint16_t v) { u8(std::uint8_t(v)), u8(std::uint8_t(v >> 8)); }
    void u32(std::uint32_t v) { u16(std::uint16_t(v)), u16(std::uint16_t(v >> 16)); }
    void u64(std::uint64_t v) { u32(std::uint32_t(v)), u32(std::uint32_t(v >> 32)); }
    void str(const std::string& s) { // u8 length, at most 255 bytes
        const std::size_t n = s.size() < 255 ? s.size() : 255;
        u8(std::uint8_t(n));
        b.insert(b.end(), s.begin(), s.begin() + std::ptrdiff_t(n));
    }
    void bytes(std::span<const std::uint8_t> d) { u16(std::uint16_t(d.size())), b.insert(b.end(), d.begin(), d.end()); }
    void sides(const std::vector<std::int8_t>& s) {
        u8(std::uint8_t(s.size()));
        for (std::int8_t v : s) u8(std::uint8_t(v));
    }
};

struct R {
    std::span<const std::uint8_t> b;
    std::size_t p = 0;
    bool ok = true;
    bool need(std::size_t n) { return ok = ok && p + n <= b.size(); }
    std::uint8_t u8() { return need(1) ? b[p++] : 0; }
    std::uint16_t u16() { const std::uint16_t lo = u8(); return std::uint16_t(lo | u8() << 8); }
    std::uint32_t u32() { const std::uint32_t lo = u16(); return lo | std::uint32_t(u16()) << 16; }
    std::uint64_t u64() { const std::uint64_t lo = u32(); return lo | std::uint64_t(u32()) << 32; }
    std::string str() {
        const std::size_t n = u8();
        if (!need(n)) return {};
        std::string s(reinterpret_cast<const char*>(b.data() + p), n);
        p += n;
        return s;
    }
    std::vector<std::uint8_t> bytes() {
        const std::size_t n = u16();
        if (!need(n)) return {};
        std::vector<std::uint8_t> v(b.begin() + std::ptrdiff_t(p), b.begin() + std::ptrdiff_t(p + n));
        p += n;
        return v;
    }
    std::vector<std::int8_t> sides() {
        const std::size_t n = u8();
        if (n > std::size_t(kMaxPads)) ok = false;
        std::vector<std::int8_t> v;
        for (std::size_t i = 0; ok && i < n; ++i) {
            const auto s = std::int8_t(u8());
            if (s != 0 && s != 1) ok = false;
            v.push_back(s);
        }
        return v;
    }
};

void putFrame(W& w, const Frame& f) {
    w.u8(std::uint8_t(f.size()));
    for (const Record& r : f) {
        w.u8(std::uint8_t(r.size()));
        for (std::uint32_t v : r) w.u32(v);
    }
}
Frame getFrame(R& r) {
    Frame f(r.u8());
    if (f.size() > std::size_t(kMaxMachines)) r.ok = false;
    for (std::size_t m = 0; r.ok && m < f.size(); ++m) {
        f[m].resize(r.u8());
        if (f[m].size() > std::size_t(kRecordWords)) r.ok = false;
        for (std::size_t i = 0; r.ok && i < f[m].size(); ++i) f[m][i] = r.u32();
    }
    return f;
}

} // namespace

std::vector<std::uint8_t> encode(const Packet& p) {
    W w;
    w.b.assign(kMagic, kMagic + 4);
    w.u8(kVersion);
    w.u8(std::uint8_t(p.body.index() + 1));
    w.u8(p.machine);
    w.u8(0);
    w.u32(p.session);
    std::visit(
        [&](const auto& b) {
            using T = std::decay_t<decltype(b)>;
            if constexpr (std::is_same_v<T, Discover>) w.u32(b.nonce);
            else if constexpr (std::is_same_v<T, Offer>) {
                w.u32(b.nonce), w.u8(b.machines), w.u8(b.maxMachines), w.u8(b.running);
                w.str(b.gameName), w.str(b.machineName), w.u64(b.key);
            } else if constexpr (std::is_same_v<T, Hello>)
                w.u32(b.nonce), w.str(b.machineName), w.sides(b.sides), w.u64(b.dataHash), w.u64(b.key), w.u32(b.simVersion);
            else if constexpr (std::is_same_v<T, Welcome>)
                w.u32(b.nonce), w.u8(b.machine);
            else if constexpr (std::is_same_v<T, Reject>)
                w.u32(b.nonce), w.u8(b.reason);
            else {
                w.u32(b.ctlAck);
                w.u8(std::uint8_t(b.ctl.size()));
                for (const CtlMsg& c : b.ctl) w.u32(c.seq), w.u8(std::uint8_t(c.kind)), w.bytes(c.data);
                w.u32(b.ack), w.u32(b.first);
                w.u8(std::uint8_t(b.ticks.size()));
                for (const Frame& f : b.ticks) putFrame(w, f);
            }
        },
        p.body);
    return std::move(w.b);
}

std::optional<Packet> decode(std::span<const std::uint8_t> bytes) {
    R r{bytes};
    if (bytes.size() < 12 || std::memcmp(bytes.data(), kMagic, 4) != 0 || bytes[4] != kVersion) return std::nullopt;
    r.p = 5;
    const std::uint8_t type = r.u8();
    Packet p;
    p.machine = r.u8();
    r.u8();
    p.session = r.u32();
    switch (type) {
    case 1: p.body = Discover{r.u32()}; break;
    case 2: {
        Offer o;
        o.nonce = r.u32(), o.machines = r.u8(), o.maxMachines = r.u8(), o.running = r.u8() != 0;
        o.gameName = r.str(), o.machineName = r.str(), o.key = r.u64();
        p.body = std::move(o);
        break;
    }
    case 3: {
        Hello h;
        h.nonce = r.u32(), h.machineName = r.str(), h.sides = r.sides(), h.dataHash = r.u64(), h.key = r.u64();
        h.simVersion = r.u32();
        p.body = std::move(h);
        break;
    }
    case 4: {
        Welcome wl;
        wl.nonce = r.u32(), wl.machine = r.u8();
        p.body = wl;
        break;
    }
    case 5: {
        Reject rj;
        rj.nonce = r.u32(), rj.reason = r.u8();
        p.body = rj;
        break;
    }
    case 6: {
        Sync s;
        s.ctlAck = r.u32();
        s.ctl.resize(r.u8());
        for (CtlMsg& c : s.ctl) c.seq = r.u32(), c.kind = Ctl(r.u8()), c.data = r.bytes();
        s.ack = r.u32(), s.first = r.u32();
        s.ticks.resize(r.u8());
        for (std::size_t i = 0; r.ok && i < s.ticks.size(); ++i) s.ticks[i] = getFrame(r);
        p.body = std::move(s);
        break;
    }
    default: return std::nullopt;
    }
    if (!r.ok || r.p != bytes.size()) return std::nullopt;
    return p;
}

std::vector<std::uint8_t> encodeRoster(const std::vector<RosterEntry>& roster) {
    W w;
    w.u8(std::uint8_t(roster.size()));
    for (const RosterEntry& e : roster) w.str(e.name), w.sides(e.sides);
    return std::move(w.b);
}
std::optional<std::vector<RosterEntry>> decodeRoster(std::span<const std::uint8_t> b) {
    R r{b};
    std::vector<RosterEntry> out(r.u8());
    if (out.empty() || out.size() > std::size_t(kMaxMachines)) return std::nullopt;
    for (RosterEntry& e : out) e.name = r.str(), e.sides = r.sides();
    if (!r.ok || r.p != b.size()) return std::nullopt;
    return out;
}

std::vector<std::uint8_t> encodeHash(const TickHash& report) {
    W w;
    w.b.reserve(12 + 4 * report.groups.size());
    w.u32(report.tick), w.u64(report.value);
    for (auto v : report.groups) w.u32(v);
    return std::move(w.b);
}
std::optional<TickHash> decodeHash(std::span<const std::uint8_t> bytes) {
    R r{bytes};
    TickHash report{r.u32(), r.u64(), {}};
    for (auto& v : report.groups) v = r.u32();
    if (!r.ok || r.p != bytes.size()) return std::nullopt;
    return report;
}

std::vector<std::uint8_t> encodeDesync(const DesyncInfo& d) {
    W w;
    w.u32(d.tick), w.u8(d.machine), w.u64(d.hostHash), w.u64(d.peerHash), w.u8(d.group);
    return std::move(w.b);
}
std::optional<DesyncInfo> decodeDesync(std::span<const std::uint8_t> b) {
    R r{b};
    DesyncInfo d;
    d.tick = r.u32(), d.machine = r.u8(), d.hostHash = r.u64(), d.peerHash = r.u64(), d.group = r.u8();
    if (!r.ok || r.p != b.size() || d.group > HashGroups{}.size()) return std::nullopt;
    return d;
}

} // namespace f99::net
