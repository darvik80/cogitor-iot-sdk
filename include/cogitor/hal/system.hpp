#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/result.hpp"

namespace cogitor::hal {

using IpAddress = FixedString<48>;

enum class LogLevel : uint8_t { Debug = 0, Info = 1, Warn = 2, Error = 3 };

uint32_t now_ms() noexcept;
uint64_t uptime_s() noexcept;
void delay_ms(uint32_t ms) noexcept;
void reboot(uint32_t delay_ms = 0) noexcept;

/// Fills out with entropy suitable for TLS nonces/keys. false if unavailable.
bool random(std::span<uint8_t> out) noexcept;

/// Connectivity of the network interface (not Wi-Fi association state).
bool net_up() noexcept;
Result<IpAddress> net_ip() noexcept;

void log_write(LogLevel level, std::string_view tag, std::string_view msg) noexcept;

} // namespace cogitor::hal
