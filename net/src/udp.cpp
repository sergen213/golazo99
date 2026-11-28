#include "f99/net/transport.hpp"

#include "f99/net/p2p.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <unistd.h>

#include <cerrno>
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
    a.len = socklen_t(res->ai_addrlen);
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

int openSocket(int family, std::uint16_t port) {
    const int fd = socket(family, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    const int one = 1; // no SO_REUSEADDR: a second game on the same UDP port must fail, not steal datagrams
    int rc;
    if (family == AF_INET) {
        setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one); // as ipxopensocket 0x547D50
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        rc = bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    } else {
        setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one); // IPv4 has its own socket
        sockaddr_in6 a{};
        a.sin6_family = AF_INET6;
        a.sin6_port = htons(port);
        a.sin6_addr = in6addr_any;
        rc = bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    }
    if (rc != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

std::uint16_t boundPort(int fd) {
    sockaddr_storage ss{};
    socklen_t l = sizeof ss;
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&ss), &l) != 0) return 0;
    Addr a;
    a.ss = ss, a.len = l;
    return a.port();
}

} // namespace

UdpTransport::UdpTransport(std::uint16_t port) {
    fd4_ = openSocket(AF_INET, port);
    if (fd4_ >= 0 && port == 0) port = boundPort(fd4_); // the IPv6 socket takes the same ephemeral port
    fd6_ = openSocket(AF_INET6, port);
    if (fd4_ < 0 && fd6_ < 0) throw std::runtime_error("net: cannot bind UDP port " + std::to_string(port) + ": " + std::strerror(errno));
    port_ = fd4_ >= 0 ? boundPort(fd4_) : boundPort(fd6_);
}

UdpTransport::~UdpTransport() {
    if (fd4_ >= 0) close(fd4_);
    if (fd6_ >= 0) close(fd6_);
}

void UdpTransport::send(const Addr& to, std::span<const std::uint8_t> data) {
    const int fd = to.ss.ss_family == AF_INET6 ? fd6_ : fd4_;
    if (fd >= 0) sendto(fd, data.data(), data.size(), MSG_NOSIGNAL, reinterpret_cast<const sockaddr*>(&to.ss), to.len); // datagram loss is the protocol's job
}

std::optional<std::pair<Addr, std::vector<std::uint8_t>>> UdpTransport::recv() {
    for (int fd : {fd4_, fd6_}) {
        if (fd < 0) continue;
        std::vector<std::uint8_t> buf(65536);
        Addr from;
        from.len = sizeof from.ss;
        const ssize_t n = recvfrom(fd, buf.data(), buf.size(), 0, reinterpret_cast<sockaddr*>(&from.ss), &from.len);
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
        sendto(fd4_, data.data(), data.size(), MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&a), sizeof a);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // limited broadcast does not loop back on every system
        sendto(fd4_, data.data(), data.size(), MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&a), sizeof a);
    }
    if (fd6_ >= 0) {
        if (struct if_nameindex* ifs = if_nameindex()) { // link-local multicast needs an interface per send
            for (struct if_nameindex* i = ifs; i->if_index; ++i) {
                sockaddr_in6 a{};
                a.sin6_family = AF_INET6;
                a.sin6_port = htons(port);
                inet_pton(AF_INET6, "ff02::1", &a.sin6_addr);
                a.sin6_scope_id = i->if_index;
                sendto(fd6_, data.data(), data.size(), MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&a), sizeof a);
            }
            if_freenameindex(ifs);
        }
    }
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
