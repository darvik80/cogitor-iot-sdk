#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/garland/effects.hpp"

namespace cogitor::garland {

inline constexpr size_t kMaxConfigStrips =
    COGITOR_LED_MAX_STRIPS > 0 ? COGITOR_LED_MAX_STRIPS : 1;
inline constexpr int kMaxStripLength = 256;

struct WindowConfig {
    bool enabled = false;
    char from[6] = "23:00";
    char to[6] = "07:00";
    char effect[16] = "off";
};

struct Config {
    Strip strips[kMaxConfigStrips]{};
    uint8_t strip_count = 0;
    char mode[8] = "effect";
    char effect[16] = "off";
    int interval_ms = 200;
    int auto_ms = 8000;
    int brightness = 32;
    char tz[40] = "";
    WindowConfig quiet{};
    WindowConfig active{};
};

Config default_config() noexcept;

/// Parses "HH:MM" (accepts leading whitespace/sign like sscanf("%d:%d")).
bool parse_hhmm(std::string_view s, int& minutes) noexcept;

/// Canonicalizes minutes-of-day to "HH:MM" (5 chars + NUL).
void format_hhmm(int minutes, char (&out)[6]) noexcept;

/// Half-open window [from, to); wraps past midnight; from == to is always true.
bool in_time_window(int now_minutes, int from_minutes, int to_minutes) noexcept;

/// Serializes `cfg` in the platform field order.
Result<size_t> write_config(const Config& cfg, std::span<char> out) noexcept;

/// Applies a partial JSON object update to `cfg`. On error `cfg` is unchanged.
Status parse_config(std::string_view json, Config& cfg) noexcept;

} // namespace cogitor::garland
