#include "cogitor/hal/system.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <random>
#include <thread>

#include "cogitor/hal/host.hpp"

namespace cogitor::hal {

uint32_t now_ms() noexcept
{
    return host::clock_now_ms();
}

uint64_t uptime_s() noexcept
{
    return now_ms() / 1000u;
}

void delay_ms(uint32_t ms) noexcept
{
    if (ms > 0u) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
}

void reboot(uint32_t delay_ms) noexcept
{
    (void)delay_ms;
    std::fprintf(stderr, "[host] reboot\n");
    std::fflush(nullptr);
    std::_Exit(0);
}

bool random(std::span<uint8_t> out) noexcept
{
    static std::mutex mutex;
    static std::mt19937_64 generator{std::random_device{}()};
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& byte : out) {
        byte = static_cast<uint8_t>(generator() & 0xFFu);
    }
    return true;
}

bool net_up() noexcept
{
    return true;
}

Result<IpAddress> net_ip() noexcept
{
    IpAddress addr;
    addr.assign("127.0.0.1");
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
