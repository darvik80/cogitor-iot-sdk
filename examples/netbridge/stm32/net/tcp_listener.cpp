#include "net/tcp_listener.hpp"

#include <cerrno>
#include <cstdint>

#include "lwip/opt.h"
#undef LWIP_COMPAT_SOCKETS
#define LWIP_COMPAT_SOCKETS 0
#include "lwip/errno.h"
#include "lwip/sockets.h"

namespace cogitor_example::net {

namespace {

using cogitor::Result;
using cogitor::Status;

// 1 = ready, 0 = timeout, -1 = error; retried on EINTR like the port's helper.
int wait_fd(int fd, bool for_write, uint32_t timeout_ms) noexcept
{
    for (;;) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        timeval tv{};
        tv.tv_sec = static_cast<long>(timeout_ms / 1000u);
        tv.tv_usec = static_cast<long>((timeout_ms % 1000u) * 1000u);
        const int rc = lwip_select(fd + 1, for_write ? nullptr : &set,
                                   for_write ? &set : nullptr, nullptr, &tv);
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

Accepted::~Accepted()
{
    close();
}

Status Accepted::open(std::string_view /*host*/, uint16_t /*port*/, uint32_t /*timeout_ms*/)
{
    return Status::InvalidArg;
}

void Accepted::close() noexcept
{
    if (fd_ >= 0) {
        lwip_close(fd_);
        fd_ = -1;
    }
}

bool Accepted::is_open() const noexcept
{
    return fd_ >= 0;
}

Result<std::size_t> Accepted::read(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    if (fd_ < 0 || dst.empty()) {
        return Status::InvalidArg;
    }
    const int ready = wait_fd(fd_, false, timeout_ms);
    if (ready == 0) {
        return static_cast<std::size_t>(0);
    }
    if (ready < 0) {
        return Status::IoError;
    }

    for (;;) {
        const int n = lwip_recv(fd_, dst.data(), dst.size(), 0);
        if (n > 0) {
            return static_cast<std::size_t>(n);
        }
        if (n == 0) {
            return Status::Closed;
        }
        if (errno == EINTR) {
            continue;
        }
        /* A reset mid-response is a closed connection from the server's point of
         * view, not an error to report on the page. */
        return Status::Closed;
    }
}

bool Accepted::write(std::span<const uint8_t> head, std::span<const uint8_t> tail)
{
    for (std::span<const uint8_t> part : {head, tail}) {
        std::size_t sent = 0;
        while (sent < part.size()) {
            const int n = lwip_send(fd_, part.data() + sent, part.size() - sent, 0);
            if (n > 0) {
                sent += static_cast<std::size_t>(n);
                continue;
            }
            if (n < 0 && errno == EINTR) {
                continue;
            }
            return false;
        }
    }
    return true;
}

Listener::~Listener()
{
    close();
}

Status Listener::bind(uint16_t port)
{
    close();
    fd_ = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ < 0) {
        return Status::NoMem;
    }

    static const int on = 1;
    lwip_setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = IPADDR_ANY;
    addr.sin_port = lwip_htons(port);
    if (lwip_bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close();
        return Status::IoError;
    }
    if (lwip_listen(fd_, 4) != 0) {
        close();
        return Status::IoError;
    }
    return Status::Ok;
}

void Listener::close() noexcept
{
    if (fd_ >= 0) {
        lwip_close(fd_);
        fd_ = -1;
    }
}

bool Listener::accept(Accepted& conn, uint32_t timeout_ms)
{
    if (fd_ < 0) {
        return false;
    }
    if (wait_fd(fd_, false, timeout_ms) != 1) {
        return false;
    }
    const int client = lwip_accept(fd_, nullptr, nullptr);
    if (client < 0) {
        return false;
    }
    conn.close();
    conn.fd_ = client;
    static const int on = 1;
    /* The page writes headers and body as two units and then waits; Nagle would
     * hold the second one for 40 ms on every reload of the status panel. */
    lwip_setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    return true;
}

} // namespace cogitor_example::net
