#pragma once

#include <cstdint>

namespace cogitor::display {

enum class Controller : uint8_t { Gc9a01 = 0, St7789 = 1 };

struct Config {
    int width = 240;
    int height = 240;
    int x_offset = 0;
    int y_offset = 0;
    Controller controller = Controller::Gc9a01;
    bool invert = true;
    bool bgr = true;
    bool swap_xy = false;
    bool mirror_x = false;
    bool mirror_y = false;
};

inline constexpr Config gc9a01_config(int width = 240, int height = 240) noexcept
{
    Config cfg{};
    cfg.width = width;
    cfg.height = height;
    cfg.controller = Controller::Gc9a01;
    cfg.invert = true;
    cfg.bgr = true;
    return cfg;
}

inline constexpr Config st7789_config(int width = 240, int height = 240) noexcept
{
    Config cfg{};
    cfg.width = width;
    cfg.height = height;
    cfg.controller = Controller::St7789;
    cfg.invert = true;
    cfg.bgr = false;
    return cfg;
}

inline constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) noexcept
{
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

/// RGB565 value with byte order swapped for the SPI wire (big-endian).
inline constexpr uint16_t swap565(uint16_t native) noexcept
{
    return static_cast<uint16_t>((native >> 8) | (native << 8));
}

inline constexpr uint8_t bayer4x4(int x, int y) noexcept
{
    constexpr uint8_t kMatrix[16] = {0, 8, 2, 10, 12, 4, 14, 6,
                                     3, 11, 1, 9, 15, 7, 13, 5};
    return kMatrix[(y & 3) * 4 + (x & 3)];
}

inline constexpr uint16_t rgb565_dithered(uint8_t r, uint8_t g, uint8_t b, int x,
                                          int y) noexcept
{
    const int threshold = static_cast<int>(bayer4x4(x, y)) * 17;
    int r5 = (static_cast<int>(r) * 31 + threshold) / 255;
    int g6 = (static_cast<int>(g) * 63 + threshold) / 255;
    int b5 = (static_cast<int>(b) * 31 + threshold) / 255;
    if (r5 > 31) {
        r5 = 31;
    }
    if (g6 > 63) {
        g6 = 63;
    }
    if (b5 > 31) {
        b5 = 31;
    }
    return static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
}

} // namespace cogitor::display
