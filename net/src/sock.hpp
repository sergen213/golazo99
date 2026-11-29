#pragma once
// The BSD socket subset the net library uses, over POSIX sockets or Winsock 2. Only net/src includes this:
// <winsock2.h> brings <windows.h> and its macros (near, far, min, max, ...).
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include <cstdint>
#include <optional>
#include <string>

namespace f99::net::sock {

#ifdef _WIN32
using Handle = SOCKET;
inline const Handle kInvalid = INVALID_SOCKET;
inline constexpr int kNoSignal = 0; // Winsock never raises SIGPIPE
#else
using Handle = int;
inline constexpr Handle kInvalid = -1;
inline constexpr int kNoSignal = MSG_NOSIGNAL;
#endif

// Non-blocking, not inherited by child processes; kInvalid on failure. Starts Winsock on first use.
Handle open(int family, int type);
void close(Handle h);
// Waits up to `ms` for readability (`write` false) or writability: >0 ready, 0 timed out, <0 error.
int wait(Handle h, bool write, int ms);
// Classification of the last failed call on this thread.
bool wouldBlock();  // EAGAIN / WSAEWOULDBLOCK: try again
bool inProgress();  // a non-blocking connect() is under way
bool interrupted(); // EINTR
bool refused();     // ICMP port unreachable on a connected datagram socket
bool addressInUse(); // bind(): another socket holds the address
std::string lastErrorText();
// The default IPv4 gateway in network byte order.
std::optional<std::uint32_t> defaultGateway();
// IPv6 interface indexes (for link-local multicast, which needs one send per interface).
template <class F> void forEachInterface(F&& f);

} // namespace f99::net::sock

#ifdef _WIN32
#include <iphlpapi.h>
#include <vector>
template <class F> void f99::net::sock::forEachInterface(F&& f) {
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buf;
    for (int i = 0; i < 3; ++i) {
        buf.resize(size);
        const ULONG rc = GetAdaptersAddresses(AF_INET6, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                              nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
        if (rc == ERROR_BUFFER_OVERFLOW) continue;
        if (rc != NO_ERROR) return;
        for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next)
            if (a->Ipv6IfIndex && a->OperStatus == IfOperStatusUp) f(unsigned(a->Ipv6IfIndex));
        return;
    }
}
#else
template <class F> void f99::net::sock::forEachInterface(F&& f) {
    if (struct if_nameindex* ifs = if_nameindex()) {
        for (struct if_nameindex* i = ifs; i->if_index; ++i) f(i->if_index);
        if_freenameindex(ifs);
    }
}
#endif
