#include "cogitor/hal/host.hpp"

#include <cerrno>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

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

bool would_block() noexcept { return WSAGetLastError() == WSAEWOULDBLOCK; }

int wait_socket(NativeSocket s, uint32_t timeout_ms) noexcept
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv{static_cast<long>(timeout_ms / 1000u),
               static_cast<long>((timeout_ms % 1000u) * 1000u)};
    const int rc = select(0, &set, nullptr, nullptr, &tv);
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

bool would_block() noexcept { return errno == EAGAIN || errno == EWOULDBLOCK; }

int wait_socket(NativeSocket s, uint32_t timeout_ms) noexcept
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv{static_cast<long>(timeout_ms / 1000u),
               static_cast<long>((timeout_ms % 1000u) * 1000u)};
    const int rc = select(s + 1, &set, nullptr, nullptr, &tv);
    return rc > 0 ? 1 : (rc == 0 ? 0 : -1);
}

std::int64_t send_native(NativeSocket s, const uint8_t* p, size_t n) noexcept
{
    return ::send(s, p, n, 0);
}

std::int64_t recv_native(NativeSocket s, uint8_t* p, size_t n) noexcept
{
    return ::recv(s, p, n, 0);
}
#endif

} // namespace

UdpDatagram::~UdpDatagram()
{
    close();
}

Status UdpDatagram::open(std::string_view host, uint16_t port, uint32_t /*timeout_ms*/)
{
    close();
    if (host.empty() || port == 0) {
        return Status::InvalidArg;
    }
    net_init();

    const std::string host_str(host);
    const std::string port_str = std::to_string(port);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host_str.c_str(), port_str.c_str(), &hints, &res) != 0 || res == nullptr) {
        return Status::IoError;
    }

    Status result = Status::IoError;
    for (addrinfo* ai = res; ai != nullptr; ai = ai->ai_next) {
        const NativeSocket s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == kInvalidSocket) {
            continue;
        }
        if (connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen)) == 0) {
            fd_ = static_cast<std::intptr_t>(s);
            result = Status::Ok;
            break;
        }
        close_native(s);
    }
    freeaddrinfo(res);
    return result;
}

void UdpDatagram::close() noexcept
{
    if (fd_ < 0) {
        return;
    }
    close_native(static_cast<NativeSocket>(fd_));
    fd_ = -1;
}

bool UdpDatagram::is_open() const noexcept
{
    return fd_ >= 0;
}

bool UdpDatagram::send(std::span<const uint8_t> payload)
{
    if (fd_ < 0 || payload.empty()) {
        return false;
    }
    const std::int64_t n = send_native(static_cast<NativeSocket>(fd_), payload.data(), payload.size());
    return n > 0 && static_cast<std::size_t>(n) == payload.size();
}

Result<size_t> UdpDatagram::recv(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    if (fd_ < 0) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return size_t{0};
    }
    const NativeSocket s = static_cast<NativeSocket>(fd_);
    const int ready = wait_socket(s, timeout_ms);
    if (ready == 0) {
        return size_t{0};
    }
    if (ready < 0) {
        if (errno == EINTR) {
            return size_t{0};
        }
        return Status::IoError;
    }
    const std::int64_t n = recv_native(s, dst.data(), dst.size());
    if (n > 0) {
        return static_cast<size_t>(n);
    }
    if (n == 0 || would_block()) {
        return size_t{0};
    }
    close();
    return Status::Closed;
}

} // namespace cogitor::hal::host
