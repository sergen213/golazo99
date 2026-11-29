#include "f99/net/transport.hpp"

#include "f99/net/p2p.hpp"

#include "sock.hpp"

#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace f99::net {

std::optional<Addr> Addr::parse(const std::string& text, std::uint16_t defaultPort) {
    std::string host = text, port = std::to_string(defaultPort);
    if (!host.empty() && host[0] == '[') { // [v6]:port
        const auto e = host.find(']');
        if (e == std::string::npos) return std::nullopt;
        if (e + 1 < host.size() && host[e + 1] == ':') port = host.substr(e + 2);
        host = host.substr(1, e - 1);
    } else if (const auto c = host.rfind(':'); c != std::string::npos && host.find(':') == c) { // host:port (one colon)
        port = host.substr(c + 1);
        host = host.substr(0, c);
    }
    addrinfo hints{}, *res = nullptr;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) return std::nullopt;
    Addr a;
    std::memcpy(&a.ss, res->ai_addr, res->ai_addrlen);
    a.len = SockLen(res->ai_addrlen);
    freeaddrinfo(res);
    return a;
}

std::string Addr::str() const {
    char h[NI_MAXHOST] = "?", s[NI_MAXSERV] = "?";
    getnameinfo(reinterpret_cast<const sockaddr*>(&ss), len, h, sizeof h, s, sizeof s, NI_NUMERICHOST | NI_NUMERICSERV);
    return ss.ss_family == AF_INET6 ? std::string("[") + h + "]:" + s : std::string(h) + ":" + s;
}

std::uint16_t Addr::port() const {
    if (ss.ss_family == AF_INET) return ntohs(reinterpret_cast<const sockaddr_in&>(ss).sin_port);
    if (ss.ss_family == AF_INET6) return ntohs(reinterpret_cast<const sockaddr_in6&>(ss).sin6_port);
    return 0;
}

bool Addr::operator==(const Addr& o) const { return len == o.len && std::memcmp(&ss, &o.ss, len) == 0; }

namespace {

#ifdef _WIN32
static_assert(sizeof(SockStorage) == sizeof(sockaddr_storage) && alignof(SockStorage) == alignof(sockaddr_storage) &&
              offsetof(sockaddr_storage, ss_family) == 0);
#endif

struct BindError {
    bool inUse = false;
    std::string text;
};

std::intptr_t openSocket(int family, std::uint16_t port, BindError& err) {
    const sock::Handle fd = sock::open(family, SOCK_DGRAM);
    if (fd == sock::kInvalid) return err.text = sock::lastErrorText(), -1;
    const int one = 1; // no SO_REUSEADDR: a second game on the same UDP port must fail, not steal datagrams
    const auto* on = reinterpret_cast<const char*>(&one);
    int rc;
    if (family == AF_INET) {
        setsockopt(fd, SOL_SOCKET, SO_BROADCAST, on, sizeof one); // as ipxopensocket 0x547D50
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        rc = bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    } else {
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, on, sizeof one); // IPv4 has its own socket
        sockaddr_in6 a{};
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(port);
        a.sin6_addr = in6addr_any;
        rc = bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    }
    if (rc != 0) {
        err = {sock::addressInUse(), sock::lastErrorText()}; // before close() can change the error
        sock::close(fd);
        return -1;
    }
    return std::intptr_t(fd);
}

std::uint16_t boundPort(std::intptr_t fd) {
    Addr a;
    a.len = sizeof a.ss;
    if (getsockname(sock::Handle(fd), reinterpret_cast<sockaddr*>(&a.ss), &a.len) != 0) return 0;
    return a.port();
}

void sendTo(std::intptr_t fd, std::span<const std::uint8_t> data, const void* to, SockLen len) { // loss is the protocol's job
    sendto(sock::Handle(fd), reinterpret_cast<const char*>(data.data()), int(data.size()), sock::kNoSignal,
           static_cast<const sockaddr*>(to), len);
}

} // namespace

UdpTransport::UdpTransport(std::uint16_t port) {
    const std::uint16_t asked = port;
    BindError e4, e6;
    fd4_ = openSocket(AF_INET, port, e4);
    if (fd4_ >= 0 && port == 0) port = boundPort(fd4_); // the IPv6 socket takes the same ephemeral port
    fd6_ = openSocket(AF_INET6, port, e6);
    // A port another game holds for one family is busy for both (on Windows a game's IPv6 socket may be missing,
    // and a half-bound transport would not reach it over IPv4). An ephemeral port taken for IPv6 only drops IPv6.
    if ((fd4_ < 0 && fd6_ < 0) || (asked != 0 && (e4.inUse || e6.inUse))) {
        if (fd4_ >= 0) sock::close(sock::Handle(fd4_));
        if (fd6_ >= 0) sock::close(sock::Handle(fd6_));
        fd4_ = fd6_ = -1;
        throw std::runtime_error("net: cannot bind UDP port " + std::to_string(port) + ": " + (e4.text.empty() ? e6.text : e4.text));
    }
    port_ = fd4_ >= 0 ? boundPort(fd4_) : boundPort(fd6_);
}

UdpTransport::~UdpTransport() {
    if (fd4_ >= 0) sock::close(sock::Handle(fd4_));
    if (fd6_ >= 0) sock::close(sock::Handle(fd6_));
}

void UdpTransport::send(const Addr& to, std::span<const std::uint8_t> data) {
    const std::intptr_t fd = to.ss.ss_family == AF_INET6 ? fd6_ : fd4_;
    if (fd >= 0) sendTo(fd, data, &to.ss, to.len);
}

std::optional<std::pair<Addr, std::vector<std::uint8_t>>> UdpTransport::recv() {
    for (std::intptr_t fd : {fd4_, fd6_}) {
        if (fd < 0) continue;
        std::vector<std::uint8_t> buf(65536);
        Addr from;
        from.len = sizeof from.ss;
        const auto n = recvfrom(sock::Handle(fd), reinterpret_cast<char*>(buf.data()), int(buf.size()), 0,
                                reinterpret_cast<sockaddr*>(&from.ss), &from.len);
        if (n < 0) continue;
        buf.resize(std::size_t(n));
        if (isStun(buf) || (n > 5 && std::memcmp(buf.data(), "HTTP/", 5) == 0)) { // STUN or an SSDP answer: never a game packet ("F99N")
            if (stun_.size() < 16) stun_.emplace_back(from, std::move(buf));
            return recv();
        }
        return std::pair{from, std::move(buf)};
    }
    return std::nullopt;
}

std::optional<std::pair<Addr, std::vector<std::uint8_t>>> UdpTransport::takeStun() {
    if (stun_.empty()) return std::nullopt;
    auto m = std::move(stun_.front());
    stun_.pop_front();
    return m;
}

void UdpTransport::broadcast(std::uint16_t port, std::span<const std::uint8_t> data) {
    if (fd4_ >= 0) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        sendTo(fd4_, data, &a, sizeof a);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // limited broadcast does not loop back on every system
        sendTo(fd4_, data, &a, sizeof a);
    }
    if (fd6_ >= 0)
        sock::forEachInterface([&](unsigned index) { // link-local multicast needs an interface per send
            sockaddr_in6 a{};
            a.sin6_family = AF_INET6;
            a.sin6_port = htons(port);
            inet_pton(AF_INET6, "ff02::1", &a.sin6_addr);
            a.sin6_scope_id = index;
            sendTo(fd6_, data, &a, sizeof a);
        });
}

void LossyTransport::send(const Addr& to, std::span<const std::uint8_t> data) {
    std::uniform_real_distribution<double> u(0, 1);
    if (u(rng_) < drop_) {
        ++dropped;
        return;
    }
    const int copies = u(rng_) < dup_ ? (++duplicated, 2) : 1;
    for (int c = 0; c < copies; ++c) {
        if (u(rng_) < reorder_) {
            ++reordered;
            held_.emplace_back(to, std::vector<std::uint8_t>(data.begin(), data.end()));
            continue;
        }
        inner_.send(to, data);
        while (!held_.empty()) { // held datagrams arrive after this later one
            inner_.send(held_.front().first, held_.front().second);
            held_.pop_front();
        }
    }
}

} // namespace f99::net
