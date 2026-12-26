#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/display/types.hpp"
#include "cogitor/hal/gpio.hpp"
#include "cogitor/hal/spi.hpp"

namespace cogitor::display {

/// SPI RGB565 LCD driver for GC9A01 and ST7789 panels. The caller owns the SPI
/// bus and GPIO lines; DC is required, CS/RST/BLK are optional.
class Lcd {
public:
    using DelayFn = void (*)(uint32_t ms, void* ctx);

    struct Options {
        uint32_t spi_hz = static_cast<uint32_t>(COGITOR_DISPLAY_SPI_MHZ) * 1000000u;
        hal::SpiMode spi_mode = static_cast<hal::SpiMode>(COGITOR_DISPLAY_SPI_MODE);
        DelayFn delay = nullptr;
        void* delay_ctx = nullptr;
    };

    Lcd(hal::Spi& spi, hal::Gpio* dc, hal::Gpio* cs, hal::Gpio* rst,
        hal::Gpio* blk, const Config& cfg, const Options& opts) noexcept;
    Lcd(hal::Spi& spi, hal::Gpio* dc, hal::Gpio* cs, hal::Gpio* rst,
        hal::Gpio* blk, const Config& cfg) noexcept;

    Lcd(const Lcd&) = delete;
    Lcd& operator=(const Lcd&) = delete;

    /// Configures SPI, resets and initializes the panel, clears to black and
    /// turns the display (and backlight, if present) on.
    Status begin() noexcept;

    bool begun() const noexcept { return begun_; }
    const Config& config() const noexcept { return cfg_; }
    int width() const noexcept { return cfg_.width; }
    int height() const noexcept { return cfg_.height; }

    Status set_display(bool on) noexcept;
    Status set_invert(bool invert) noexcept;
    Status set_backlight(bool on) noexcept;

    Status fill(uint16_t color) noexcept;
    Status fill_rect(int x, int y, int w, int h, uint16_t color) noexcept;
    Status draw_bitmap(int x, int y, int w, int h,
                       std::span<const uint16_t> pixels) noexcept;
    Status draw_pixel(int x, int y, uint16_t color) noexcept;
    Status draw_text(int x, int y, std::string_view text, uint16_t color) noexcept;

private:
    static constexpr size_t kChunkPixels =
        COGITOR_DISPLAY_CHUNK_PIXELS > 0 ? COGITOR_DISPLAY_CHUNK_PIXELS : 1;

    void delay(uint32_t ms) noexcept;
    uint8_t madctl_value() const noexcept;

    Status write_cmd(uint8_t cmd) noexcept;
    Status write_cmd_data(uint8_t cmd, std::span<const uint8_t> data) noexcept;
    Status set_window(int x, int y, int w, int h) noexcept;
    Status begin_pixels() noexcept;
    void end_pixels() noexcept;
    Status flush_chunk(size_t pixels) noexcept;

    hal::Spi& spi_;
    hal::Gpio* dc_;
    hal::Gpio* cs_;
    hal::Gpio* rst_;
    hal::Gpio* blk_;
    Config cfg_{};
    Options opts_{};
    bool begun_ = false;
    bool display_on_ = false;
    uint8_t chunk_[kChunkPixels * 2u]{};
};

} // namespace cogitor::display
