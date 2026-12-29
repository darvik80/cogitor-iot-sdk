#pragma once

#include <cstdint>
#include <string_view>

namespace cogitor::garland {

struct Strip {
    int gpio = 0;
    int length = 0;
};

struct Cmd {
    int gpio = 0;
    int offset = 0;
    int length = 0;
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    bool on = true;
};

/// Fills `out` with up to `cap` commands for one frame. Returns commands written.
int paint_frame(const Strip* strips, int strip_count, std::string_view effect,
                int frame, Cmd* out, int cap) noexcept;

/// Returns the canonical effect name; empty or unknown names map to "off".
const char* normalize_effect(std::string_view effect) noexcept;

/// True for animated effects; static colors (off/white/warm/red/green/blue) false.
bool effect_needs_tick(std::string_view effect) noexcept;

} // namespace cogitor::garland
