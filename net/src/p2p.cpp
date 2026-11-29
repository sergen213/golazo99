#include "f99/net/p2p.hpp"

#include "f99/log.hpp"

#include "sock.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <random>

namespace f99::net {

namespace {

constexpr char kCrockford[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
constexpr std::uint8_t kCookie[4] = {0x21, 0x12, 0xA4, 0x42}; // RFC 5389 magic cookie 0x2112A442

bool ieq(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::ranges::equal(a, b, [](char x, char y) { return std::tolower(std::uint8_t(x)) == std::tolower(std::uint8_t(y)); });
}
bool istarts(std::string_view s, std::string_view p) { return s.size() >= p.size() && ieq(s.substr(0, p.size()), p); }
std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(std::uint8_t(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(std::uint8_t(s.back()))) s.remove_suffix(1);
    return s;
}

Addr addr4(std::uint32_t ip, std::uint16_t port) { // host byte order
    Addr a;
    auto& s = reinterpret_cast<sockaddr_in&>(a.ss);
    s.sin_family = AF_INET, s.sin_port = htons(port), s.sin_addr.s_addr = htonl(ip);
    a.len = sizeof s;
    return a;
}

} // namespace

// ---- Join codes ------------------------------------------------------------------------------------------------

namespace {

std::uint8_t crc8(const std::uint8_t* p, std::size_t n) { // polynomial 0x07: catches every 1-symbol typo
    std::uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; ++i) c = std::uint8_t(c & 0x80 ? c << 1 ^ 0x07 : c << 1);
    }
    return c;
}

// Big-endian bit string of `bytes` in Crockford symbols, the top symbol first (the leading bits up to a multiple of 5
// are zero); `group` > 0 puts a dash after every `group` symbols.
std::string toBase32(const std::uint8_t* b, std::size_t n, std::size_t symbols, std::size_t group) {
    std::string s;
    const std::size_t bits = 8 * n;
    for (std::size_t i = 0; i < symbols; ++i) {
        if (group && i && i % group == 0) s += '-';
        int v = 0;
        for (std::size_t k = 0; k < 5; ++k) {
            const std::ptrdiff_t bit =
                std::ptrdiff_t(bits) - std::ptrdiff_t(5 * (symbols - i)) + std::ptrdiff_t(k); // index from the top
            v = v << 1 | (bit >= 0 && (b[std::size_t(bit) / 8] >> (7 - std::size_t(bit) % 8) & 1));
        }
        s += kCrockford[v];
    }
    return s;
}

// The inverse: exactly `symbols` symbols after dropping dashes / spaces, the bits above 8 * n zero.
bool fromBase32(std::string_view text, std::uint8_t* b, std::size_t n, std::size_t symbols) {
    std::string v;
    for (char c : text) {
        if (c == '-' || c == ' ') continue;
        c = char(std::toupper(std::uint8_t(c)));
        if (c == 'I' || c == 'L')
            c = '1';
        else if (c == 'O')
            c = '0';
        const char* p = c ? std::strchr(kCrockford, c) : nullptr;
        if (!p) return false;
        v += char(p - kCrockford);
    }
    if (v.size() != symbols) return false;
    std::fill(b, b + n, std::uint8_t(0));
    const std::size_t pad = 5 * symbols - 8 * n;
    for (std::size_t i = 0; i < 5 * symbols; ++i) {
        const bool bit = v[i / 5] >> (4 - i % 5) & 1;
        if (i < pad) {
            if (bit) return false;
        } else if (bit)
            b[(i - pad) / 8] |= std::uint8_t(0x80 >> (i - pad) % 8);
    }
    return true;
}

} // namespace

std::string encodeJoinCode(const JoinCode& c) {
    std::uint8_t b[15];
    for (int i = 0; i < 4; ++i) b[i] = std::uint8_t(c.ipv4 >> (24 - 8 * i));
    b[4] = std::uint8_t(c.port >> 8), b[5] = std::uint8_t(c.port);
    for (int i = 0; i < 8; ++i) b[6 + i] = std::uint8_t(c.key >> (56 - 8 * i));
    b[14] = crc8(b, 14);
    return toBase32(b, 15, 24, 6);
}

std::optional<JoinCode> decodeJoinCode(std::string_view code) {
    std::uint8_t b[15];
    if (!fromBase32(trim(code), b, 15, 24) || crc8(b, 14) != b[14]) return std::nullopt;
    JoinCode c;
    for (int i = 0; i < 4; ++i) c.ipv4 = c.ipv4 << 8 | b[i];
    c.port = std::uint16_t(b[4] << 8 | b[5]);
    for (int i = 0; i < 8; ++i) c.key = c.key << 8 | b[6 + i];
    if (c.ipv4 == 0 || c.port == 0 || c.key == 0) return std::nullopt;
    return c;
}

std::string encodeJoinKey(std::uint64_t key) {
    std::uint8_t b[8];
    for (int i = 0; i < 8; ++i) b[i] = std::uint8_t(key >> (56 - 8 * i));
    return toBase32(b, 8, 13, 0);
}

std::optional<JoinTarget> parseJoinTarget(const std::string& text, std::uint16_t defaultPort) {
    std::string t(trim(text));
    if (t.empty()) return std::nullopt;
    if (auto c = decodeJoinCode(t)) return JoinTarget{addr4(c->ipv4, c->port), c->key};
    std::uint64_t key = 0;
    if (const auto slash = t.rfind('/'); slash != std::string::npos) {
        std::uint8_t b[8];
        if (!fromBase32(trim(std::string_view(t).substr(slash + 1)), b, 8, 13)) return std::nullopt;
        for (auto x : b) key = key << 8 | x;
        if (key == 0) return std::nullopt;
        t.resize(slash);
    }
    auto a = Addr::parse(std::string(trim(t)), defaultPort);
    if (!a) return std::nullopt;
    return JoinTarget{*a, key};
}

std::string joinText(const Addr& a, std::uint64_t key) {
    if (a.ss.ss_family == AF_INET)
        return encodeJoinCode({ntohl(reinterpret_cast<const sockaddr_in&>(a.ss).sin_addr.s_addr), a.port(), key});
    return a.str() + "/" + encodeJoinKey(key);
}

std::uint64_t randomKey() {
    std::random_device rd;
    std::uint64_t k = 0;
    while (k == 0) k = std::uint64_t(rd()) << 32 ^ rd();
    return k;
}

bool isLocal(const Addr& a) {
    if (a.ss.ss_family == AF_INET) {
        const std::uint32_t ip = ntohl(reinterpret_cast<const sockaddr_in&>(a.ss).sin_addr.s_addr);
        return ip >> 24 == 10 || ip >> 24 == 127 || ip >> 20 == 0xAC1 || ip >> 16 == 0xC0A8 || ip >> 16 == 0xA9FE;
    }
    if (a.ss.ss_family != AF_INET6) return false;
    const auto* b = reinterpret_cast<const std::uint8_t*>(&reinterpret_cast<const sockaddr_in6&>(a.ss).sin6_addr);
    static constexpr std::uint8_t kLoop[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    static constexpr std::uint8_t kMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    if (std::memcmp(b, kMapped, 12) == 0)
        return isLocal(addr4(std::uint32_t(b[12]) << 24 | b[13] << 16 | b[14] << 8 | b[15], 0));
    return std::memcmp(b, kLoop, 16) == 0 || (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) || (b[0] & 0xFE) == 0xFC;
}

std::optional<std::string> firewallWarning(std::uint16_t port) {
#ifdef _WIN32
    return std::format(
        "If friends cannot connect, allow Golazo99 through Windows Firewall (UDP port {}) for public networks too",
        port);
#else
    auto slurp = [](const char* path) {
        std::string s;
        if (FILE* f = std::fopen(path, "rb")) {
            char buf[4096];
            for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
            std::fclose(f);
        }
        return s;
    };
    const std::string conf = slurp("/etc/ufw/ufw.conf"), def = slurp("/etc/default/ufw");
    if (conf.find("\nENABLED=yes") != std::string::npos || conf.starts_with("ENABLED=yes")) {
        if (def.find("DEFAULT_INPUT_POLICY=\"ACCEPT\"") != std::string::npos) return std::nullopt;
        // user.rules lines as ufw writes them: "-A ufw-user-input [-p udp] (--dport N[:M] | -m multiport --dports
        // a,b:c) -j ACCEPT"
        auto covers = [port](std::string_view list) {
            for (std::size_t p = 0; p <= list.size();) {
                const std::size_t e = std::min(list.find(',', p), list.size());
                const std::string_view r = list.substr(p, e - p);
                const std::size_t colon = r.find(':');
                unsigned lo = 0, hi = 0;
                std::from_chars(r.data(), r.data() + (colon == r.npos ? r.size() : colon), lo);
                hi = lo;
                if (colon != r.npos) std::from_chars(r.data() + colon + 1, r.data() + r.size(), hi);
                if (port >= lo && port <= hi) return true;
                p = e + 1;
            }
            return false;
        };
        const std::string rules = slurp("/etc/ufw/user.rules");
        for (std::size_t p = 0; p < rules.size();) {
            const std::size_t e = std::min(rules.find('\n', p), rules.size());
            const std::string_view l = std::string_view(rules).substr(p, e - p);
            p = e + 1;
            if (!l.starts_with("-A ufw-user-input ") || !l.ends_with("-j ACCEPT") || l.find("-p tcp") != l.npos ||
                l.find(" -s ") != l.npos || l.find(" -i ") != l.npos)
                continue;
            for (std::string_view opt : {"--dport ", "--dports "})
                if (const std::size_t o = l.find(opt); o != l.npos) {
                    const std::string_view v = l.substr(o + opt.size());
                    if (covers(v.substr(0, v.find(' ')))) return std::nullopt;
                }
        }
        return std::format("The ufw firewall on this computer drops incoming UDP port {}: run  sudo ufw allow {}/udp",
                           port, port);
    }
    std::error_code ec;
    for (const auto& d : std::filesystem::directory_iterator("/proc", ec))
        if (std::isdigit(std::uint8_t(d.path().filename().string()[0])) &&
            slurp((d.path() / "comm").c_str()) == "firewalld\n")
            return std::format(
                "firewalld runs on this computer: let UDP port {} in (sudo firewall-cmd --add-port={}/udp)", port,
                port);
    return std::nullopt;
#endif
}

// ---- STUN --------------------------------------------------------------------------------------------------------

std::vector<std::uint8_t> stunRequest(const StunTxn& txn) {
    std::vector<std::uint8_t> m = {0x00, 0x01, 0x00, 0x00, kCookie[0], kCookie[1], kCookie[2], kCookie[3]}; // Binding, length 0
    m.insert(m.end(), txn.begin(), txn.end());
    return m;
}

bool isStun(std::span<const std::uint8_t> m) {
    if (m.size() < 20 || (m[0] & 0xC0) != 0 || std::memcmp(&m[4], kCookie, 4) != 0) return false;
    const std::size_t len = std::size_t(m[2]) << 8 | m[3];
    return len % 4 == 0 && 20 + len == m.size();
}

std::optional<Addr> stunMappedAddress(std::span<const std::uint8_t> m, const StunTxn& txn) {
    if (!isStun(m) || m[0] != 0x01 || m[1] != 0x01 || !std::equal(txn.begin(), txn.end(), m.begin() + 8)) return std::nullopt; // Binding success
    std::optional<Addr> plain, xored;
    for (std::size_t p = 20; p + 4 <= m.size();) {
        const int type = m[p] << 8 | m[p + 1];
        const std::size_t len = std::size_t(m[p + 2]) << 8 | m[p + 3];
        if (p + 4 + len > m.size()) return std::nullopt;
        const std::uint8_t* v = &m[p + 4];
        if ((type == 0x0020 || type == 0x0001) && len >= 8) { // XOR-MAPPED-ADDRESS / MAPPED-ADDRESS
            const bool x = type == 0x0020;
            std::uint16_t port = std::uint16_t(v[2] << 8 | v[3]);
            if (x) port ^= 0x2112;
            Addr a;
            if (v[1] == 1 && len == 8) {
                auto& s = reinterpret_cast<sockaddr_in&>(a.ss);
                s.sin_family = AF_INET, s.sin_port = htons(port);
                auto* b = reinterpret_cast<std::uint8_t*>(&s.sin_addr);
                for (int i = 0; i < 4; ++i) b[i] = std::uint8_t(v[4 + i] ^ (x ? kCookie[i] : 0));
                a.len = sizeof s;
            } else if (v[1] == 2 && len == 20) {
                auto& s = reinterpret_cast<sockaddr_in6&>(a.ss);
                s.sin6_family = AF_INET6, s.sin6_port = htons(port);
                auto* b = reinterpret_cast<std::uint8_t*>(&s.sin6_addr);
                for (int i = 0; i < 16; ++i) b[i] = std::uint8_t(v[4 + i] ^ (x ? (i < 4 ? kCookie[i] : txn[std::size_t(i - 4)]) : 0));
                a.len = sizeof s;
            } else return std::nullopt;
            (x ? xored : plain) = a;
        }
        p += 4 + (len + 3) / 4 * 4;
    }
    return xored ? xored : plain;
}

// ---- UPnP text ---------------------------------------------------------------------------------------------------

std::string ssdpSearch(std::string_view st) {
    return std::format("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: {}\r\n\r\n", st);
}

namespace {
constexpr const char* kSsdpTargets[] = {"urn:schemas-upnp-org:device:InternetGatewayDevice:1", "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
                                        "urn:schemas-upnp-org:service:WANIPConnection:1", "urn:schemas-upnp-org:service:WANIPConnection:2",
                                        "urn:schemas-upnp-org:service:WANPPPConnection:1"};
} // namespace

int httpStatus(std::string_view r) {
    if (!istarts(r, "HTTP/")) return 0;
    const auto sp = r.find(' ');
    if (sp == std::string_view::npos || sp + 4 > r.size()) return 0;
    int code = 0;
    for (std::size_t i = sp + 1; i < sp + 4; ++i) {
        if (!std::isdigit(std::uint8_t(r[i]))) return 0;
        code = code * 10 + (r[i] - '0');
    }
    return code;
}

std::string_view httpBody(std::string_view r) {
    if (auto p = r.find("\r\n\r\n"); p != std::string_view::npos) return r.substr(p + 4);
    if (auto p = r.find("\n\n"); p != std::string_view::npos) return r.substr(p + 2);
    return {};
}

std::optional<std::string> ssdpLocation(std::string_view r) {
    if (httpStatus(r) != 200) return std::nullopt;
    for (std::size_t p = 0; p < r.size();) {
        auto e = r.find('\n', p);
        if (e == std::string_view::npos) e = r.size();
        std::string_view line = r.substr(p, e - p);
        if (istarts(line, "LOCATION:")) {
            auto v = trim(line.substr(9));
            if (!v.empty()) return std::string(v);
        }
        p = e + 1;
    }
    return std::nullopt;
}

std::optional<std::string> xmlText(std::string_view xml, std::string_view tag) {
    for (std::size_t p = xml.find(tag); p != std::string_view::npos; p = xml.find(tag, p + 1)) {
        std::size_t b = p; // back over a namespace prefix to the '<'
        if (b > 0 && xml[b - 1] == ':') {
            --b;
            while (b > 0 && (std::isalnum(std::uint8_t(xml[b - 1])) || xml[b - 1] == '_' || xml[b - 1] == '-')) --b;
        }
        if (b == 0 || xml[b - 1] != '<') continue;
        const std::size_t after = p + tag.size();
        if (after >= xml.size() || !(xml[after] == '>' || xml[after] == '/' || std::isspace(std::uint8_t(xml[after])))) continue;
        const auto gt = xml.find('>', after);
        if (gt == std::string_view::npos) return std::nullopt;
        if (xml[gt - 1] == '/') return std::string();
        const auto lt = xml.find('<', gt + 1);
        if (lt == std::string_view::npos) return std::nullopt;
        std::string out;
        std::string_view v = trim(xml.substr(gt + 1, lt - gt - 1));
        for (std::size_t i = 0; i < v.size(); ++i) { // the five predefined entities
            static constexpr std::pair<std::string_view, char> kEnt[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
            bool done = false;
            for (auto [e, c] : kEnt)
                if (v.substr(i).starts_with(e)) out += c, i += e.size() - 1, done = true;
            if (!done) out += v[i];
        }
        return out;
    }
    return std::nullopt;
}

std::optional<HttpUrl> parseHttpUrl(std::string_view url) {
    url = trim(url);
    if (!istarts(url, "http://")) return std::nullopt;
    url.remove_prefix(7);
    HttpUrl u;
    const auto slash = url.find('/');
    std::string_view hp = url.substr(0, slash);
    if (slash != std::string_view::npos) u.path = std::string(url.substr(slash));
    if (!hp.empty() && hp[0] == '[') {
        const auto e = hp.find(']');
        if (e == std::string_view::npos) return std::nullopt;
        u.host = std::string(hp.substr(1, e - 1));
        if (e + 1 < hp.size()) {
            if (hp[e + 1] != ':') return std::nullopt;
            u.port = std::string(hp.substr(e + 2));
        }
    } else if (const auto c = hp.find(':'); c != std::string_view::npos) {
        u.host = std::string(hp.substr(0, c)), u.port = std::string(hp.substr(c + 1));
    } else u.host = std::string(hp);
    if (u.host.empty() || u.port.empty() || !std::ranges::all_of(u.port, [](char c) { return std::isdigit(std::uint8_t(c)) != 0; })) return std::nullopt;
    return u;
}

std::optional<IgdService> igdService(std::string_view xml, std::string_view descriptionUrl) {
    std::string base(descriptionUrl);
    if (auto b = xmlText(xml, "URLBase"); b && !b->empty()) base = *b;
    const auto bu = parseHttpUrl(base);
    if (!bu) return std::nullopt;
    std::optional<IgdService> ppp;
    for (std::size_t p = xml.find("<service>"); p != std::string_view::npos; p = xml.find("<service>", p + 1)) {
        const auto e = xml.find("</service>", p);
        if (e == std::string_view::npos) break;
        const std::string_view block = xml.substr(p, e - p);
        auto type = xmlText(block, "serviceType"), ctl = xmlText(block, "controlURL");
        if (!type || !ctl || ctl->empty()) continue;
        const bool ip = type->find(":WANIPConnection:") != std::string::npos, isPpp = type->find(":WANPPPConnection:") != std::string::npos;
        if (!ip && !isPpp) continue;
        IgdService s{*type, *ctl};
        if (!istarts(*ctl, "http://")) {
            const std::string host = bu->host.find(':') != std::string::npos ? "[" + bu->host + "]" : bu->host;
            std::string path = (*ctl)[0] == '/' ? *ctl : bu->path.substr(0, bu->path.rfind('/') + 1) + *ctl;
            s.controlUrl = std::format("http://{}:{}{}", host, bu->port, path);
        }
        if (ip) return s; // WANIPConnection before a WANPPPConnection
        if (!ppp) ppp = s;
    }
    return ppp;
}

std::string soapBody(std::string_view serviceType, std::string_view action, const std::vector<std::pair<std::string, std::string>>& args) {
    std::string a;
    for (const auto& [k, v] : args) a += std::format("<{0}>{1}</{0}>", k, v);
    return std::format("<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                       "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:{0} xmlns:u=\"{1}\">{2}</u:{0}>"
                       "</s:Body></s:Envelope>\r\n",
                       action, serviceType, a);
}

// ---- PCP / NAT-PMP -------------------------------------------------------------------------------------------------

namespace {

void put16(std::vector<std::uint8_t>& m, std::uint16_t v) { m.insert(m.end(), {std::uint8_t(v >> 8), std::uint8_t(v)}); }
void put32(std::vector<std::uint8_t>& m, std::uint32_t v) { put16(m, std::uint16_t(v >> 16)), put16(m, std::uint16_t(v)); }
std::uint16_t get16(std::span<const std::uint8_t> m, std::size_t p) { return std::uint16_t(m[p] << 8 | m[p + 1]); }
std::uint32_t get32(std::span<const std::uint8_t> m, std::size_t p) { return std::uint32_t(get16(m, p)) << 16 | get16(m, p + 2); }
void putMapped4(std::vector<std::uint8_t>& m, std::uint32_t ip) { m.insert(m.end(), 10, 0), m.insert(m.end(), {0xFF, 0xFF}), put32(m, ip); } // ::ffff:a.b.c.d

} // namespace

std::vector<std::uint8_t> pcpMapRequest(const PcpNonce& nonce, std::uint32_t clientIp, std::uint16_t port, std::uint32_t lifetime) {
    std::vector<std::uint8_t> m = {2, 1, 0, 0}; // version 2, request, MAP
    put32(m, lifetime);
    putMapped4(m, clientIp);
    m.insert(m.end(), nonce.begin(), nonce.end());
    m.insert(m.end(), {17, 0, 0, 0}); // UDP
    put16(m, port), put16(m, port);  // internal, suggested external
    putMapped4(m, 0);                 // suggested external address: any IPv4
    return m;
}

std::vector<std::uint8_t> natPmpMapRequest(std::uint16_t port, std::uint32_t lifetime) {
    std::vector<std::uint8_t> m = {0, 1, 0, 0}; // version 0, map UDP
    put16(m, port), put16(m, lifetime ? port : 0); // a delete suggests external port 0 (RFC 6886 3.4)
    put32(m, lifetime);
    return m;
}

std::vector<std::uint8_t> natPmpAddressRequest() { return {0, 0}; }

std::optional<PmpAnswer> pmpAnswer(std::span<const std::uint8_t> m, const PcpNonce& nonce, std::uint16_t port) {
    if (m.size() < 8) return std::nullopt;
    if (m[0] == 2) { // PCP response header: version, R | opcode, reserved, result, lifetime, epoch, 12 reserved
        if (m.size() < 24 || m[1] != 0x81) return std::nullopt;
        PmpAnswer a{2, m[3], 0, get32(m, 4), std::nullopt};
        if (a.result != 0) return a;
        if (m.size() < 60 || !std::equal(nonce.begin(), nonce.end(), m.begin() + 24) || m[36] != 17 || get16(m, 40) != port) return std::nullopt;
        a.externalPort = get16(m, 42);
        if (std::all_of(m.begin() + 44, m.begin() + 54, [](std::uint8_t b) { return b == 0; }) && m[54] == 0xFF && m[55] == 0xFF) a.externalIp = get32(m, 56);
        return a;
    }
    if (m[0] != 0) return std::nullopt;
    PmpAnswer a{0, get16(m, 2), 0, 0, std::nullopt}; // NAT-PMP: version, 128 + opcode, result, epoch
    if (m[1] == 128) { // external address
        if (a.result == 0) {
            if (m.size() < 12) return std::nullopt;
            a.externalIp = get32(m, 8);
        }
        return a;
    }
    if (m[1] != 129) return std::nullopt; // UDP map (also a NAT-PMP-only gateway's "unsupported version" to a PCP MAP)
    if (a.result != 0) return a;
    if (m.size() < 16 || get16(m, 8) != port) return std::nullopt;
    a.externalPort = get16(m, 10), a.lifetime = get32(m, 12);
    return a;
}

// ---- P2pHost -----------------------------------------------------------------------------------------------------

namespace {

using Clock = std::chrono::steady_clock;

int msLeft(Clock::time_point deadline) {
    return int(std::max<long long>(0, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count()));
}

// One HTTP/1.0 exchange (a chunked answer is joined), the whole of it within `timeoutMs`. `localIp` = this end's address.
std::optional<std::string> http(const HttpUrl& u, const std::string& request, int timeoutMs, const std::atomic<bool>& stop, std::string* localIp = nullptr) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    addrinfo hints{}, *res = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICSERV;
    if (getaddrinfo(u.host.c_str(), u.port.c_str(), &hints, &res) != 0 || !res) return std::nullopt;
    const sock::Handle fd = sock::open(res->ai_family, SOCK_STREAM);
    if (fd == sock::kInvalid) return freeaddrinfo(res), std::nullopt;
    struct Closer {
        sock::Handle fd;
        ~Closer() { sock::close(fd); }
    } closer{fd};
    const int rc = connect(fd, res->ai_addr, SockLen(res->ai_addrlen));
    freeaddrinfo(res);
    if (rc != 0 && !sock::inProgress()) return std::nullopt;
    auto wait = [&](bool write) {
        while (!stop) {
            const int n = sock::wait(fd, write, std::min(100, msLeft(deadline)));
            if (n > 0) return true;
            if (n < 0 && !sock::interrupted()) return false;
            if (msLeft(deadline) == 0) return false;
        }
        return false;
    };
    if (!wait(true)) return std::nullopt;
    int err = 0;
    SockLen el = sizeof err;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &el) != 0 || err != 0) return std::nullopt;
    if (localIp) {
        Addr self;
        self.len = sizeof self.ss;
        char h[NI_MAXHOST] = "";
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&self.ss), &self.len) == 0 &&
            getnameinfo(reinterpret_cast<sockaddr*>(&self.ss), self.len, h, sizeof h, nullptr, 0, NI_NUMERICHOST) == 0)
            *localIp = h;
    }
    for (std::size_t sent = 0; sent < request.size();) {
        if (!wait(true)) return std::nullopt;
        const auto n = send(fd, request.data() + sent, int(request.size() - sent), sock::kNoSignal);
        if (n < 0 && !sock::wouldBlock()) return std::nullopt;
        if (n > 0) sent += std::size_t(n);
    }
    std::string out;
    char buf[4096];
    while (out.size() < (1u << 20)) {
        if (!wait(false)) return out.empty() ? std::nullopt : std::optional(out); // some routers never close
        const auto n = recv(fd, buf, sizeof buf, 0);
        if (n == 0) break;
        if (n < 0 && !sock::wouldBlock()) return std::nullopt;
        if (n > 0) out.append(buf, std::size_t(n));
    }
    // Transfer-Encoding: chunked (HTTP/1.1 servers do it even to HTTP/1.0): chunk-size lines would split XML tags.
    const auto h = out.find("\r\n\r\n");
    if (h == std::string::npos) return out;
    bool chunked = false;
    for (std::size_t p = 0; p < h;) {
        auto e = out.find("\r\n", p);
        std::string_view line = std::string_view(out).substr(p, e - p);
        if (istarts(line, "Transfer-Encoding:"))
            for (std::size_t i = 18; i + 7 <= line.size(); ++i) chunked |= ieq(line.substr(i, 7), "chunked");
        p = e + 2;
    }
    if (!chunked) return out;
    std::string joined = out.substr(0, h + 4);
    for (std::size_t p = h + 4; p < out.size();) {
        std::size_t size = 0;
        const auto [end, ec] = std::from_chars(out.data() + p, out.data() + out.size(), size, 16);
        const auto e = out.find("\r\n", p);
        if (ec != std::errc() || size == 0 || e == std::string::npos) break;
        joined.append(out, e + 2, size); // a truncated last chunk keeps what came
        p = e + 2 + size + 2;
    }
    return joined;
}

std::string hostHeader(const HttpUrl& u) { return (u.host.find(':') != std::string::npos ? "[" + u.host + "]" : u.host) + ":" + u.port; }

std::optional<std::string> soap(const std::string& controlUrl, const std::string& serviceType, std::string_view action,
                                const std::vector<std::pair<std::string, std::string>>& args, const std::atomic<bool>& stop, int timeoutMs = 3000) {
    const auto u = parseHttpUrl(controlUrl);
    if (!u) return std::nullopt;
    const std::string body = soapBody(serviceType, action, args);
    const std::string req = std::format("POST {} HTTP/1.0\r\nHost: {}\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"{}#{}\"\r\n"
                                        "Content-Length: {}\r\nConnection: close\r\n\r\n{}",
                                        u->path, hostHeader(*u), serviceType, action, body.size(), body);
    return http(*u, req, timeoutMs, stop);
}

std::string soapError(const std::optional<std::string>& r) {
    if (!r) return "no answer from the router";
    const std::string_view b = httpBody(*r);
    auto code = xmlText(b, "errorCode"), desc = xmlText(b, "errorDescription");
    if (code) return std::format("router error {}{}{}", *code, desc ? " " : "", desc.value_or(""));
    return std::format("router answered HTTP {}", httpStatus(*r));
}

} // namespace

P2pHost::P2pHost(UdpTransport& t, P2pConfig cfg) : t_(t), cfg_(std::move(cfg)), port_(t.port()) { thread_ = std::thread([this] { worker(); }); }

P2pHost::~P2pHost() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (!controlUrl_.empty()) { // DeletePortMapping (the router answered moments ago: a short timeout)
        std::atomic<bool> never{false};
        const auto r = soap(controlUrl_, serviceType_, "DeletePortMapping",
                            {{"NewRemoteHost", ""}, {"NewExternalPort", std::to_string(upnpPort_)}, {"NewProtocol", "UDP"}}, never, 1500);
        log::info("net: UPnP DeletePortMapping UDP {}: {}", upnpPort_, r && httpStatus(*r) == 200 ? "done" : soapError(r));
    }
    if (pcpFd_ >= 0) { // lifetime 0; not waited for: if the datagram is lost the lease still runs out
        send(sock::Handle(pcpFd_), reinterpret_cast<const char*>(pcpDelete_.data()), int(pcpDelete_.size()), sock::kNoSignal);
        log::info("net: PCP / NAT-PMP mapping of UDP {} deleted", port_);
        sock::close(sock::Handle(pcpFd_));
    }
}

void P2pHost::worker() {
    // STUN servers (RFC 8489 public ones): one address per family each.
    std::vector<Addr> servers;
    for (const std::string& hp : cfg_.stunServers) {
        if (stop_) return;
        const auto colon = hp.rfind(':');
        if (colon == std::string::npos) continue;
        std::string host = hp.substr(0, colon), port = hp.substr(colon + 1);
        if (host.size() > 2 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
        addrinfo hints{}, *res = nullptr;
        hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0) continue;
        bool have4 = false, have6 = false;
        for (addrinfo* r = res; r; r = r->ai_next) {
            bool& have = r->ai_family == AF_INET ? have4 : have6;
            if (have || (r->ai_family != AF_INET && r->ai_family != AF_INET6)) continue;
            have = true;
            Addr a;
            std::memcpy(&a.ss, r->ai_addr, r->ai_addrlen);
            a.len = SockLen(r->ai_addrlen);
            servers.push_back(a);
        }
        freeaddrinfo(res);
    }
    {
        std::lock_guard l(m_);
        stunServers_ = std::move(servers);
        resolved_ = true;
    }
    std::string why;
    if (mapUpnp(why) || mapPcp(why) || stop_) return;
    log::info("net: port mapping failed: {}", why);
    std::lock_guard l(m_);
    info_.upnp = Upnp::Failed, info_.upnpError = std::move(why);
}

void P2pHost::mapped(const char* mapper, std::uint16_t port, std::optional<std::string> routerIp, std::string localIp) {
    std::lock_guard l(m_);
    info_.upnp = Upnp::Mapped, info_.mapper = mapper, info_.mappedPort = port, info_.localIp = std::move(localIp);
    if (routerIp && !routerIp->empty()) info_.routerIp = std::move(routerIp);
}

bool P2pHost::mapUpnp(std::string& why) {
    // SSDP M-SEARCH (UDA 1.0 section 1.3.2): every gateway on the LAN answers with its description's LOCATION.
    std::vector<std::string> locations;
    if (!cfg_.igdDescription.empty()) locations.push_back(cfg_.igdDescription);
    else {
        {
            std::lock_guard l(m_);
            ssdpWanted_ = true; // poll() searches from the game's own socket too (see ssdpFound_)
        }
        const sock::Handle fd = sock::open(AF_INET, SOCK_DGRAM);
        if (fd == sock::kInvalid) return why = "UPnP: no UDP socket for SSDP", false;
        const int ttl = 2;
        setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&ttl), sizeof ttl);
        sockaddr_in to{};
        to.sin_family = AF_INET, to.sin_port = htons(1900);
        inet_pton(AF_INET, "239.255.255.250", &to.sin_addr);
        // Also unicast to the default gateway: a host firewall lets its reply in as related traffic, while answers to
        // the multicast search are unrelated unicast datagrams that stateful firewalls (ufw's default) drop.
        sockaddr_in gw = to;
        const auto gwIp = sock::defaultGateway();
        if (gwIp) gw.sin_addr.s_addr = *gwIp;
        for (const char* st : kSsdpTargets) {
            const std::string q = ssdpSearch(st);
            sendto(fd, q.data(), int(q.size()), sock::kNoSignal, reinterpret_cast<sockaddr*>(&to), sizeof to);
            if (gwIp) sendto(fd, q.data(), int(q.size()), sock::kNoSignal, reinterpret_cast<sockaddr*>(&gw), sizeof gw);
        }
        auto deadline = Clock::now() + std::chrono::milliseconds(2500);
        auto found = [&](std::string loc) {
            if (std::ranges::find(locations, loc) != locations.end()) return;
            if (locations.empty()) deadline = std::min(deadline, Clock::now() + std::chrono::milliseconds(300)); // others answer together
            locations.push_back(std::move(loc));
        };
        while (!stop_ && msLeft(deadline) > 0) {
            {
                std::lock_guard l(m_);
                for (std::string& loc : ssdpFound_) found(std::move(loc));
                ssdpFound_.clear();
            }
            if (sock::wait(fd, false, std::min(100, msLeft(deadline))) <= 0) continue;
            char buf[2048];
            const auto n = recv(fd, buf, sizeof buf, 0);
            if (n <= 0) continue;
            if (auto loc = ssdpLocation({buf, std::size_t(n)})) found(std::move(*loc));
        }
        sock::close(fd);
    }
    if (stop_) return true;
    if (locations.empty())
        return why = std::format("UPnP: no router answered (a firewall on this computer may drop the replies unless UDP port {} is allowed)", port_), false;
    why = "UPnP: no WANIPConnection service on the router";
    for (const auto& loc : locations) {
        const auto u = parseHttpUrl(loc);
        if (!u || stop_) continue;
        std::string localIp;
        const auto desc = http(*u, std::format("GET {} HTTP/1.0\r\nHost: {}\r\nConnection: close\r\n\r\n", u->path, hostHeader(*u)), 3000, stop_, &localIp);
        if (!desc || httpStatus(*desc) != 200) { why = "UPnP: cannot read the router description " + loc; continue; }
        const auto svc = igdService(httpBody(*desc), loc);
        if (!svc || localIp.empty()) continue;
        std::uint16_t ext = port_;
        auto add = [&](const char* action, int lease) {
            return soap(svc->controlUrl, svc->serviceType, action,
                        {{"NewRemoteHost", ""}, {"NewExternalPort", std::to_string(ext)}, {"NewProtocol", "UDP"},
                         {"NewInternalPort", std::to_string(port_)}, {"NewInternalClient", localIp}, {"NewEnabled", "1"},
                         {"NewPortMappingDescription", "Golazo99"}, {"NewLeaseDuration", std::to_string(lease)}},
                        stop_);
        };
        // A finite lease (a crashed game's mapping expires); IGD:2 takes 1..604800 s and refuses 0 / anything longer.
        int lease = std::clamp(cfg_.leaseSeconds, 120, 604800);
        std::optional<std::string> r;
        if (!svc->serviceType.ends_with(":1")) { // IGD:2: AddAnyPortMapping reserves our port, or a free one if it is taken
            r = add("AddAnyPortMapping", lease);
            const auto reserved = r && httpStatus(*r) == 200 ? xmlText(httpBody(*r), "NewReservedPort") : std::nullopt;
            unsigned v = 0;
            if (reserved && std::from_chars(reserved->data(), reserved->data() + reserved->size(), v).ec == std::errc() && v > 0 && v < 65536)
                ext = std::uint16_t(v);
            else if (!r || httpStatus(*r) != 200 || reserved) r.reset(); // refused or garbled: AddPortMapping instead
        }
        if (!r) r = add("AddPortMapping", lease);
        if (r && httpStatus(*r) != 200 && xmlText(httpBody(*r), "errorCode") == "725") // OnlyPermanentLeasesSupported (IGD:1)
            lease = 0, r = add("AddPortMapping", 0);
        if (!r || httpStatus(*r) != 200) { why = "UPnP: " + soapError(r); continue; }
        const auto extIp = soap(svc->controlUrl, svc->serviceType, "GetExternalIPAddress", {}, stop_);
        std::optional<std::string> ip;
        if (extIp && httpStatus(*extIp) == 200) ip = xmlText(httpBody(*extIp), "NewExternalIPAddress");
        log::info("net: UPnP mapped UDP {} -> {}:{} on {} (external {})", ext, localIp, port_, svc->controlUrl, ip.value_or("?"));
        controlUrl_ = svc->controlUrl, serviceType_ = svc->serviceType, upnpPort_ = ext;
        mapped("UPnP", ext, ip, localIp);
        while (lease > 0 && !stop_) { // renew at half the lease until the service closes (AddPortMapping updates our own entry)
            for (auto until = Clock::now() + std::chrono::seconds(lease / 2); !stop_ && Clock::now() < until;)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (!stop_) {
                const auto rr = add("AddPortMapping", lease);
                log::info("net: UPnP renewed UDP {}: {}", ext, rr && httpStatus(*rr) == 200 ? "done" : soapError(rr));
            }
        }
        return true;
    }
    return false;
}

bool P2pHost::mapPcp(std::string& why) {
    std::optional<Addr> server;
    if (!cfg_.pcpServer.empty()) server = Addr::parse(cfg_.pcpServer, kPcpPort);
    else if (const auto gw = sock::defaultGateway()) server = addr4(ntohl(*gw), kPcpPort);
    if (!server || server->ss.ss_family != AF_INET) return why += "; PCP / NAT-PMP: no IPv4 gateway", false;
    const sock::Handle fd = sock::open(AF_INET, SOCK_DGRAM);
    sockaddr_in self{};
    SockLen sl = sizeof self;
    if (fd == sock::kInvalid || connect(fd, reinterpret_cast<const sockaddr*>(&server->ss), server->len) != 0 ||
        getsockname(fd, reinterpret_cast<sockaddr*>(&self), &sl) != 0) {
        if (fd != sock::kInvalid) sock::close(fd);
        return why += "; PCP / NAT-PMP: no socket to " + server->str(), false;
    }
    PcpNonce nonce;
    std::random_device rd;
    for (auto& b : nonce) b = std::uint8_t(rd());
    // Resent at 250 ms, doubling (RFC 6887 8.1.1, RFC 6886 3.1), three times: an answer comes at once or never.
    // A gateway without the service mostly says so with an ICMP port unreachable (ECONNREFUSED).
    auto exchange = [&](const std::vector<std::uint8_t>& req, auto accept) -> std::optional<PmpAnswer> {
        for (int i = 0, wait = 250; i < 3 && !stop_; ++i, wait *= 2) {
            send(fd, reinterpret_cast<const char*>(req.data()), int(req.size()), sock::kNoSignal);
            for (const auto until = Clock::now() + std::chrono::milliseconds(wait); !stop_ && msLeft(until) > 0;) {
                if (sock::wait(fd, false, std::min(100, msLeft(until))) <= 0) continue;
                std::uint8_t buf[1100];
                const auto n = recv(fd, reinterpret_cast<char*>(buf), sizeof buf, 0);
                if (n < 0 && sock::refused()) return std::nullopt;
                if (n > 0)
                    if (auto a = pmpAnswer({buf, std::size_t(n)}, nonce, port_); a && accept(*a)) return a;
            }
        }
        return std::nullopt;
    };
    auto isMap = [](const PmpAnswer& a) { return a.result != 0 || a.externalPort != 0; }; // not an address answer
    const std::uint32_t lease = std::uint32_t(std::max(cfg_.leaseSeconds, 120));
    const std::uint32_t clientIp = ntohl(self.sin_addr.s_addr);
    const char* mapper = "PCP";
    std::vector<std::uint8_t> req = pcpMapRequest(nonce, clientIp, port_, lease);
    auto a = exchange(req, isMap);
    if (!a || a->version == 0) { // no PCP: a NAT-PMP-only gateway refuses version 2 (older ones stay silent)
        mapper = "NAT-PMP", req = natPmpMapRequest(port_, lease);
        a = exchange(req, [&](const PmpAnswer& x) { return x.version == 0 && isMap(x); });
    }
    if (a && a->result == 0) // from here on the destructor deletes it, also when the host closes right now
        pcpFd_ = std::intptr_t(fd), pcpDelete_ = a->version == 2 ? pcpMapRequest(nonce, clientIp, port_, 0) : natPmpMapRequest(port_, 0);
    if (stop_) {
        if (pcpFd_ < 0) sock::close(fd);
        return true;
    }
    if (!a || a->result != 0) {
        why += a ? std::format("; {}: router error {}", mapper, a->result) : std::format("; PCP / NAT-PMP: no answer from {}", server->str());
        sock::close(fd);
        return false;
    }
    if (!a->externalIp)
        if (auto x = exchange(natPmpAddressRequest(), [](const PmpAnswer& y) { return y.version == 0 && y.externalIp; })) a->externalIp = x->externalIp;
    std::optional<std::string> ip;
    if (a->externalIp) {
        in_addr ia{};
        ia.s_addr = htonl(*a->externalIp);
        char s[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &ia, s, sizeof s)) ip = s;
    }
    log::info("net: {} mapped UDP {} -> external {}:{} for {} s by {}", mapper, port_, ip.value_or("?"), a->externalPort, a->lifetime, server->str());
    char self4[INET_ADDRSTRLEN] = "";
    inet_ntop(AF_INET, &self.sin_addr, self4, sizeof self4);
    mapped(mapper, a->externalPort, ip, self4);
    for (std::uint32_t life = a->lifetime; life > 0 && !stop_;) { // renew at half the granted lifetime
        for (auto until = Clock::now() + std::chrono::seconds(life / 2); !stop_ && Clock::now() < until;)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (stop_) break;
        const auto r = exchange(req, [&](const PmpAnswer& x) { return x.version == a->version && isMap(x); });
        log::info("net: {} renewed UDP {}: {}", mapper, port_, r && r->result == 0 ? "done" : r ? std::format("router error {}", r->result) : "no answer");
        if (r && r->result == 0) life = r->lifetime;
    }
    return true;
}

void P2pHost::poll(std::uint64_t now) {
    {
        std::lock_guard l(m_);
        if (std::exchange(ssdpWanted_, false))
            if (const auto to = Addr::parse("239.255.255.250", 1900))
                for (const char* st : kSsdpTargets) {
                    const std::string q = ssdpSearch(st);
                    t_.send(*to, {reinterpret_cast<const std::uint8_t*>(q.data()), q.size()});
                }
    }
    while (auto m = t_.takeStun()) {
        std::lock_guard l(m_);
        if (auto loc = ssdpLocation({reinterpret_cast<const char*>(m->second.data()), m->second.size()})) {
            if (std::ranges::find(ssdpFound_, *loc) == ssdpFound_.end()) ssdpFound_.push_back(std::move(*loc));
            continue;
        }
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            const auto a = stunMappedAddress(m->second, it->second);
            if (!a) continue;
            auto& slot = a->ss.ss_family == AF_INET ? info_.public4 : info_.public6;
            if (!slot) {
                slot = a;
                log::info("net: STUN {} sees this machine as {}", it->first.str(), a->str());
            }
            pending_.erase(it);
            break;
        }
    }
    std::lock_guard l(m_);
    if (!resolved_ || info_.stunDone) return;
    if (tries_ == 0 && pending_.empty()) {
        std::random_device rd;
        for (const auto& s : stunServers_) {
            StunTxn txn;
            for (auto& b : txn) b = std::uint8_t(rd());
            pending_.emplace_back(s, txn);
        }
    }
    // Done when each family has an answer or nothing is pending, else after 5 tries 0.5 s apart.
    const bool v4Pending = std::ranges::any_of(pending_, [](auto& p) { return p.first.ss.ss_family == AF_INET; });
    const bool v6Pending = std::ranges::any_of(pending_, [](auto& p) { return p.first.ss.ss_family == AF_INET6; });
    if ((!v4Pending || info_.public4) && (!v6Pending || info_.public6)) { info_.stunDone = true; return; }
    if (now < nextSend_) return;
    if (tries_ >= 5) { info_.stunDone = true; return; }
    for (const auto& [to, txn] : pending_) t_.send(to, stunRequest(txn));
    ++tries_, nextSend_ = now + 500;
}

P2pHost::Info P2pHost::info() const {
    std::lock_guard l(m_);
    return info_;
}

std::optional<Addr> P2pHost::reachable4() const {
    std::lock_guard l(m_);
    if (info_.public4) {
        Addr a = *info_.public4;
        if (info_.upnp == Upnp::Mapped) reinterpret_cast<sockaddr_in&>(a.ss).sin_port = htons(info_.mappedPort);
        return a;
    }
    if (info_.upnp == Upnp::Mapped && info_.routerIp) {
        in_addr ia{};
        if (inet_pton(AF_INET, info_.routerIp->c_str(), &ia) == 1) return addr4(ntohl(ia.s_addr), info_.mappedPort);
    }
    return std::nullopt;
}

} // namespace f99::net
