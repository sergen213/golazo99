#include "sock.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#include <mswsock.h>
#include <mutex>
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace f99::net::sock {

#ifdef _WIN32

Handle open(int family, int type) {
    static std::once_flag started;
    std::call_once(started, [] {
        WSADATA d;
        WSAStartup(MAKEWORD(2, 2), &d); // never cleaned up: sockets live until exit
    });
    const Handle h = WSASocketW(family, type, 0, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (h == INVALID_SOCKET) return h;
    u_long on = 1;
    ioctlsocket(h, FIONBIO, &on);
    if (type == SOCK_DGRAM) { // an ICMP port unreachable must not fail the next recvfrom of an unconnected socket
        BOOL off = FALSE;
        DWORD n = 0;
        WSAIoctl(h, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &n, nullptr, nullptr);
    }
    return h;
}

void close(Handle h) { closesocket(h); }

int wait(Handle h, bool write, int ms) {
    WSAPOLLFD p{h, short(write ? POLLWRNORM : POLLRDNORM), 0};
    return WSAPoll(&p, 1, ms);
}

bool wouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
bool inProgress() { return WSAGetLastError() == WSAEWOULDBLOCK || WSAGetLastError() == WSAEINPROGRESS; }
bool interrupted() { return WSAGetLastError() == WSAEINTR; }
bool refused() { return WSAGetLastError() == WSAECONNRESET || WSAGetLastError() == WSAECONNREFUSED; }
bool addressInUse() { return WSAGetLastError() == WSAEADDRINUSE || WSAGetLastError() == WSAEACCES; }

std::string lastErrorText() {
    const int e = WSAGetLastError();
    char buf[256] = "";
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, DWORD(e), 0, buf, sizeof buf, nullptr);
    std::string s = buf;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == '.')) s.pop_back();
    return s.empty() ? "Winsock error " + std::to_string(e) : s;
}

std::optional<std::uint32_t> defaultGateway() {
    MIB_IPFORWARDROW row{};
    if (GetBestRoute(0, 0, &row) != NO_ERROR || row.dwForwardNextHop == 0) return std::nullopt;
    return std::uint32_t(row.dwForwardNextHop); // already network byte order
}

#else

Handle open(int family, int type) { return ::socket(family, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0); }

void close(Handle h) { ::close(h); }

int wait(Handle h, bool write, int ms) {
    pollfd p{h, short(write ? POLLOUT : POLLIN), 0};
    return ::poll(&p, 1, ms);
}

bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK; }
bool inProgress() { return errno == EINPROGRESS; }
bool interrupted() { return errno == EINTR; }
bool refused() { return errno == ECONNREFUSED; }
bool addressInUse() { return errno == EADDRINUSE; }
std::string lastErrorText() { return std::strerror(errno); }

// From Linux's "Iface Destination Gateway ..." table in hex.
std::optional<std::uint32_t> defaultGateway() {
    std::optional<std::uint32_t> gw;
    if (std::FILE* f = std::fopen("/proc/net/route", "r")) {
        char line[256], ifn[64];
        unsigned dst = 1, via = 0;
        while (!gw && std::fgets(line, sizeof line, f))
            if (std::sscanf(line, "%63s %x %x", ifn, &dst, &via) == 3 && dst == 0 && via != 0) gw = via;
        std::fclose(f);
    }
    return gw;
}

#endif

} // namespace f99::net::sock
