#pragma once

#include "cogitor/core/config.hpp"
#include "cogitor/display/lcd.hpp"
#include "cogitor/hal/esp32.hpp"

namespace cogitor::display::esp32 {

struct Pins {
    int host = COGITOR_DISPLAY_SPI_HOST;
    int sck = COGITOR_DISPLAY_PIN_SCK;
    int mosi = COGITOR_DISPLAY_PIN_MOSI;
    int miso = -1;
    int dc = COGITOR_DISPLAY_PIN_DC;
    int cs = COGITOR_DISPLAY_PIN_CS;
    int rst = COGITOR_DISPLAY_PIN_RST;
    int blk = COGITOR_DISPLAY_PIN_BLK;
};

inline constexpr Pins default_pins() noexcept
{
    return Pins{};
}

inline constexpr Config default_config() noexcept
{
    Config cfg{};
#if COGITOR_DISPLAY_CONTROLLER
    cfg = st7789_config(COGITOR_DISPLAY_WIDTH, COGITOR_DISPLAY_HEIGHT);
#else
    cfg = gc9a01_config(COGITOR_DISPLAY_WIDTH, COGITOR_DISPLAY_HEIGHT);
#endif
#if COGITOR_DISPLAY_INVERT
    cfg.invert = true;
#else
    cfg.invert = false;
#endif
#if COGITOR_DISPLAY_BGR
    cfg.bgr = true;
#else
    cfg.bgr = false;
#endif
    cfg.x_offset = COGITOR_DISPLAY_X_OFFSET;
    cfg.y_offset = COGITOR_DISPLAY_Y_OFFSET;
    return cfg;
}

/// ESP32 board wrapper that owns the SPI bus, optional control GPIOs and the
/// panel driver. Pin and controller defaults come from Kconfig/menuconfig.
class Esp32Lcd final {
public:
    explicit Esp32Lcd(const Pins& pins = default_pins(),
                      const Config& cfg = default_config(),
                      const Lcd::Options& opts = Lcd::Options{}) noexcept;
    Esp32Lcd(const Esp32Lcd&) = delete;
    Esp32Lcd& operator=(const Esp32Lcd&) = delete;

    Status begin() noexcept;

    const Pins& pins() const noexcept { return pins_; }
    cogitor::display::Lcd& lcd() noexcept { return lcd_; }
    const cogitor::display::Lcd& lcd() const noexcept { return lcd_; }

private:
    Pins pins_;
    hal::esp32::Spi spi_;
    hal::esp32::GpioPin dc_;
    hal::esp32::GpioPin cs_;
    hal::esp32::GpioPin rst_;
    hal::esp32::GpioPin blk_;
    cogitor::display::Lcd lcd_;
};

} // namespace cogitor::display::esp32
