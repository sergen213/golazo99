#pragma once
// Datagram transports: UDP over IPv4 and IPv6 (the original used IPX datagrams on socket 0x452,
// ipxopensocket 0x547D50 / Net_ipxBind 0x548330, with SO_BROADCAST for game discovery), and a
// test decorator that drops, duplicates and reorders datagrams.
#ifndef _WIN32
#include <sys/socket.h>
#endif

#include <cstdint>
#include <deque>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace f99::net {

#ifdef _WIN32
// Winsock's sockaddr_storage (ws2def.h) and socklen_t, declared here because <winsock2.h> drags <windows.h> and its
// macros (near, far, min, max) into every includer; net/src/udp.cpp checks the layout.
struct alignas(8) SockStorage {
    unsigned short ss_family;
    char ss_pad[126];
};
using SockLen = int;
#else
using SockStorage = sockaddr_storage;
using SockLen = socklen_t;
#endif

struct Addr {
    SockStorage ss{};
    SockLen len = 0;
    // "host" or "host:port" / "[v6]:port"; numeric or resolvable names. nullopt if unresolvable.
    static std::optional<Addr> parse(const std::string& text, std::uint16_t defaultPort);
    [[nodiscard]] std::string str() const;
    [[nodiscard]] std::uint16_t port() const;
    bool operator==(const Addr& o) const;
};

class Transport {
public:
    virtual ~Transport() = default;
    virtual void send(const Addr& to, std::span<const std::uint8_t> data) = 0;
    // One received datagram, nullopt when none is pending (never blocks).
    virtual std::optional<std::pair<Addr, std::vector<std::uint8_t>>> recv() = 0;
    // LAN discovery to every machine on `port` of this network; nothing where there is no such network.
    virtual void broadcast(std::uint16_t /*port*/, std::span<const std::uint8_t> /*data*/) {}
};

// Non-blocking UDP: an IPv4 and an IPv6 socket on the same port (either may be unavailable).
class UdpTransport final : public Transport {
public:
    explicit UdpTransport(std::uint16_t port = 0); // 0 = ephemeral; throws if neither family can bind
    ~UdpTransport() override;
    UdpTransport(const UdpTransport&) = delete;
    UdpTransport& operator=(const UdpTransport&) = delete;
    void send(const Addr& to, std::span<const std::uint8_t> data) override;
    std::optional<std::pair<Addr, std::vector<std::uint8_t>>> recv() override;
    // LAN discovery: IPv4 limited broadcast 255.255.255.255 and IPv6 all-nodes ff02::1 on `port`.
    void broadcast(std::uint16_t port, std::span<const std::uint8_t> data) override;
    [[nodiscard]] std::uint16_t port() const { return port_; }
    // STUN messages (net/p2p.hpp isStun) and SSDP answers ("HTTP/...") that recv() reads off the game's socket are set
    // aside here instead of being returned (port addition: an Internet host's public address and router, P2pHost); at most 16 are kept.
    std::optional<std::pair<Addr, std::vector<std::uint8_t>>> takeStun();

private:
    std::intptr_t fd4_ = -1, fd6_ = -1; // sockets (net/src/sock.hpp Handle)
    std::deque<std::pair<Addr, std::vector<std::uint8_t>>> stun_;
    std::uint16_t port_ = 0;
};

// Wraps a transport and loses / duplicates / delays outgoing datagrams (seeded, reproducible).
class LossyTransport final : public Transport {
public:
    LossyTransport(Transport& inner, double drop, double duplicate, double reorder, std::uint32_t seed)
        : inner_(inner), drop_(drop), dup_(duplicate), reorder_(reorder), rng_(seed) {}
    void send(const Addr& to, std::span<const std::uint8_t> data) override;
    std::optional<std::pair<Addr, std::vector<std::uint8_t>>> recv() override { return inner_.recv(); }
    void broadcast(std::uint16_t port, std::span<const std::uint8_t> data) override { inner_.broadcast(port, data); }
    std::size_t dropped = 0, duplicated = 0, reordered = 0;

private:
    Transport& inner_;
    double drop_, dup_, reorder_;
    std::mt19937 rng_;
    std::deque<std::pair<Addr, std::vector<std::uint8_t>>> held_; // released after a later datagram
};

} // namespace f99::net
