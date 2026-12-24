#include "cogitor/hal/linux.hpp"

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

namespace cogitor::hal::linux {

namespace {

bool lookup_speed(uint32_t baud, speed_t& out) noexcept
{
    switch (baud) {
    case 9600:    out = B9600;    return true;
    case 19200:   out = B19200;   return true;
    case 38400:   out = B38400;   return true;
    case 57600:   out = B57600;   return true;
    case 115200:  out = B115200;  return true;
    case 230400:  out = B230400;  return true;
#ifdef B460800
    case 460800:  out = B460800;  return true;
#endif
#ifdef B921600
    case 921600:  out = B921600;  return true;
#endif
    default:      return false;
    }
}

} // namespace

TtyUart::~TtyUart()
{
    close();
}

Status TtyUart::open(const char* device_path) noexcept
{
    close();
    if (device_path == nullptr || device_path[0] == '\0') {
        return Status::InvalidArg;
    }
    const int fd = ::open(device_path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return errno == ENOENT ? Status::NotFound : Status::IoError;
    }
    fd_ = fd;
    return Status::Ok;
}

void TtyUart::close() noexcept
{
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

Status TtyUart::begin(uint32_t baud)
{
    if (fd_ < 0) {
        return Status::Closed;
    }
    speed_t speed = 0;
    if (!lookup_speed(baud, speed)) {
        return Status::Unsupported;
    }
    termios tio{};
    if (::tcgetattr(fd_, &tio) != 0) {
        return Status::IoError;
    }
    ::cfmakeraw(&tio);
    tio.c_cflag &= ~static_cast<tcflag_t>(CSIZE | PARENB | CSTOPB);
    tio.c_cflag |= static_cast<tcflag_t>(CS8 | CLOCAL | CREAD);
#ifdef CRTSCTS
    tio.c_cflag &= ~static_cast<tcflag_t>(CRTSCTS);
#endif
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (::cfsetispeed(&tio, speed) != 0 || ::cfsetospeed(&tio, speed) != 0) {
        return Status::IoError;
    }
    if (::tcsetattr(fd_, TCSANOW, &tio) != 0) {
        return Status::IoError;
    }
    return Status::Ok;
}

bool TtyUart::write(std::span<const uint8_t> data)
{
    if (fd_ < 0) {
        return false;
    }
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = ::write(fd_, data.data() + done, data.size() - done);
        if (n > 0) {
            done += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            pollfd pfd{fd_, POLLOUT, 0};
            const int rc = ::poll(&pfd, 1, 1000);
            if (rc > 0 || (rc < 0 && errno == EINTR)) {
                continue;
            }
        }
        return false;
    }
    return true;
}

Result<size_t> TtyUart::read(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    if (fd_ < 0) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return size_t{0};
    }
    pollfd pfd{fd_, POLLIN, 0};
    for (;;) {
        const int rc = ::poll(&pfd, 1, static_cast<int>(timeout_ms > 0x7FFFFFFFu ? 0x7FFFFFFF : timeout_ms));
        if (rc > 0) {
            break;
        }
        if (rc == 0) {
            return size_t{0};
        }
        if (errno != EINTR) {
            return Status::IoError;
        }
    }
    for (;;) {
        const ssize_t n = ::read(fd_, dst.data(), dst.size());
        if (n > 0) {
            return static_cast<size_t>(n);
        }
        if (n == 0) {
            return size_t{0};
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return size_t{0};
        }
        return Status::IoError;
    }
}

} // namespace cogitor::hal::linux
