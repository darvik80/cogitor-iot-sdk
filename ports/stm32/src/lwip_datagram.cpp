#include "cogitor/hal/stm32.hpp"

#include <cstring>
#include <string>

#include "lwip/opt.h"
#undef LWIP_COMPAT_SOCKETS
#define LWIP_COMPAT_SOCKETS 0
#include "lwip/errno.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"

namespace cogitor::hal::stm32 {

namespace {

// 1 = ready, 0 = timeout, -1 = error; retries on EINTR.
int wait_fd(int fd, uint32_t timeout_ms) noexcept
{
    for (;;) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        timeval tv{};
        tv.tv_sec = static_cast<long>(timeout_ms / 1000u);
        tv.tv_usec = static_cast<long>((timeout_ms % 1000u) * 1000u);
        const int rc = lwip_select(fd + 1, &set, nullptr, nullptr, &tv);
        if (rc > 0) {
            return 1;
        }
        if (rc == 0) {
            return 0;
        }
        if (errno != EINTR) {
            return -1;
        }
    }
}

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
    const std::string host_str(host);
    const std::string port_str = std::to_string(port);
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (lwip_getaddrinfo(host_str.c_str(), port_str.c_str(), &hints, &res) != 0 ||
        res == nullptr) {
        return Status::IoError;
    }
    for (addrinfo* ai = res; ai != nullptr; ai = ai->ai_next) {
        const int fd = lwip_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (lwip_connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) {
            fd_ = fd;
            break;
        }
        lwip_close(fd);
    }
    lwip_freeaddrinfo(res);
    return fd_ >= 0 ? Status::Ok : Status::IoError;
}

void UdpDatagram::close() noexcept
{
    if (fd_ >= 0) {
        lwip_close(fd_);
        fd_ = -1;
    }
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
    const int n = lwip_send(fd_, payload.data(), payload.size(), 0);
    return n > 0 && static_cast<size_t>(n) == payload.size();
}

Result<size_t> UdpDatagram::recv(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    if (fd_ < 0) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return size_t{0};
    }
    const int ready = wait_fd(fd_, timeout_ms);
    if (ready == 0) {
        return size_t{0};
    }
    if (ready < 0) {
        return Status::IoError;
    }
    const int n = lwip_recv(fd_, dst.data(), dst.size(), 0);
    if (n > 0) {
        return static_cast<size_t>(n);
    }
    if (n == 0 || errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return size_t{0};
    }
    close();
    return Status::Closed;
}

} // namespace cogitor::hal::stm32
