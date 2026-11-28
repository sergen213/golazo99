#include "f99/net/p2p.hpp"

#include "f99/log.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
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

std::string encodeJoinCode(std::uint32_t ipv4, std::uint16_t port) {
    const std::uint64_t v = std::uint64_t(ipv4) << 16 | port;
    std::string s;
    for (int i = 0; i < 10; ++i) {
        if (i == 5) s += '-';
        s += kCrockford[(v >> (45 - 5 * i)) & 31];
    }
    return s;
}

std::optional<std::pair<std::uint32_t, std::uint16_t>> decodeJoinCode(std::string_view code) {
    code = trim(code);
    if (code.size() != 11 || (code[5] != '-' && code[5] != ' ')) return std::nullopt;
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < code.size(); ++i) {
        if (i == 5) continue;
        char c = char(std::toupper(std::uint8_t(code[i])));
        if (c == 'I' || c == 'L') c = '1';
        else if (c == 'O') c = '0';
        const char* p = std::strchr(kCrockford, c);
        if (!c || !p) return std::nullopt;
        v = v << 5 | std::uint64_t(p - kCrockford);
    }
    const auto ip = std::uint32_t(v >> 16);
    const auto port = std::uint16_t(v & 0xFFFF);
    if (v >> 48 || ip == 0 || port == 0) return std::nullopt;
    return std::pair{ip, port};
}

std::optional<Addr> parseJoinTarget(const std::string& text, std::uint16_t defaultPort) {
    const std::string t(trim(text));
    if (t.empty()) return std::nullopt;
    if (auto c = decodeJoinCode(t)) return addr4(c->first, c->second);
    return Addr::parse(t, defaultPort);
}

std::optional<std::string> joinCode(const Addr& a) {
    if (a.ss.ss_family != AF_INET) return std::nullopt;
    return encodeJoinCode(ntohl(reinterpret_cast<const sockaddr_in&>(a.ss).sin_addr.s_addr), a.port());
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

// ---- P2pHost -----------------------------------------------------------------------------------------------------

namespace {

using Clock = std::chrono::steady_clock;

int msLeft(Clock::time_point deadline) {
    return int(std::max<long long>(0, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count()));
}

// One HTTP/1.0 exchange (no chunked bodies), the whole of it within `timeoutMs`. `localIp` = this end's address.
std::optional<std::string> http(const HttpUrl& u, const std::string& request, int timeoutMs, const std::atomic<bool>& stop, std::string* localIp = nullptr) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    addrinfo hints{}, *res = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICSERV;
    if (getaddrinfo(u.host.c_str(), u.port.c_str(), &hints, &res) != 0 || !res) return std::nullopt;
    const int fd = socket(res->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return freeaddrinfo(res), std::nullopt;
    struct Closer {
        int fd;
        ~Closer() { close(fd); }
    } closer{fd};
    const int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc != 0 && errno != EINPROGRESS) return std::nullopt;
    auto wait = [&](short ev) {
        while (!stop) {
            pollfd p{fd, ev, 0};
            const int n = poll(&p, 1, std::min(100, msLeft(deadline)));
            if (n > 0) return true;
            if (n < 0 && errno != EINTR) return false;
            if (msLeft(deadline) == 0) return false;
        }
        return false;
    };
    if (!wait(POLLOUT)) return std::nullopt;
    int err = 0;
    socklen_t el = sizeof err;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) return std::nullopt;
    if (localIp) {
        sockaddr_storage ss{};
        socklen_t l = sizeof ss;
        char h[NI_MAXHOST] = "";
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&ss), &l) == 0 && getnameinfo(reinterpret_cast<sockaddr*>(&ss), l, h, sizeof h, nullptr, 0, NI_NUMERICHOST) == 0) *localIp = h;
    }
    for (std::size_t sent = 0; sent < request.size();) {
        if (!wait(POLLOUT)) return std::nullopt;
        const ssize_t n = send(fd, request.data() + sent, request.size() - sent, MSG_NOSIGNAL);
        if (n < 0 && errno != EAGAIN) return std::nullopt;
        if (n > 0) sent += std::size_t(n);
    }
    std::string out;
    char buf[4096];
    while (out.size() < (1u << 20)) {
        if (!wait(POLLIN)) return out.empty() ? std::nullopt : std::optional(out); // some routers never close
        const ssize_t n = recv(fd, buf, sizeof buf, 0);
        if (n == 0) break;
        if (n < 0 && errno != EAGAIN) return std::nullopt;
        if (n > 0) out.append(buf, std::size_t(n));
    }
    return out;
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
                            {{"NewRemoteHost", ""}, {"NewExternalPort", std::to_string(port_)}, {"NewProtocol", "UDP"}}, never, 1500);
        log::info("net: UPnP DeletePortMapping UDP {}: {}", port_, r && httpStatus(*r) == 200 ? "done" : soapError(r));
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
            a.len = socklen_t(r->ai_addrlen);
            servers.push_back(a);
        }
        freeaddrinfo(res);
    }
    {
        std::lock_guard l(m_);
        stunServers_ = std::move(servers);
        resolved_ = true;
    }
    auto fail = [this](std::string why) {
        log::info("net: UPnP: {}", why);
        std::lock_guard l(m_);
        info_.upnp = Upnp::Failed, info_.upnpError = std::move(why);
    };
    // SSDP M-SEARCH (UDA 1.0 section 1.3.2): every gateway on the LAN answers with its description's LOCATION.
    std::vector<std::string> locations;
    if (!cfg_.igdDescription.empty()) locations.push_back(cfg_.igdDescription);
    else {
        const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) return fail("no UDP socket for SSDP");
        const int ttl = 2;
        setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
        sockaddr_in to{};
        to.sin_family = AF_INET, to.sin_port = htons(1900);
        inet_pton(AF_INET, "239.255.255.250", &to.sin_addr);
        // Also unicast to the default gateway: a host firewall lets its reply in as related traffic, while answers to
        // the multicast search are unrelated unicast datagrams that stateful firewalls (ufw's default) drop.
        sockaddr_in gw = to;
        bool haveGw = false;
        if (std::FILE* f = std::fopen("/proc/net/route", "r")) { // Linux: "Iface Destination Gateway ..." in hex
            char line[256], ifn[64];
            unsigned dst = 1, via = 0;
            while (!haveGw && std::fgets(line, sizeof line, f))
                if (std::sscanf(line, "%63s %x %x", ifn, &dst, &via) == 3 && dst == 0 && via != 0) gw.sin_addr.s_addr = via, haveGw = true;
            std::fclose(f);
        }
        for (const char* st : {"urn:schemas-upnp-org:device:InternetGatewayDevice:1", "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
                               "urn:schemas-upnp-org:service:WANIPConnection:1", "urn:schemas-upnp-org:service:WANPPPConnection:1"}) {
            const std::string q = ssdpSearch(st);
            sendto(fd, q.data(), q.size(), MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&to), sizeof to);
            if (haveGw) sendto(fd, q.data(), q.size(), MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&gw), sizeof gw);
        }
        auto deadline = Clock::now() + std::chrono::milliseconds(2500);
        while (!stop_ && msLeft(deadline) > 0) {
            pollfd p{fd, POLLIN, 0};
            if (::poll(&p, 1, std::min(100, msLeft(deadline))) <= 0) continue;
            char buf[2048];
            const ssize_t n = recv(fd, buf, sizeof buf, 0);
            if (n <= 0) continue;
            if (auto loc = ssdpLocation({buf, std::size_t(n)}); loc && std::ranges::find(locations, *loc) == locations.end()) {
                if (locations.empty()) deadline = std::min(deadline, Clock::now() + std::chrono::milliseconds(300)); // others answer together
                locations.push_back(*loc);
            }
        }
        close(fd);
    }
    if (stop_) return;
    if (locations.empty()) return fail("no UPnP router answered");
    std::string why = "no WANIPConnection service on the router";
    for (const auto& loc : locations) {
        const auto u = parseHttpUrl(loc);
        if (!u || stop_) continue;
        std::string localIp;
        const auto desc = http(*u, std::format("GET {} HTTP/1.0\r\nHost: {}\r\nConnection: close\r\n\r\n", u->path, hostHeader(*u)), 3000, stop_, &localIp);
        if (!desc || httpStatus(*desc) != 200) { why = "cannot read the router description " + loc; continue; }
        const auto svc = igdService(httpBody(*desc), loc);
        if (!svc || localIp.empty()) continue;
        auto add = [&](const char* lease) {
            return soap(svc->controlUrl, svc->serviceType, "AddPortMapping",
                        {{"NewRemoteHost", ""}, {"NewExternalPort", std::to_string(port_)}, {"NewProtocol", "UDP"},
                         {"NewInternalPort", std::to_string(port_)}, {"NewInternalClient", localIp}, {"NewEnabled", "1"},
                         {"NewPortMappingDescription", "Golazo99"}, {"NewLeaseDuration", lease}},
                        stop_);
        };
        int lease = cfg_.leaseSeconds; // a finite lease: a crashed game's mapping expires
        auto r = add(std::to_string(lease).c_str());
        if (r && httpStatus(*r) != 200 && xmlText(httpBody(*r), "errorCode") == "725") // OnlyPermanentLeasesSupported (IGD:1)
            lease = 0, r = add("0");
        if (!r || httpStatus(*r) != 200) { why = soapError(r); continue; }
        const auto ext = soap(svc->controlUrl, svc->serviceType, "GetExternalIPAddress", {}, stop_);
        std::optional<std::string> ip;
        if (ext && httpStatus(*ext) == 200) ip = xmlText(httpBody(*ext), "NewExternalIPAddress");
        log::info("net: UPnP mapped UDP {} -> {}:{} on {} (external {})", port_, localIp, port_, svc->controlUrl, ip.value_or("?"));
        controlUrl_ = svc->controlUrl, serviceType_ = svc->serviceType;
        {
            std::lock_guard l(m_);
            info_.upnp = Upnp::Mapped;
            if (ip && !ip->empty()) info_.routerIp = *ip;
        }
        while (lease > 0 && !stop_) { // renew at half the lease until the service closes
            for (auto until = Clock::now() + std::chrono::seconds(lease / 2); !stop_ && Clock::now() < until;)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (!stop_) {
                const auto rr = add(std::to_string(lease).c_str());
                log::info("net: UPnP renewed UDP {}: {}", port_, rr && httpStatus(*rr) == 200 ? "done" : soapError(rr));
            }
        }
        return;
    }
    fail(why);
}

void P2pHost::poll(std::uint64_t now) {
    while (auto m = t_.takeStun()) {
        std::lock_guard l(m_);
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
        if (info_.upnp == Upnp::Mapped) reinterpret_cast<sockaddr_in&>(a.ss).sin_port = htons(port_);
        return a;
    }
    if (info_.upnp == Upnp::Mapped && info_.routerIp) {
        in_addr ia{};
        if (inet_pton(AF_INET, info_.routerIp->c_str(), &ia) == 1) return addr4(ntohl(ia.s_addr), port_);
    }
    return std::nullopt;
}

} // namespace f99::net
