#include "cogitor/hal/esp32.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <string>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include "cogitor/hal/detail/link_errno.hpp"

namespace cogitor::hal::esp32 {

namespace {

// 1 = ready, 0 = timeout, -1 = error; retries on EINTR.
int wait_fd(int fd, bool for_write, uint32_t timeout_ms) noexcept
{
    for (;;) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        timeval tv{};
        tv.tv_sec = static_cast<time_t>(timeout_ms / 1000u);
        tv.tv_usec = static_cast<suseconds_t>((timeout_ms % 1000u) * 1000u);
        const int rc = ::select(fd + 1, for_write ? nullptr : &set,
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

bool set_blocking(int fd, bool blocking) noexcept
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    const int next = blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK);
    return ::fcntl(fd, F_SETFL, next) == 0;
}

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

    const std::string host_str(host);
    const std::string port_str = std::to_string(port);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const int gai = ::getaddrinfo(host_str.c_str(), port_str.c_str(), &hints, &res);
    if (gai != 0 || res == nullptr) {
        failure_ = detail::from_name_lookup(gai);
        return Status::IoError;
    }

    Status result = Status::IoError;
    for (addrinfo* ai = res; ai != nullptr; ai = ai->ai_next) {
        const int fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            failure_ = OpenFailure::Socket;
            continue;
        }
        if (!set_blocking(fd, false)) {
            ::close(fd);
            continue;
        }
        const int rc = ::connect(fd, ai->ai_addr, static_cast<socklen_t>(ai->ai_addrlen));
        bool connected = rc == 0;
        if (!connected && (errno == EINPROGRESS || errno == EAGAIN || errno == EWOULDBLOCK)) {
            const int ready = wait_fd(fd, true, timeout_ms);
            if (ready > 0) {
                int so_error = 0;
                socklen_t len = sizeof(so_error);
                if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len) == 0) {
                    connected = so_error == 0;
                    if (!connected) {
                        failure_ = detail::from_connect_errno(so_error);
                    }
                }
            } else if (ready == 0) {
                result = Status::Timeout;
                failure_ = OpenFailure::Timeout;
            }
        } else if (!connected) {
            failure_ = detail::from_connect_errno(errno);
        }
        if (connected && set_blocking(fd, true)) {
            fd_ = fd;
            result = Status::Ok;
            break;
        }
        ::close(fd);
    }
    ::freeaddrinfo(res);
    if (result == Status::Ok) {
        failure_ = OpenFailure::Unknown;
    }
    return result;
}

void TcpStream::close() noexcept
{
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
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
    const int ready = wait_fd(fd_, false, timeout_ms);
    if (ready == 0) {
        return size_t{0};
    }
    if (ready < 0) {
        return Status::IoError;
    }
    for (;;) {
        const ssize_t n = ::recv(fd_, dst.data(), dst.size(), 0);
        if (n > 0) {
            return static_cast<size_t>(n);
        }
        if (n == 0) {
            close();
            return Status::Closed;
        }
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
            continue;
        }
        close();
        return Status::IoError;
    }
}

bool TcpStream::write(std::span<const uint8_t> head, std::span<const uint8_t> tail)
{
    if (fd_ < 0) {
        return false;
    }
    auto send_all = [&](std::span<const uint8_t> part) -> bool {
        while (!part.empty()) {
            const ssize_t n = ::send(fd_, part.data(), part.size(), 0);
            if (n > 0) {
                part = part.subspan(static_cast<size_t>(n));
                continue;
            }
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                if (wait_fd(fd_, true, 5000) > 0) {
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

} // namespace cogitor::hal::esp32
