#include "cogitor/hal/system.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/random.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <unistd.h>

#include "cogitor/hal/linux.hpp"

namespace cogitor::hal {

namespace {

bool is_usable_interface(const ifaddrs* ifa) noexcept
{
    if (ifa->ifa_addr == nullptr) {
        return false;
    }
    const int family = ifa->ifa_addr->sa_family;
    if (family != AF_INET && family != AF_INET6) {
        return false;
    }
    return (ifa->ifa_flags & IFF_LOOPBACK) == 0 && (ifa->ifa_flags & IFF_UP) != 0 &&
           (ifa->ifa_flags & IFF_RUNNING) != 0;
}

} // namespace

uint32_t now_ms() noexcept
{
    return linux::clock_now_ms();
}

uint64_t uptime_s() noexcept
{
    timespec ts{};
    if (::clock_gettime(CLOCK_BOOTTIME, &ts) == 0) {
        return static_cast<uint64_t>(ts.tv_sec);
    }
    return now_ms() / 1000u;
}

void delay_ms(uint32_t ms) noexcept
{
    if (ms == 0) {
        return;
    }
    timespec ts{static_cast<time_t>(ms / 1000u),
                static_cast<long>((ms % 1000u) * 1000000L)};
    while (::nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

void reboot(uint32_t delay_ms) noexcept
{
    if (delay_ms > 0) {
        timespec ts{static_cast<time_t>(delay_ms / 1000u),
                    static_cast<long>((delay_ms % 1000u) * 1000000L)};
        while (::nanosleep(&ts, &ts) != 0 && errno == EINTR) {
        }
    }
    ::sync();
    ::reboot(RB_AUTOBOOT);
    log_write(LogLevel::Error, "hal", "reboot failed");
    std::_Exit(1);
}

bool random(std::span<uint8_t> out) noexcept
{
    size_t done = 0;
    while (done < out.size()) {
        const ssize_t n = ::getrandom(out.data() + done, out.size() - done, 0);
        if (n > 0) {
            done += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        break;
    }
    if (done == out.size()) {
        return true;
    }
    // Fallback for kernels without getrandom(2).
    const int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    while (done < out.size()) {
        const ssize_t n = ::read(fd, out.data() + done, out.size() - done);
        if (n > 0) {
            done += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        break;
    }
    ::close(fd);
    return done == out.size();
}

bool net_up() noexcept
{
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0) {
        return false;
    }
    bool up = false;
    for (const ifaddrs* it = list; it != nullptr; it = it->ifa_next) {
        if (is_usable_interface(it)) {
            up = true;
            break;
        }
    }
    ::freeifaddrs(list);
    return up;
}

Result<IpAddress> net_ip() noexcept
{
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0) {
        return Status::IoError;
    }
    IpAddress addr;
    bool found = false;
    for (const ifaddrs* it = list; it != nullptr && !found; it = it->ifa_next) {
        if (!is_usable_interface(it) || it->ifa_addr->sa_family != AF_INET) {
            continue;
        }
        char buf[INET_ADDRSTRLEN] = {};
        const auto* sin = reinterpret_cast<const sockaddr_in*>(it->ifa_addr);
        if (::inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf)) != nullptr &&
            addr.assign(buf)) {
            found = true;
        }
    }
    ::freeifaddrs(list);
    if (!found) {
        return Status::NotFound;
    }
    return addr;
}

void log_write(LogLevel level, std::string_view tag, std::string_view msg) noexcept
{
    static constexpr char kNames[] = {'D', 'I', 'W', 'E'};
    const int idx = static_cast<int>(level);
    const char name = (idx >= 0 && idx < 4) ? kNames[idx] : '?';
    std::fprintf(stderr, "[%c] %.*s: %.*s\n", name,
                 static_cast<int>(tag.size()), tag.data(),
                 static_cast<int>(msg.size()), msg.data());
}

} // namespace cogitor::hal
