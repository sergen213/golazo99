#pragma once
// Internet play without a server of ours (port addition; the 1998 game only knew IPX, modem and serial links,
// docs/NETWORK_PROTOCOL.md "Internet play"): join codes for a host's public IPv4 endpoint, STUN (RFC 5389) Binding
// requests sent from the game's own UDP socket to learn that endpoint, and minimal UPnP-IGD and PCP / NAT-PMP
// clients that map the game's UDP port on the router. The parsers take untrusted bytes and return nullopt on anything
// malformed.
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

// ---- Join codes: the host's public IPv4 endpoint plus the hosted game's secret key (Session::key), so a code works
// only for that one game. 15 bytes (IPv4, port, key, all big-endian, then a CRC-8 of the 14) in 24 Crockford base32
// symbols, "XXXXXX-XXXXXX-XXXXXX-XXXXXX".
struct JoinCode {
    std::uint32_t ipv4 = 0; // host byte order
    std::uint16_t port = 0;
    std::uint64_t key = 0;
};
std::string encodeJoinCode(const JoinCode& c);
// Case-insensitive, I/L read as 1 and O as 0, dashes and spaces anywhere ignored; nullopt for anything else (wrong
// length, bad symbol, CRC mismatch: a mistyped code, address / port / key 0).
std::optional<JoinCode> decodeJoinCode(std::string_view code);
// A key alone, 13 symbols (64 bits, the top symbol 0..15), for the "address/KEY" join form.
std::string encodeJoinKey(std::uint64_t key);
struct JoinTarget {
    Addr addr;
    std::uint64_t key = 0; // 0: none given (a host on the local network tells it, Session)
};
// The lobby's address entry / --net-join: a join code, else Addr::parse (host, host:port, [v6]:port) with an optional
// "/KEY" suffix.
std::optional<JoinTarget> parseJoinTarget(const std::string& text, std::uint16_t defaultPort);
// What a friend types to join `a` with `key`: the join code for IPv4, "[v6]:port/KEY" for IPv6.
std::string joinText(const Addr& a, std::uint64_t key);
// A fresh secret from the OS CSPRNG (std::random_device: getrandom on Linux, RtlGenRandom via rand_s on MinGW), never
// 0.
std::uint64_t randomKey();
// RFC 1918 / loopback / link-local IPv4, loopback / link-local / unique-local IPv6: a sender on this network.
bool isLocal(const Addr& a);
// Linux: a warning when ufw is active with a dropping input policy and no rule lets UDP `port` in (cheap file reads),
// or firewalld runs; Windows: a reminder about Windows Firewall. nullopt when nothing suggests a block.
std::optional<std::string> firewallWarning(std::uint16_t port);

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

// ---- PCP (RFC 6887) and its predecessor NAT-PMP (RFC 6886): one UDP exchange with the gateway's port 5351, for
// routers without UPnP IGD. Lifetimes in seconds; a lifetime of 0 deletes the mapping.
constexpr std::uint16_t kPcpPort = 5351;
using PcpNonce = std::array<std::uint8_t, 12>;
// PCP MAP request for UDP `port` (internal = suggested external) from `clientIp` (IPv4, host byte order).
std::vector<std::uint8_t> pcpMapRequest(const PcpNonce& nonce, std::uint32_t clientIp, std::uint16_t port, std::uint32_t lifetime);
std::vector<std::uint8_t> natPmpMapRequest(std::uint16_t port, std::uint32_t lifetime); // UDP
std::vector<std::uint8_t> natPmpAddressRequest();
struct PmpAnswer {
    int version = 0;                         // 2 PCP, 0 NAT-PMP (also a NAT-PMP-only gateway refusing a PCP request)
    int result = 0;                          // 0 success, else the protocol's result code
    std::uint16_t externalPort = 0;          // a map answer's assigned port (may differ from the requested one)
    std::uint32_t lifetime = 0;              // granted
    std::optional<std::uint32_t> externalIp; // PCP MAP / NAT-PMP address answer, host byte order
};
// An answer to a MAP request for UDP `port` (PCP: with `nonce`), a NAT-PMP address answer, or an error answer;
// nullopt for anything else (another mapping's answer, a request, garbage).
std::optional<PmpAnswer> pmpAnswer(std::span<const std::uint8_t> msg, const PcpNonce& nonce, std::uint16_t port);

// ---- Hosting on the Internet: the router mapping and the public address, never blocking the caller.
struct P2pConfig {
    std::vector<std::string> stunServers{"stun.l.google.com:19302", "stun.cloudflare.com:3478"}; // host:port / [v6]:port
    std::string igdDescription; // non-empty: this device description URL instead of SSDP discovery (a test's fake IGD)
    std::string pcpServer;      // non-empty: "host:port" of the PCP / NAT-PMP server instead of the default gateway's 5351
    int leaseSeconds = 7200;    // AddPortMapping lease, renewed at half; 0 only for a router answering 725
};
// A worker thread resolves the STUN servers and maps the port, by UPnP IGD, else PCP, else NAT-PMP (bounded timeouts);
// poll() sends the STUN requests from the game's socket and reads the answers the transport set aside
// (UdpTransport::takeStun). The mapping has a finite lease the worker renews; the destructor stops the worker and
// deletes it (at most ~2 s).
class P2pHost {
public:
    enum class Upnp { Searching, Mapped, Failed }; // the router mapping, by whichever protocol
    struct Info {
        Upnp upnp = Upnp::Searching;
        std::string upnpError;               // why the mapping failed (each protocol's reason)
        std::string mapper;                  // "UPnP", "PCP" or "NAT-PMP" once mapped
        std::uint16_t mappedPort = 0;        // the router's external UDP port once mapped
        std::optional<std::string> routerIp; // the router's external address, as the mapping protocol reported it
        std::string localIp;                 // this machine's LAN address the mapping forwards to (once mapped)
        std::optional<Addr> public4, public6; // STUN answers
        bool stunDone = false;               // every server answered or the retries ran out
    };
    explicit P2pHost(UdpTransport& t, P2pConfig cfg = {});
    ~P2pHost();
    P2pHost(const P2pHost&) = delete;
    P2pHost& operator=(const P2pHost&) = delete;
    void poll(std::uint64_t nowMs);
    [[nodiscard]] Info info() const;
    // The endpoint friends reach: the STUN IPv4 answer (its port replaced by the mapped one), else the router's
    // external address with the mapped port.
    [[nodiscard]] std::optional<Addr> reachable4() const;

private:
    void worker();
    bool mapUpnp(std::string& why); // true once mapped (it then renews until stop) or stopped
    bool mapPcp(std::string& why);  // PCP, else NAT-PMP; the same
    void mapped(const char* mapper, std::uint16_t port, std::optional<std::string> routerIp, std::string localIp);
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
    std::string controlUrl_, serviceType_; // the UPnP mapping to delete (worker-owned until joined)
    std::uint16_t upnpPort_ = 0;           // its external port (AddAnyPortMapping may reserve another than port_)
    std::intptr_t pcpFd_ = -1;             // socket connected to the PCP / NAT-PMP server, with the mapping to delete
    std::vector<std::uint8_t> pcpDelete_;  // the request that deletes it
    // SSDP from the game's socket too: routers answer M-SEARCH from another source port, so a stateful host firewall
    // drops the reply as unrelated traffic unless it reaches a port it lets in, which the game's must be to host.
    bool ssdpWanted_ = false;            // the worker asks poll() to send the searches
    std::vector<std::string> ssdpFound_; // LOCATIONs poll() read from the answers, for the worker
    std::thread thread_;
};

} // namespace f99::net
