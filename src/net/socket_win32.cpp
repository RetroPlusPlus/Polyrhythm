// The transport seam on Windows: Winsock.
//
// The OS headers stop here, so <winsock2.h> — and the macro weather behind it — never reaches a
// translation unit that merely touches the seam.
//
// Winsock's lifetime is owned here and nowhere else: the count below rises with the first socket this
// seam opens and falls with the last one closed, so a game that opens none runs no WSAStartup. A global
// constructor or an init call a consumer had to remember would both cost that property.
//
// A single socket's readiness is measured with select rather than WSAPoll: WSAPoll does not report a failed
// connection attempt, which is exactly the answer a connect to a closed port owes its caller. A wait on many
// sockets, all of them connected, listening or bound, is WSAPoll's, which takes any number of them.

#include "src/net/socket.h"

#if defined(_WIN32)

// Ask <windows.h> for the modern socket header only, and leave the min/max macros out of the way.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
// ws2tcpip.h must follow winsock2.h.
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace retropp::net {
namespace {

// Function-local storage, so there is no static initialization order to reason about.
std::mutex& lifetimeMutex() {
    static std::mutex mutex;
    return mutex;
}

std::size_t& liveSockets() {
    static std::size_t count = 0;
    return count;
}

[[nodiscard]] bool acquireWinsock() {
    const std::lock_guard<std::mutex> guard(lifetimeMutex());
    if (liveSockets() == 0) {
        WSADATA data{};
        if (::WSAStartup(MAKEWORD(2, 2), &data) != 0) return false;
    }
    ++liveSockets();
    return true;
}

void releaseWinsock() {
    const std::lock_guard<std::mutex> guard(lifetimeMutex());
    if (liveSockets() == 0) return;
    if (--liveSockets() == 0) ::WSACleanup();
}

// Holds the library open for the duration of one call. A socket that outlives the call takes a lease of
// its own before returning, so the count never reaches zero while a socket is open.
class WinsockScope {
public:
    WinsockScope() : held_(acquireWinsock()) {}
    ~WinsockScope() {
        if (held_) releaseWinsock();
    }

    WinsockScope(const WinsockScope&)            = delete;
    WinsockScope& operator=(const WinsockScope&) = delete;

    [[nodiscard]] bool held() const noexcept { return held_; }

private:
    bool held_ = false;
};

Status statusFromWsa(int code) {
    switch (code) {
        case 0:                  return Status::Ok;
        case WSAEWOULDBLOCK:
        case WSAEINPROGRESS:
        case WSAEALREADY:        return Status::WouldBlock;
        case WSAECONNREFUSED:    return Status::Refused;
        case WSAEHOSTUNREACH:
        case WSAENETUNREACH:
        case WSAENETDOWN:
        case WSAEHOSTDOWN:       return Status::Unreachable;
        case WSAETIMEDOUT:       return Status::TimedOut;
        case WSAECONNRESET:
        case WSAECONNABORTED:
        case WSAENOTCONN:
        case WSAESHUTDOWN:       return Status::Closed;
        default:                 return Status::Other;
    }
}

Status lastStatus() { return statusFromWsa(::WSAGetLastError()); }

class Resolution {
public:
    ~Resolution() {
        if (list_ != nullptr) ::freeaddrinfo(list_);
    }

    Resolution()                             = default;
    Resolution(const Resolution&)            = delete;
    Resolution& operator=(const Resolution&) = delete;

    [[nodiscard]] bool resolve(const Endpoint& address, bool passive, int socktype) {
        ::addrinfo hints{};
        hints.ai_family   = AF_UNSPEC;  // v4 and v6 both; the OS orders the candidates
        hints.ai_socktype = socktype;
        hints.ai_flags    = passive ? AI_PASSIVE : 0;

        const std::string port = std::to_string(address.port);
        const char* host       = address.host.empty() ? nullptr : address.host.c_str();
        return ::getaddrinfo(host, port.c_str(), &hints, &list_) == 0 && list_ != nullptr;
    }

    [[nodiscard]] const ::addrinfo* candidates() const noexcept { return list_; }

private:
    ::addrinfo* list_ = nullptr;
};

SOCKET socketOf(SocketHandle socket) noexcept { return static_cast<SOCKET>(socket.value); }

SocketHandle handleOf(SOCKET socket) noexcept {
    return SocketHandle{.value = static_cast<std::uint64_t>(socket)};
}

bool makeNonBlocking(SOCKET socket) {
    u_long nonBlocking = 1;
    return ::ioctlsocket(socket, FIONBIO, &nonBlocking) == 0;
}

// A stream sends each write as it is made. Left to itself the OS may hold a small write back to join it
// to the next one, which a byte exchange between two games feels as a stall.
void sendAtOnce(SOCKET socket) {
    BOOL on = TRUE;
    ::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
}

// Closes a socket that has not taken a lease of its own yet.
void discard(SOCKET socket) noexcept { ::closesocket(socket); }

::timeval asTimeval(std::chrono::milliseconds timeout) {
    ::timeval span{};
    span.tv_sec  = static_cast<long>(timeout.count() / 1000);
    span.tv_usec = static_cast<long>((timeout.count() % 1000) * 1000);
    return span;
}

// A connect in flight lands in the writable set on success and in the exceptional set on failure; the
// pending error tells which, and a refused port is the answer that matters most here.
Status waitConnected(SOCKET socket, std::chrono::milliseconds timeout) {
    fd_set writable;
    fd_set failed;
    FD_ZERO(&writable);
    FD_ZERO(&failed);
    FD_SET(socket, &writable);
    FD_SET(socket, &failed);

    ::timeval span  = asTimeval(timeout);
    const int ready = ::select(0, nullptr, &writable, &failed, &span);
    if (ready == SOCKET_ERROR) return lastStatus();
    if (ready == 0) return Status::TimedOut;

    int pending = 0;
    int size    = static_cast<int>(sizeof(pending));
    if (::getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&pending), &size) ==
        SOCKET_ERROR) {
        return lastStatus();
    }
    return statusFromWsa(pending);
}

int transferLength(std::size_t size) noexcept {
    // Winsock counts bytes in an int; a larger span moves in more than one call, which a stream caller
    // already handles through the returned count.
    constexpr std::size_t kCeiling = 1 << 20;
    return static_cast<int>(size < kCeiling ? size : kCeiling);
}

void addressFrom(const ::sockaddr* storage, int length, Endpoint& out) {
    char host[NI_MAXHOST] = {};
    char port[NI_MAXSERV] = {};
    if (::getnameinfo(storage, length, host, sizeof(host), port, sizeof(port),
                      NI_NUMERICHOST | NI_NUMERICSERV) == 0) {
        out.host = host;
        out.port = static_cast<std::uint16_t>(std::strtoul(port, nullptr, 10));
    }
}

}  // namespace

Status connectStream(const Endpoint& to, std::chrono::milliseconds timeout, SocketHandle& out) {
    const WinsockScope scope;
    if (!scope.held()) return Status::Other;

    Resolution resolution;
    if (!resolution.resolve(to, /*passive=*/false, SOCK_STREAM)) return Status::Unreachable;

    Status last = Status::Unreachable;
    for (const ::addrinfo* candidate = resolution.candidates(); candidate != nullptr;
         candidate                   = candidate->ai_next) {
        const SOCKET socket = ::socket(candidate->ai_family, candidate->ai_socktype,
                                       candidate->ai_protocol);
        if (socket == INVALID_SOCKET) {
            last = lastStatus();
            continue;
        }
        if (!makeNonBlocking(socket)) {
            last = lastStatus();
            discard(socket);
            continue;
        }

        Status settled = Status::Ok;
        if (::connect(socket, candidate->ai_addr, static_cast<int>(candidate->ai_addrlen)) ==
            SOCKET_ERROR) {
            const Status immediate = lastStatus();
            settled = (immediate == Status::WouldBlock) ? waitConnected(socket, timeout) : immediate;
        }

        if (settled == Status::Ok) {
            sendAtOnce(socket);
            if (!acquireWinsock()) {
                discard(socket);
                return Status::Other;
            }
            out = handleOf(socket);
            return Status::Ok;
        }
        last = settled;
        discard(socket);
    }
    return last;
}

Status listenStream(const Endpoint& at, int backlog, SocketHandle& out) {
    const WinsockScope scope;
    if (!scope.held()) return Status::Other;

    Resolution resolution;
    if (!resolution.resolve(at, /*passive=*/true, SOCK_STREAM)) return Status::Other;

    Status last = Status::Other;
    for (const ::addrinfo* candidate = resolution.candidates(); candidate != nullptr;
         candidate                   = candidate->ai_next) {
        const SOCKET socket = ::socket(candidate->ai_family, candidate->ai_socktype,
                                       candidate->ai_protocol);
        if (socket == INVALID_SOCKET) {
            last = lastStatus();
            continue;
        }

        if (::bind(socket, candidate->ai_addr, static_cast<int>(candidate->ai_addrlen)) == 0 &&
            ::listen(socket, backlog) == 0 && makeNonBlocking(socket)) {
            if (!acquireWinsock()) {
                discard(socket);
                return Status::Other;
            }
            out = handleOf(socket);
            return Status::Ok;
        }
        last = lastStatus();
        discard(socket);
    }
    return last;
}

Status acceptStream(SocketHandle listener, SocketHandle& out) {
    const SOCKET accepted = ::accept(socketOf(listener), nullptr, nullptr);
    if (accepted == INVALID_SOCKET) return lastStatus();
    if (!makeNonBlocking(accepted)) {
        const Status why = lastStatus();
        discard(accepted);
        return why;
    }
    if (!acquireWinsock()) {
        discard(accepted);
        return Status::Other;
    }
    sendAtOnce(accepted);
    out = handleOf(accepted);
    return Status::Ok;
}

Status bindDatagram(const Endpoint& at, SocketHandle& out) {
    const WinsockScope scope;
    if (!scope.held()) return Status::Other;

    Resolution resolution;
    if (!resolution.resolve(at, /*passive=*/true, SOCK_DGRAM)) return Status::Other;

    Status last = Status::Other;
    for (const ::addrinfo* candidate = resolution.candidates(); candidate != nullptr;
         candidate                   = candidate->ai_next) {
        const SOCKET socket = ::socket(candidate->ai_family, candidate->ai_socktype,
                                       candidate->ai_protocol);
        if (socket == INVALID_SOCKET) {
            last = lastStatus();
            continue;
        }

        // A datagram socket may send to a broadcast address, which is how one machine reaches every other
        // on its network.
        BOOL broadcast = TRUE;
        ::setsockopt(socket, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&broadcast),
                     sizeof(broadcast));

        if (::bind(socket, candidate->ai_addr, static_cast<int>(candidate->ai_addrlen)) == 0 &&
            makeNonBlocking(socket)) {
            if (!acquireWinsock()) {
                discard(socket);
                return Status::Other;
            }
            out = handleOf(socket);
            return Status::Ok;
        }
        last = lastStatus();
        discard(socket);
    }
    return last;
}

Status localPort(SocketHandle socket, std::uint16_t& out) {
    ::sockaddr_storage bound{};
    int                size = static_cast<int>(sizeof(bound));
    if (::getsockname(socketOf(socket), reinterpret_cast<::sockaddr*>(&bound), &size) ==
        SOCKET_ERROR) {
        return lastStatus();
    }

    if (bound.ss_family == AF_INET) {
        out = ::ntohs(reinterpret_cast<const ::sockaddr_in*>(&bound)->sin_port);
        return Status::Ok;
    }
    if (bound.ss_family == AF_INET6) {
        out = ::ntohs(reinterpret_cast<const ::sockaddr_in6*>(&bound)->sin6_port);
        return Status::Ok;
    }
    return Status::Other;
}

Transfer sendStream(SocketHandle socket, std::span<const std::byte> bytes) {
    const int moved = ::send(socketOf(socket), reinterpret_cast<const char*>(bytes.data()),
                             transferLength(bytes.size()), 0);
    if (moved == SOCKET_ERROR) return Transfer{.status = lastStatus(), .bytes = 0};
    return Transfer{.status = Status::Ok, .bytes = static_cast<std::size_t>(moved)};
}

Transfer receiveStream(SocketHandle socket, std::span<std::byte> into) {
    const int moved = ::recv(socketOf(socket), reinterpret_cast<char*>(into.data()),
                             transferLength(into.size()), 0);
    if (moved == SOCKET_ERROR) return Transfer{.status = lastStatus(), .bytes = 0};
    // Zero bytes from a stream is the peer's orderly close, not an empty read.
    if (moved == 0) return Transfer{.status = Status::Closed, .bytes = 0};
    return Transfer{.status = Status::Ok, .bytes = static_cast<std::size_t>(moved)};
}

Transfer sendDatagram(SocketHandle socket, const Endpoint& to,
                      std::span<const std::byte> bytes) {
    Resolution resolution;
    if (!resolution.resolve(to, /*passive=*/false, SOCK_DGRAM)) {
        return Transfer{.status = Status::Unreachable, .bytes = 0};
    }

    const ::addrinfo* target = resolution.candidates();
    const int         moved  = ::sendto(socketOf(socket), reinterpret_cast<const char*>(bytes.data()),
                                        transferLength(bytes.size()), 0, target->ai_addr,
                                        static_cast<int>(target->ai_addrlen));
    if (moved == SOCKET_ERROR) return Transfer{.status = lastStatus(), .bytes = 0};
    return Transfer{.status = Status::Ok, .bytes = static_cast<std::size_t>(moved)};
}

Transfer receiveDatagram(SocketHandle socket, std::span<std::byte> into, Endpoint& from) {
    ::sockaddr_storage sender{};
    int                size    = static_cast<int>(sizeof(sender));
    const int          offered = transferLength(into.size());
    const int          moved   = ::recvfrom(socketOf(socket), reinterpret_cast<char*>(into.data()),
                                            offered, 0, reinterpret_cast<::sockaddr*>(&sender), &size);
    if (moved == SOCKET_ERROR) {
        // Winsock reports a datagram that did not fit as a failed call, having already filled the buffer
        // with what fit. The bytes that arrived are worth keeping, and the caller is told the rest is
        // gone rather than handed a silent short read.
        const int code = ::WSAGetLastError();
        if (code == WSAEMSGSIZE) {
            addressFrom(reinterpret_cast<const ::sockaddr*>(&sender), size, from);
            return Transfer{.status = Status::Truncated, .bytes = static_cast<std::size_t>(offered)};
        }
        return Transfer{.status = statusFromWsa(code), .bytes = 0};
    }

    addressFrom(reinterpret_cast<const ::sockaddr*>(&sender), size, from);
    return Transfer{.status = Status::Ok, .bytes = static_cast<std::size_t>(moved)};
}

Status waitReadable(SocketHandle socket, std::chrono::milliseconds timeout) {
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(socketOf(socket), &readable);

    ::timeval span  = asTimeval(timeout);
    const int ready = ::select(0, &readable, nullptr, nullptr, &span);
    if (ready == SOCKET_ERROR) return lastStatus();
    if (ready == 0) return Status::TimedOut;
    return Status::Ok;
}

Status waitAny(std::span<Waiting> on, std::chrono::milliseconds timeout) {
    // The array WSAPoll reads is kept between calls, so a thread that waits again and again allocates once.
    thread_local std::vector<WSAPOLLFD> waiting;
    waiting.resize(on.size());
    for (std::size_t i = 0; i < on.size(); ++i) {
        waiting[i].fd      = socketOf(on[i].socket);
        waiting[i].events  = static_cast<SHORT>((on[i].forRead ? POLLRDNORM : 0) | (on[i].forWrite ? POLLWRNORM : 0));
        waiting[i].revents = 0;
        on[i].readable     = false;
        on[i].writable     = false;
        on[i].failed       = false;
    }

    const INT wait  = timeout.count() < 0 ? -1 : static_cast<INT>(timeout.count());
    const int ready = ::WSAPoll(waiting.data(), static_cast<ULONG>(waiting.size()), wait);
    if (ready == SOCKET_ERROR) return lastStatus();
    if (ready == 0) return Status::TimedOut;

    for (std::size_t i = 0; i < on.size(); ++i) {
        on[i].readable = (waiting[i].revents & POLLRDNORM) != 0;
        on[i].writable = (waiting[i].revents & POLLWRNORM) != 0;
        on[i].failed   = (waiting[i].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0;
    }
    return Status::Ok;
}

Status resolveAddress(const Endpoint& named, Endpoint& literal) {
    const WinsockScope scope;  // getaddrinfo and getnameinfo need the library up
    if (!scope.held()) return Status::Other;

    Resolution resolution;
    if (!resolution.resolve(named, /*passive=*/false, SOCK_DGRAM)) return Status::Unreachable;

    const ::addrinfo* first = resolution.candidates();
    Endpoint          found;
    addressFrom(first->ai_addr, static_cast<int>(first->ai_addrlen), found);
    if (found.host.empty()) return Status::Other;
    literal = std::move(found);
    return Status::Ok;
}

SocketOptions socketOptions(SocketHandle socket) {
    SocketOptions read{};
    BOOL          flag = FALSE;
    int           size = static_cast<int>(sizeof(flag));
    read.mayBroadcast = ::getsockopt(socketOf(socket), SOL_SOCKET, SO_BROADCAST,
                                     reinterpret_cast<char*>(&flag), &size) != SOCKET_ERROR &&
                        flag != FALSE;
    flag = FALSE;
    size = static_cast<int>(sizeof(flag));
    read.sendsAtOnce = ::getsockopt(socketOf(socket), IPPROTO_TCP, TCP_NODELAY,
                                    reinterpret_cast<char*>(&flag), &size) != SOCKET_ERROR &&
                       flag != FALSE;
    return read;
}

std::vector<Interface> localAddresses() {
    std::vector<Interface> found;
    const WinsockScope     scope;  // getnameinfo below needs the library up
    if (!scope.held()) return found;

    // The list's size is the OS's to say: ask, grow to what it names, ask again.
    ULONG                      size = 15 * 1024;
    std::vector<unsigned char> storage;
    ULONG                      answer = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && answer == ERROR_BUFFER_OVERFLOW; ++attempt) {
        storage.resize(size);
        answer = ::GetAdaptersAddresses(
            AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
            reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data()), &size);
    }
    if (answer != NO_ERROR) return found;

    for (const IP_ADAPTER_ADDRESSES* adapter =
             reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(storage.data());
         adapter != nullptr; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp) continue;

        std::string name;
        if (adapter->FriendlyName != nullptr) {
            const int wide = ::WideCharToMultiByte(CP_UTF8, 0, adapter->FriendlyName, -1, nullptr, 0,
                                                   nullptr, nullptr);
            if (wide > 1) {
                name.resize(static_cast<std::size_t>(wide - 1));
                ::WideCharToMultiByte(CP_UTF8, 0, adapter->FriendlyName, -1, name.data(), wide, nullptr,
                                      nullptr);
            }
        }

        for (const IP_ADAPTER_UNICAST_ADDRESS* unicast = adapter->FirstUnicastAddress; unicast != nullptr;
             unicast                                   = unicast->Next) {
            const ::sockaddr* address = unicast->Address.lpSockaddr;
            if (address == nullptr) continue;
            if (address->sa_family != AF_INET && address->sa_family != AF_INET6) continue;

            char host[NI_MAXHOST] = {};
            if (::getnameinfo(address, unicast->Address.iSockaddrLength, host, sizeof(host), nullptr, 0,
                              NI_NUMERICHOST) != 0) {
                continue;
            }
            found.push_back(Interface{.name         = name,
                                      .address      = host,
                                      .prefixLength = static_cast<int>(unicast->OnLinkPrefixLength),
                                      .loopback     = adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK});
        }
    }
    return found;
}

void closeSocket(SocketHandle& socket) noexcept {
    if (socket.valid()) {
        ::closesocket(socketOf(socket));
        socket = SocketHandle{};
        releaseWinsock();
    }
}

}  // namespace retropp::net

#endif  // _WIN32
