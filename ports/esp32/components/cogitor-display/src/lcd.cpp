#include "cogitor/display/lcd.hpp"

#include <cstdint>
#include <span>

#include "cogitor/display/font.hpp"
#include "cogitor/hal/system.hpp"

namespace cogitor::display {

namespace {

constexpr uint8_t kCmdSwReset = 0x01;
constexpr uint8_t kCmdSleepOut = 0x11;
constexpr uint8_t kCmdInvertOff = 0x20;
constexpr uint8_t kCmdInvertOn = 0x21;
constexpr uint8_t kCmdDisplayOff = 0x28;
constexpr uint8_t kCmdDisplayOn = 0x29;
constexpr uint8_t kCmdColumnSet = 0x2A;
constexpr uint8_t kCmdRowSet = 0x2B;
constexpr uint8_t kCmdMemoryWrite = 0x2C;
constexpr uint8_t kCmdMadCtl = 0x36;
constexpr uint8_t kCmdPixelFormat = 0x3A;
constexpr uint8_t kCmdRamCtrl = 0xB0;

constexpr uint8_t kMadCtlMy = 0x80;
constexpr uint8_t kMadCtlMx = 0x40;
constexpr uint8_t kMadCtlMv = 0x20;
constexpr uint8_t kMadCtlBgr = 0x08;

struct InitCmd {
    uint8_t cmd;
    const uint8_t* data;
    uint8_t len;
};

constexpr uint8_t kGc9a01_eb[] = {0x14};
constexpr uint8_t kGc9a01_84[] = {0x60};
constexpr uint8_t kGc9a01_85[] = {0xff};
constexpr uint8_t kGc9a01_86[] = {0xff};
constexpr uint8_t kGc9a01_87[] = {0xff};
constexpr uint8_t kGc9a01_8e[] = {0xff};
constexpr uint8_t kGc9a01_8f[] = {0xff};
constexpr uint8_t kGc9a01_88[] = {0x0a};
constexpr uint8_t kGc9a01_89[] = {0x23};
constexpr uint8_t kGc9a01_8a[] = {0x00};
constexpr uint8_t kGc9a01_8b[] = {0x80};
constexpr uint8_t kGc9a01_8c[] = {0x01};
constexpr uint8_t kGc9a01_8d[] = {0x03};
constexpr uint8_t kGc9a01_90[] = {0x08, 0x08, 0x08, 0x08};
constexpr uint8_t kGc9a01_ff[] = {0x60, 0x01, 0x04};
constexpr uint8_t kGc9a01_c3[] = {0x13};
constexpr uint8_t kGc9a01_c4[] = {0x13};
constexpr uint8_t kGc9a01_c9[] = {0x30};
constexpr uint8_t kGc9a01_be[] = {0x11};
constexpr uint8_t kGc9a01_e1[] = {0x10, 0x0e};
constexpr uint8_t kGc9a01_df[] = {0x21, 0x0c, 0x02};
constexpr uint8_t kGc9a01_f0[] = {0x45, 0x09, 0x08, 0x08, 0x26, 0x2a};
constexpr uint8_t kGc9a01_f1[] = {0x43, 0x70, 0x72, 0x36, 0x37, 0x6f};
constexpr uint8_t kGc9a01_ed[] = {0x1b, 0x0b};
constexpr uint8_t kGc9a01_ae[] = {0x77};
constexpr uint8_t kGc9a01_cd[] = {0x63};
constexpr uint8_t kGc9a01_70[] = {0x07, 0x07, 0x04, 0x0e, 0x0f,
                                   0x09, 0x07, 0x08, 0x03};
constexpr uint8_t kGc9a01_e8[] = {0x34};
constexpr uint8_t kGc9a01_60[] = {0x38, 0x0b, 0x6D, 0x6D,
                                  0x39, 0xf0, 0x6D, 0x6D};
constexpr uint8_t kGc9a01_61[] = {0x38, 0xf4, 0x6D, 0x6D,
                                  0x38, 0xf7, 0x6D, 0x6D};
constexpr uint8_t kGc9a01_62[] = {0x38, 0x0D, 0x71, 0xED, 0x70, 0x70,
                                  0x38, 0x0F, 0x71, 0xEF, 0x70, 0x70};
constexpr uint8_t kGc9a01_63[] = {0x38, 0x11, 0x71, 0xF1, 0x70, 0x70,
                                  0x38, 0x13, 0x71, 0xF3, 0x70, 0x70};
constexpr uint8_t kGc9a01_64[] = {0x28, 0x29, 0xF1, 0x01, 0xF1, 0x00, 0x07};
constexpr uint8_t kGc9a01_66[] = {0x3C, 0x00, 0xCD, 0x67, 0x45,
                                  0x45, 0x10, 0x00, 0x00, 0x00};
constexpr uint8_t kGc9a01_67[] = {0x00, 0x3C, 0x00, 0x00, 0x00,
                                  0x01, 0x54, 0x10, 0x32, 0x98};
constexpr uint8_t kGc9a01_74[] = {0x10, 0x45, 0x80, 0x00, 0x00, 0x4E, 0x00};
constexpr uint8_t kGc9a01_98[] = {0x3e, 0x07};
constexpr uint8_t kGc9a01_99[] = {0x3e, 0x07};

constexpr InitCmd kGc9a01Init[] = {
    {0xfe, nullptr, 0},
    {0xef, nullptr, 0},
    {0xeb, kGc9a01_eb, 1},
    {0x84, kGc9a01_84, 1},
    {0x85, kGc9a01_85, 1},
    {0x86, kGc9a01_86, 1},
    {0x87, kGc9a01_87, 1},
    {0x8e, kGc9a01_8e, 1},
    {0x8f, kGc9a01_8f, 1},
    {0x88, kGc9a01_88, 1},
    {0x89, kGc9a01_89, 1},
    {0x8a, kGc9a01_8a, 1},
    {0x8b, kGc9a01_8b, 1},
    {0x8c, kGc9a01_8c, 1},
    {0x8d, kGc9a01_8d, 1},
    {0x90, kGc9a01_90, 4},
    {0xff, kGc9a01_ff, 3},
    {0xC3, kGc9a01_c3, 1},
    {0xC4, kGc9a01_c4, 1},
    {0xC9, kGc9a01_c9, 1},
    {0xbe, kGc9a01_be, 1},
    {0xe1, kGc9a01_e1, 2},
    {0xdf, kGc9a01_df, 3},
    {0xF0, kGc9a01_f0, 6},
    {0xF1, kGc9a01_f1, 6},
    {0xF2, kGc9a01_f0, 6},
    {0xF3, kGc9a01_f1, 6},
    {0xed, kGc9a01_ed, 2},
    {0xae, kGc9a01_ae, 1},
    {0xcd, kGc9a01_cd, 1},
    {0x70, kGc9a01_70, 9},
    {0xE8, kGc9a01_e8, 1},
    {0x60, kGc9a01_60, 8},
    {0x61, kGc9a01_61, 8},
    {0x62, kGc9a01_62, 12},
    {0x63, kGc9a01_63, 12},
    {0x64, kGc9a01_64, 7},
    {0x66, kGc9a01_66, 10},
    {0x67, kGc9a01_67, 10},
    {0x74, kGc9a01_74, 7},
    {0x98, kGc9a01_98, 2},
    {0x99, kGc9a01_99, 2},
};

constexpr uint8_t kSt7789RamCtrl[] = {0x00, 0xF0};

constexpr uint8_t kColMod16Bit = 0x55;

} // namespace

Lcd::Lcd(hal::Spi& spi, hal::Gpio* dc, hal::Gpio* cs, hal::Gpio* rst,
         hal::Gpio* blk, const Config& cfg, const Options& opts) noexcept
    : spi_(spi), dc_(dc), cs_(cs), rst_(rst), blk_(blk), cfg_(cfg), opts_(opts)
{
}

Lcd::Lcd(hal::Spi& spi, hal::Gpio* dc, hal::Gpio* cs, hal::Gpio* rst,
         hal::Gpio* blk, const Config& cfg) noexcept
    : Lcd(spi, dc, cs, rst, blk, cfg, Options{})
{
}

void Lcd::delay(uint32_t ms) noexcept
{
    if (opts_.delay != nullptr) {
        opts_.delay(ms, opts_.delay_ctx);
    } else {
        hal::delay_ms(ms);
    }
}

uint8_t Lcd::madctl_value() const noexcept
{
    uint8_t value = 0;
    if (cfg_.bgr) {
        value |= kMadCtlBgr;
    }
    if (cfg_.swap_xy) {
        value |= kMadCtlMv;
    }
    if (cfg_.mirror_x) {
        value |= kMadCtlMx;
    }
    if (cfg_.mirror_y) {
        value |= kMadCtlMy;
    }
    return value;
}

Status Lcd::write_cmd_data(uint8_t cmd, std::span<const uint8_t> data) noexcept
{
    if (cs_ != nullptr) {
        cs_->write(false);
    }
    dc_->write(false);
    Status st = spi_.write(std::span<const uint8_t>(&cmd, 1));
    if (st == Status::Ok && !data.empty()) {
        dc_->write(true);
        st = spi_.write(data);
    }
    if (cs_ != nullptr) {
        cs_->write(true);
    }
    return st;
}

Status Lcd::write_cmd(uint8_t cmd) noexcept
{
    return write_cmd_data(cmd, {});
}

Status Lcd::set_window(int x, int y, int w, int h) noexcept
{
    const int x0 = x + cfg_.x_offset;
    const int y0 = y + cfg_.y_offset;
    const int x1 = x0 + w - 1;
    const int y1 = y0 + h - 1;
    const uint8_t caset[4] = {
        static_cast<uint8_t>((x0 >> 8) & 0xFF),
        static_cast<uint8_t>(x0 & 0xFF),
        static_cast<uint8_t>((x1 >> 8) & 0xFF),
        static_cast<uint8_t>(x1 & 0xFF),
    };
    const uint8_t raset[4] = {
        static_cast<uint8_t>((y0 >> 8) & 0xFF),
        static_cast<uint8_t>(y0 & 0xFF),
        static_cast<uint8_t>((y1 >> 8) & 0xFF),
        static_cast<uint8_t>(y1 & 0xFF),
    };
    Status st = write_cmd_data(kCmdColumnSet, caset);
    if (st != Status::Ok) {
        return st;
    }
    return write_cmd_data(kCmdRowSet, raset);
}

Status Lcd::begin_pixels() noexcept
{
    if (cs_ != nullptr) {
        cs_->write(false);
    }
    dc_->write(false);
    const uint8_t cmd = kCmdMemoryWrite;
    Status st = spi_.write(std::span<const uint8_t>(&cmd, 1));
    if (st != Status::Ok) {
        if (cs_ != nullptr) {
            cs_->write(true);
        }
        return st;
    }
    dc_->write(true);
    return Status::Ok;
}

void Lcd::end_pixels() noexcept
{
    if (cs_ != nullptr) {
        cs_->write(true);
    }
}

Status Lcd::flush_chunk(size_t pixels) noexcept
{
    return spi_.write(std::span<const uint8_t>(chunk_, pixels * 2u));
}

Status Lcd::begin() noexcept
{
    if (begun_) {
        return Status::Ok;
    }
    if (dc_ == nullptr) {
        return Status::InvalidArg;
    }
    if (cfg_.width < 1 || cfg_.height < 1 || cfg_.x_offset < 0 ||
        cfg_.y_offset < 0) {
        return Status::InvalidArg;
    }
    const int64_t x_end =
        static_cast<int64_t>(cfg_.x_offset) + static_cast<int64_t>(cfg_.width);
    const int64_t y_end =
        static_cast<int64_t>(cfg_.y_offset) + static_cast<int64_t>(cfg_.height);
    if (x_end > 65536 || y_end > 65536) {
        return Status::InvalidArg;
    }
    if (cfg_.controller != Controller::Gc9a01 &&
        cfg_.controller != Controller::St7789) {
        return Status::InvalidArg;
    }
    if (opts_.spi_hz == 0 ||
        static_cast<uint8_t>(opts_.spi_mode) >
            static_cast<uint8_t>(hal::SpiMode::Mode3)) {
        return Status::InvalidArg;
    }

    if (cs_ != nullptr) {
        cs_->write(true);
    }
    if (blk_ != nullptr) {
        blk_->write(false);
    }
    Status st = spi_.begin(
        hal::SpiConfig{opts_.spi_hz, opts_.spi_mode, false});
    if (st != Status::Ok) {
        return st;
    }

    if (rst_ != nullptr) {
        rst_->write(false);
        delay(10);
        rst_->write(true);
        delay(10);
    } else {
        st = write_cmd(kCmdSwReset);
        if (st != Status::Ok) {
            return st;
        }
        delay(20);
    }

    st = write_cmd(kCmdSleepOut);
    if (st != Status::Ok) {
        return st;
    }
    delay(100);

    const uint8_t madctl = madctl_value();
    st = write_cmd_data(kCmdMadCtl, std::span<const uint8_t>(&madctl, 1));
    if (st != Status::Ok) {
        return st;
    }
    st = write_cmd_data(kCmdPixelFormat,
                        std::span<const uint8_t>(&kColMod16Bit, 1));
    if (st != Status::Ok) {
        return st;
    }

    if (cfg_.controller == Controller::Gc9a01) {
        for (const InitCmd& cmd : kGc9a01Init) {
            const std::span<const uint8_t> data =
                cmd.len == 0 ? std::span<const uint8_t>{}
                             : std::span<const uint8_t>(cmd.data, cmd.len);
            st = write_cmd_data(cmd.cmd, data);
            if (st != Status::Ok) {
                return st;
            }
        }
    } else {
        st = write_cmd_data(kCmdRamCtrl, kSt7789RamCtrl);
        if (st != Status::Ok) {
            return st;
        }
    }

    st = write_cmd(cfg_.invert ? kCmdInvertOn : kCmdInvertOff);
    if (st != Status::Ok) {
        return st;
    }

    begun_ = true;
    display_on_ = false;
    st = fill_rect(0, 0, cfg_.width, cfg_.height, 0);
    if (st != Status::Ok) {
        begun_ = false;
        return st;
    }
    st = write_cmd(kCmdDisplayOn);
    if (st != Status::Ok) {
        begun_ = false;
        return st;
    }
    display_on_ = true;
    if (blk_ != nullptr) {
        blk_->write(true);
    }
    return Status::Ok;
}

Status Lcd::set_display(bool on) noexcept
{
    if (!begun_) {
        return Status::Closed;
    }
    const Status st = write_cmd(on ? kCmdDisplayOn : kCmdDisplayOff);
    if (st == Status::Ok) {
        display_on_ = on;
    }
    return st;
}

Status Lcd::set_invert(bool invert) noexcept
{
    if (!begun_) {
        return Status::Closed;
    }
    const Status st = write_cmd(invert ? kCmdInvertOn : kCmdInvertOff);
    if (st == Status::Ok) {
        cfg_.invert = invert;
    }
    return st;
}

Status Lcd::set_backlight(bool on) noexcept
{
    if (blk_ != nullptr) {
        blk_->write(on);
    }
    return Status::Ok;
}

Status Lcd::fill(uint16_t color) noexcept
{
    return fill_rect(0, 0, cfg_.width, cfg_.height, color);
}

Status Lcd::fill_rect(int x, int y, int w, int h, uint16_t color) noexcept
{
    if (!begun_) {
        return Status::Closed;
    }
    if (w <= 0 || h <= 0) {
        return Status::InvalidArg;
    }
    int64_t x0 = x;
    int64_t y0 = y;
    int64_t x1 = static_cast<int64_t>(x) + static_cast<int64_t>(w);
    int64_t y1 = static_cast<int64_t>(y) + static_cast<int64_t>(h);
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > cfg_.width) {
        x1 = cfg_.width;
    }
    if (y1 > cfg_.height) {
        y1 = cfg_.height;
    }
    if (x0 >= x1 || y0 >= y1) {
        return Status::Ok;
    }
    const int cw = static_cast<int>(x1 - x0);
    const int ch = static_cast<int>(y1 - y0);
    Status st = set_window(static_cast<int>(x0), static_cast<int>(y0), cw, ch);
    if (st != Status::Ok) {
        return st;
    }
    st = begin_pixels();
    if (st != Status::Ok) {
        return st;
    }
    size_t remaining = static_cast<size_t>(cw) * static_cast<size_t>(ch);
    const size_t prefill = remaining < kChunkPixels ? remaining : kChunkPixels;
    for (size_t i = 0; i < prefill; ++i) {
        chunk_[i * 2u] = static_cast<uint8_t>((color >> 8) & 0xFF);
        chunk_[i * 2u + 1u] = static_cast<uint8_t>(color & 0xFF);
    }
    while (remaining > 0) {
        const size_t n = remaining < kChunkPixels ? remaining : kChunkPixels;
        st = flush_chunk(n);
        if (st != Status::Ok) {
            break;
        }
        remaining -= n;
    }
    end_pixels();
    return st;
}

Status Lcd::draw_bitmap(int x, int y, int w, int h,
                        std::span<const uint16_t> pixels) noexcept
{
    if (!begun_) {
        return Status::Closed;
    }
    if (w <= 0 || h <= 0) {
        return Status::InvalidArg;
    }
    if (static_cast<size_t>(w) >
        pixels.size() / static_cast<size_t>(h)) {
        return Status::InvalidArg;
    }
    int64_t x0 = x;
    int64_t y0 = y;
    int64_t x1 = static_cast<int64_t>(x) + static_cast<int64_t>(w);
    int64_t y1 = static_cast<int64_t>(y) + static_cast<int64_t>(h);
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > cfg_.width) {
        x1 = cfg_.width;
    }
    if (y1 > cfg_.height) {
        y1 = cfg_.height;
    }
    if (x0 >= x1 || y0 >= y1) {
        return Status::Ok;
    }
    const int cx = static_cast<int>(x0);
    const int cy = static_cast<int>(y0);
    const int cw = static_cast<int>(x1 - x0);
    const int ch = static_cast<int>(y1 - y0);
    const int sx = cx - x;
    const int sy = cy - y;
    Status st = set_window(cx, cy, cw, ch);
    if (st != Status::Ok) {
        return st;
    }
    st = begin_pixels();
    if (st != Status::Ok) {
        return st;
    }
    for (int row = 0; row < ch && st == Status::Ok; ++row) {
        const uint16_t* src =
            pixels.data() + static_cast<size_t>(sy + row) * static_cast<size_t>(w) +
            static_cast<size_t>(sx);
        for (int col = 0; col < cw; col += static_cast<int>(kChunkPixels)) {
            const size_t n =
                static_cast<size_t>(cw - col) < kChunkPixels
                    ? static_cast<size_t>(cw - col)
                    : kChunkPixels;
            for (size_t i = 0; i < n; ++i) {
                const uint16_t px = src[col + static_cast<int>(i)];
                chunk_[i * 2u] = static_cast<uint8_t>((px >> 8) & 0xFF);
                chunk_[i * 2u + 1u] = static_cast<uint8_t>(px & 0xFF);
            }
            st = flush_chunk(n);
            if (st != Status::Ok) {
                break;
            }
        }
    }
    end_pixels();
    return st;
}

Status Lcd::draw_pixel(int x, int y, uint16_t color) noexcept
{
    if (!begun_) {
        return Status::Closed;
    }
    if (x < 0 || y < 0 || x >= cfg_.width || y >= cfg_.height) {
        return Status::Ok;
    }
    return fill_rect(x, y, 1, 1, color);
}

Status Lcd::draw_text(int x, int y, std::string_view text,
                      uint16_t color) noexcept
{
    if (!begun_) {
        return Status::Closed;
    }
    uint16_t glyph[kFontWidth * kFontHeight]{};
    int cx = x;
    for (const char ch : text) {
        if (ch == '\n') {
            cx = x;
            y += kFontHeight;
            continue;
        }
        const uint8_t* rows = glyph8x8(static_cast<uint8_t>(ch));
        for (int row = 0; row < kFontHeight; ++row) {
            for (int col = 0; col < kFontWidth; ++col) {
                const bool on = ((rows[row] >> (7 - col)) & 1u) != 0;
                glyph[row * kFontWidth + col] = on ? color : 0;
            }
        }
        const Status st = draw_bitmap(cx, y, kFontWidth, kFontHeight,
                                      std::span<const uint16_t>(glyph));
        if (st != Status::Ok) {
            return st;
        }
        cx += kFontWidth;
    }
    return Status::Ok;
}

} // namespace cogitor::display
