#include "cogitor/hal/host.hpp"

#include <cerrno>
#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "cogitor/hal/detail/link_errno.hpp"

namespace cogitor::hal::host {

namespace {

#ifdef _WIN32
using NativeSocket = SOCKET;
constexpr NativeSocket kInvalidSocket = INVALID_SOCKET;

void net_init() noexcept
{
    static const bool once = [] {
        WSADATA data{};
        WSAStartup(MAKEWORD(2, 2), &data);
        return true;
    }();
    (void)once;
}

void close_native(NativeSocket s) noexcept { closesocket(s); }

bool set_blocking(NativeSocket s, bool blocking) noexcept
{
    u_long mode = blocking ? 0 : 1;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
}

bool would_block() noexcept { return WSAGetLastError() == WSAEWOULDBLOCK; }

int last_net_error() noexcept { return static_cast<int>(WSAGetLastError()); }

// winsock reports its own numbers, so the mapping cannot share the errno table.
OpenFailure connect_failure(int err) noexcept
{
    switch (err) {
    case WSAECONNREFUSED:
    case WSAECONNRESET:
    case WSAECONNABORTED: return OpenFailure::Refused;
    case WSAETIMEDOUT:    return OpenFailure::Timeout;
    case WSAENETUNREACH:
    case WSAEHOSTUNREACH: return OpenFailure::Unreachable;
    case WSAENOBUFS:      return OpenFailure::Socket;
    default:              return OpenFailure::Unknown;
    }
}

// 1 = ready, 0 = timeout, -1 = error
int wait_socket(NativeSocket s, bool for_write, uint32_t timeout_ms) noexcept
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv{static_cast<long>(timeout_ms / 1000u),
               static_cast<long>((timeout_ms % 1000u) * 1000u)};
    const int rc = select(0, for_write ? nullptr : &set, for_write ? &set : nullptr,
                          nullptr, &tv);
    return rc > 0 ? 1 : (rc == 0 ? 0 : -1);
}

std::int64_t send_native(NativeSocket s, const uint8_t* p, size_t n) noexcept
{
    return send(s, reinterpret_cast<const char*>(p), static_cast<int>(n), 0);
}

std::int64_t recv_native(NativeSocket s, uint8_t* p, size_t n) noexcept
{
    return recv(s, reinterpret_cast<char*>(p), static_cast<int>(n), 0);
}
#else
using NativeSocket = int;
constexpr NativeSocket kInvalidSocket = -1;

void net_init() noexcept {}

void close_native(NativeSocket s) noexcept { ::close(s); }

bool set_blocking(NativeSocket s, bool blocking) noexcept
{
    const int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    const int next = blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK);
    return fcntl(s, F_SETFL, next) == 0;
}

bool would_block() noexcept { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINPROGRESS; }

int last_net_error() noexcept { return errno; }

OpenFailure connect_failure(int err) noexcept
{
    return detail::from_connect_errno(err);
}

int wait_socket(NativeSocket s, bool for_write, uint32_t timeout_ms) noexcept
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv{static_cast<long>(timeout_ms / 1000u),
               static_cast<long>((timeout_ms % 1000u) * 1000u)};
    const int rc = select(s + 1, for_write ? nullptr : &set, for_write ? &set : nullptr,
                          nullptr, &tv);
    return rc > 0 ? 1 : (rc == 0 ? 0 : -1);
}

std::int64_t send_native(NativeSocket s, const uint8_t* p, size_t n) noexcept
{
    return ::send(s, p, n, MSG_NOSIGNAL);
}

std::int64_t recv_native(NativeSocket s, uint8_t* p, size_t n) noexcept
{
    return ::recv(s, p, n, 0);
}
#endif

} // namespace

TcpStream::~TcpStream()
{
    close();
}

Status TcpStream::open(std::string_view host, uint16_t port, uint32_t timeout_ms)
{
    close();
    failure_ = OpenFailure::Unknown;
    if (host.empty()) {
        return Status::InvalidArg;
    }
    net_init();

    const std::string host_str(host);
    const std::string port_str = std::to_string(port);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const int gai = getaddrinfo(host_str.c_str(), port_str.c_str(), &hints, &res);
    if (gai != 0 || res == nullptr) {
        failure_ = detail::from_name_lookup(gai);
        return Status::IoError;
    }

    Status result = Status::IoError;
    for (addrinfo* ai = res; ai != nullptr; ai = ai->ai_next) {
        const NativeSocket s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == kInvalidSocket) {
            failure_ = OpenFailure::Socket;
            continue;
        }
        if (!set_blocking(s, false)) {
            close_native(s);
            continue;
        }
        const int rc = connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
        bool connected = rc == 0;
        if (!connected && would_block()) {
            const int ready = wait_socket(s, true, timeout_ms);
            if (ready > 0) {
                int so_error = 0;
                socklen_t len = sizeof(so_error);
                getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_error), &len);
                connected = so_error == 0;
                if (!connected) {
                    failure_ = connect_failure(so_error);
                }
            } else if (ready == 0) {
                result = Status::Timeout;
                failure_ = OpenFailure::Timeout;
            }
        } else if (!connected) {
            failure_ = connect_failure(last_net_error());
        }
        if (connected && set_blocking(s, true)) {
            fd_ = static_cast<std::intptr_t>(s);
            result = Status::Ok;
            break;
        }
        close_native(s);
    }
    freeaddrinfo(res);
    if (result == Status::Ok) {
        failure_ = OpenFailure::Unknown;
    }
    return result;
}

void TcpStream::close() noexcept
{
    if (fd_ < 0) {
        return;
    }
    close_native(static_cast<NativeSocket>(fd_));
    fd_ = -1;
}

bool TcpStream::is_open() const noexcept
{
    return fd_ >= 0;
}

Result<size_t> TcpStream::read(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    if (fd_ < 0) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return size_t{0};
    }
    const NativeSocket s = static_cast<NativeSocket>(fd_);
    const int ready = wait_socket(s, false, timeout_ms);
    if (ready == 0) {
        return size_t{0};
    }
    if (ready < 0) {
        return Status::IoError;
    }
    for (;;) {
        const std::int64_t n = recv_native(s, dst.data(), dst.size());
        if (n > 0) {
            return static_cast<size_t>(n);
        }
        if (n == 0) {
            close();
            return Status::Closed;
        }
        if (would_block()) {
            continue;
        }
        close();
        return Status::Closed;
    }
}

bool TcpStream::write(std::span<const uint8_t> head, std::span<const uint8_t> tail)
{
    if (fd_ < 0) {
        return false;
    }
    const NativeSocket s = static_cast<NativeSocket>(fd_);
    auto send_all = [&](std::span<const uint8_t> part) -> bool {
        while (!part.empty()) {
            const std::int64_t n = send_native(s, part.data(), part.size());
            if (n > 0) {
                part = part.subspan(static_cast<size_t>(n));
                continue;
            }
            if (n < 0 && would_block()) {
                if (wait_socket(s, true, 5000) > 0) {
                    continue;
                }
            }
            close();
            return false;
        }
        return true;
    };
    return send_all(head) && send_all(tail);
}

} // namespace cogitor::hal::host
