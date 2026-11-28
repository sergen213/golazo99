#pragma once
// Internet play without a server of ours (port addition; the 1998 game only knew IPX, modem and serial links,
// docs/NETWORK_PROTOCOL.md "Internet play"): join codes for a host's public IPv4 endpoint, STUN (RFC 5389) Binding
// requests sent from the game's own UDP socket to learn that endpoint, and a minimal UPnP-IGD client that maps the
// game's UDP port on the router. The parsers take untrusted bytes and return nullopt on anything malformed.
#include "f99/net/transport.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace f99::net {

// ---- Join codes: Crockford base32 of (IPv4 << 16 | port), 48 bits in 10 symbols (the top 2 bits zero), "XXXXX-XXXXX".
std::string encodeJoinCode(std::uint32_t ipv4, std::uint16_t port); // ipv4 in host byte order
// Case-insensitive, I/L read as 1 and O as 0, the dash may be a space; nullopt for anything else (wrong length,
// bad symbol, non-zero top bits, address 0 or port 0).
std::optional<std::pair<std::uint32_t, std::uint16_t>> decodeJoinCode(std::string_view code);
// The lobby's address entry / --net-join: a join code "XXXXX-XXXXX", else Addr::parse (host, host:port, [v6]:port).
std::optional<Addr> parseJoinTarget(const std::string& text, std::uint16_t defaultPort);
// Join code of an IPv4 address; nullopt for IPv6.
std::optional<std::string> joinCode(const Addr& a);

// ---- STUN (RFC 5389): Binding request / success response.
using StunTxn = std::array<std::uint8_t, 12>;
std::vector<std::uint8_t> stunRequest(const StunTxn& txn);
// A STUN message by its header (top two bits 0, magic cookie, length): game packets start with "F99N" and never match.
bool isStun(std::span<const std::uint8_t> msg);
// The XOR-MAPPED-ADDRESS (else MAPPED-ADDRESS) of a Binding success response to `txn`.
std::optional<Addr> stunMappedAddress(std::span<const std::uint8_t> msg, const StunTxn& txn);

// ---- UPnP IGD (UPnP Device Architecture 1.0, WANIPConnection:1/2, WANPPPConnection:1).
std::string ssdpSearch(std::string_view searchTarget); // M-SEARCH request text
// LOCATION of an SSDP response (HTTP/1.1 200), nullopt when absent.
std::optional<std::string> ssdpLocation(std::string_view response);
struct IgdService {
    std::string serviceType, controlUrl; // controlUrl absolute (http://host:port/path)
};
// The first WANIPConnection / WANPPPConnection service of a device description, its controlURL made absolute against
// URLBase or the description's own URL.
std::optional<IgdService> igdService(std::string_view descriptionXml, std::string_view descriptionUrl);
struct HttpUrl {
    std::string host, port = "80", path = "/";
};
std::optional<HttpUrl> parseHttpUrl(std::string_view url);
// SOAP envelope of `action` with the given (name, value) arguments.
std::string soapBody(std::string_view serviceType, std::string_view action, const std::vector<std::pair<std::string, std::string>>& args);
// Text of element `tag` (namespace prefixes ignored) in an XML document, nullopt when absent.
std::optional<std::string> xmlText(std::string_view xml, std::string_view tag);
// HTTP status code of a response ("HTTP/1.x 200 OK" -> 200), 0 when malformed; body after the blank line.
int httpStatus(std::string_view response);
std::string_view httpBody(std::string_view response);

// ---- Hosting on the Internet: the router mapping and the public address, never blocking the caller.
struct P2pConfig {
    std::vector<std::string> stunServers{"stun.l.google.com:19302", "stun.cloudflare.com:3478"}; // host:port / [v6]:port
    std::string igdDescription; // non-empty: this device description URL instead of SSDP discovery (a test's fake IGD)
    int leaseSeconds = 7200;    // AddPortMapping lease, renewed at half; 0 only for a router answering 725
};
// A worker thread resolves the STUN servers and runs the UPnP exchange (bounded timeouts); poll() sends the STUN
// requests from the game's socket and reads the answers the transport set aside (UdpTransport::takeStun). The
// mapping has a finite lease the worker renews; the destructor stops the worker and deletes it (at most ~2 s).
class P2pHost {
public:
    enum class Upnp { Searching, Mapped, Failed };
    struct Info {
        Upnp upnp = Upnp::Searching;
        std::string upnpError;               // why the mapping failed
        std::optional<std::string> routerIp; // GetExternalIPAddress
        std::optional<Addr> public4, public6; // STUN answers
        bool stunDone = false;               // every server answered or the retries ran out
    };
    explicit P2pHost(UdpTransport& t, P2pConfig cfg = {});
    ~P2pHost();
    P2pHost(const P2pHost&) = delete;
    P2pHost& operator=(const P2pHost&) = delete;
    void poll(std::uint64_t nowMs);
    [[nodiscard]] Info info() const;
    // The endpoint friends reach: the STUN IPv4 answer (its port replaced by the mapped one when UPnP worked), else
    // the router's external address with the mapped port.
    [[nodiscard]] std::optional<Addr> reachable4() const;

private:
    void worker();
    UdpTransport& t_;
    P2pConfig cfg_;
    std::uint16_t port_;
    mutable std::mutex m_;
    Info info_;
    std::vector<Addr> stunServers_; // filled by the worker
    bool resolved_ = false;
    std::vector<std::pair<Addr, StunTxn>> pending_;
    int tries_ = 0;
    std::uint64_t nextSend_ = 0;
    std::atomic<bool> stop_{false};
    std::string controlUrl_, serviceType_; // the mapping to delete (worker-owned until joined)
    std::thread thread_;
};

} // namespace f99::net
