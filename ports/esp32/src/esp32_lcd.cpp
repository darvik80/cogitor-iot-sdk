#include "cogitor/display/esp32_lcd.hpp"

namespace cogitor::display::esp32 {

Esp32Lcd::Esp32Lcd(const Pins& pins, const Config& cfg,
                   const Lcd::Options& opts) noexcept
    : pins_(pins),
      spi_(pins.host, pins.sck, pins.miso, pins.mosi, -1),
      dc_(pins.dc),
      cs_(pins.cs),
      rst_(pins.rst),
      blk_(pins.blk),
      lcd_(spi_, pins.dc >= 0 ? &dc_ : nullptr,
           pins.cs >= 0 ? &cs_ : nullptr,
           pins.rst >= 0 ? &rst_ : nullptr,
           pins.blk >= 0 ? &blk_ : nullptr, cfg, opts)
{
}

Status Esp32Lcd::begin() noexcept
{
    if (pins_.sck < 0 || pins_.mosi < 0 || pins_.dc < 0) {
        return Status::InvalidArg;
    }
    Status st = dc_.begin(true, false);
    if (st != Status::Ok) {
        return st;
    }
    if (pins_.cs >= 0) {
        st = cs_.begin(true, true);
        if (st != Status::Ok) {
            return st;
        }
    }
    if (pins_.rst >= 0) {
        st = rst_.begin(true, true);
        if (st != Status::Ok) {
            return st;
        }
    }
    if (pins_.blk >= 0) {
        st = blk_.begin(true, false);
        if (st != Status::Ok) {
            return st;
        }
    }
    return lcd_.begin();
}

} // namespace cogitor::display::esp32
