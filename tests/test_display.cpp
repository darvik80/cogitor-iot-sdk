#include <climits>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "cogitor/core/config.hpp"
#include "cogitor/display/esp32_lcd.hpp"
#include "cogitor/display/font.hpp"
#include "cogitor/display/lcd.hpp"
#include "cogitor/display/types.hpp"
#include "cogitor/hal/gpio.hpp"
#include "cogitor/hal/spi.hpp"
#include "harness.hpp"

namespace tests {

namespace {

using namespace cogitor;
using namespace cogitor::display;

void record_delay(uint32_t ms, void* ctx)
{
    static_cast<std::vector<uint32_t>*>(ctx)->push_back(ms);
}

struct CapGpio final : hal::Gpio {
    bool level = false;
    std::vector<bool> log;

    void write(bool high) noexcept override
    {
        level = high;
        log.push_back(high);
    }
    bool read() const noexcept override { return level; }
};

struct CapSpi final : hal::Spi {
    struct Tx {
        std::vector<uint8_t> data;
        bool dc = false;
        bool cs = false;
    };

    CapGpio* dc = nullptr;
    CapGpio* cs = nullptr;
    hal::SpiConfig cfg{};
    bool begun = false;
    Status begin_status = Status::Ok;
    Status transfer_status = Status::Ok;
    int fail_on_call = -1;
    uint32_t calls = 0;
    uint32_t begin_calls = 0;
    std::vector<Tx> tx;

    Status begin(const hal::SpiConfig& c) override
    {
        ++begin_calls;
        cfg = c;
        begun = false;
        if (begin_status != Status::Ok) {
            return begin_status;
        }
        if (c.clock_hz == 0 ||
            static_cast<uint8_t>(c.mode) >
                static_cast<uint8_t>(hal::SpiMode::Mode3)) {
            return Status::InvalidArg;
        }
        begun = true;
        return Status::Ok;
    }

    Status transfer(std::span<const uint8_t> out,
                    std::span<uint8_t> in) override
    {
        (void)in;
        ++calls;
        if (!begun) {
            return Status::Closed;
        }
        if (transfer_status != Status::Ok) {
            return transfer_status;
        }
        if (fail_on_call > 0 && static_cast<int>(calls) == fail_on_call) {
            return Status::IoError;
        }
        Tx t;
        t.data.assign(out.begin(), out.end());
        t.dc = dc != nullptr ? dc->level : false;
        t.cs = cs != nullptr ? cs->level : false;
        tx.push_back(t);
        return Status::Ok;
    }

    void fail_next() noexcept
    {
        fail_on_call = static_cast<int>(calls) + 1;
    }
};

struct Bus {
    CapGpio dc;
    CapGpio cs;
    CapGpio rst;
    CapGpio blk;
    CapSpi spi;
    std::vector<uint32_t> delays;

    Bus()
    {
        spi.dc = &dc;
        spi.cs = &cs;
    }

    Lcd::Options options(uint32_t hz = 40000000,
                         hal::SpiMode mode = hal::SpiMode::Mode3)
    {
        Lcd::Options o{};
        o.spi_hz = hz;
        o.spi_mode = mode;
        o.delay = &record_delay;
        o.delay_ctx = &delays;
        return o;
    }
};

struct WireCmd {
    uint8_t cmd = 0;
    std::vector<uint8_t> data;
};

std::vector<WireCmd> parse_commands(const std::vector<CapSpi::Tx>& tx,
                                    size_t from = 0)
{
    std::vector<WireCmd> out;
    for (size_t i = from; i < tx.size(); ++i) {
        const CapSpi::Tx& t = tx[i];
        if (!t.dc) {
            if (t.data.size() == 1) {
                WireCmd c;
                c.cmd = t.data[0];
                out.push_back(std::move(c));
            } else if (!out.empty()) {
                out.back().data.insert(out.back().data.end(), t.data.begin(),
                                       t.data.end());
            }
        } else if (!out.empty()) {
            out.back().data.insert(out.back().data.end(), t.data.begin(),
                                   t.data.end());
        }
    }
    return out;
}

struct ExpCmd {
    uint8_t cmd;
    std::vector<uint8_t> data;
};

bool same_cmd(const WireCmd& got, const ExpCmd& want)
{
    return got.cmd == want.cmd && got.data == want.data;
}

std::vector<uint8_t> fill_bytes(uint16_t color, size_t pixels)
{
    std::vector<uint8_t> out;
    out.reserve(pixels * 2u);
    for (size_t i = 0; i < pixels; ++i) {
        out.push_back(static_cast<uint8_t>((color >> 8) & 0xFF));
        out.push_back(static_cast<uint8_t>(color & 0xFF));
    }
    return out;
}

std::vector<uint8_t> glyph_pixel_bytes(uint8_t ch, uint16_t color, int w,
                                       int h, int sx = 0, int sy = 0)
{
    const uint8_t* rows = glyph8x8(ch);
    std::vector<uint8_t> out;
    out.reserve(static_cast<size_t>(w) * static_cast<size_t>(h) * 2u);
    for (int row = sy; row < sy + h; ++row) {
        for (int col = sx; col < sx + w; ++col) {
            const bool on = ((rows[row] >> (7 - col)) & 1u) != 0;
            const uint16_t px = on ? color : 0;
            out.push_back(static_cast<uint8_t>((px >> 8) & 0xFF));
            out.push_back(static_cast<uint8_t>(px & 0xFF));
        }
    }
    return out;
}

bool all_cs_active(const std::vector<CapSpi::Tx>& tx, size_t from = 0)
{
    for (size_t i = from; i < tx.size(); ++i) {
        if (tx[i].cs) {
            return false;
        }
    }
    return true;
}

// ---- Types / font ---------------------------------------------------------

void test_types_and_font()
{
    CHECK_EQ_INT(rgb565(255, 0, 0), 0xF800);
    CHECK_EQ_INT(rgb565(0, 255, 0), 0x07E0);
    CHECK_EQ_INT(rgb565(0, 0, 255), 0x001F);
    CHECK_EQ_INT(rgb565(255, 255, 255), 0xFFFF);
    CHECK_EQ_INT(rgb565(0, 0, 0), 0);
    CHECK_EQ_INT(rgb565(0x08, 0x04, 0x08), 0x0821);
    CHECK_EQ_INT(rgb565(0xF8, 0xFC, 0xF8), 0xFFFF);
    CHECK_EQ_INT(rgb565(0x07, 0x03, 0x07), 0);

    CHECK_EQ_INT(swap565(0x1234), 0x3412);
    CHECK_EQ_INT(swap565(swap565(0xABCD)), 0xABCD);
    CHECK_EQ_INT(swap565(0), 0);

    const uint8_t matrix[16] = {0, 8, 2, 10, 12, 4, 14, 6,
                                3, 11, 1, 9, 15, 7, 13, 5};
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            CHECK_EQ_INT(bayer4x4(x, y), matrix[y * 4 + x]);
            CHECK_EQ_INT(bayer4x4(x + 4, y + 8), matrix[y * 4 + x]);
        }
    }
    CHECK_EQ_INT(bayer4x4(-1, -1), 5);
    CHECK_EQ_INT(bayer4x4(-4, 0), 0);

    CHECK_EQ_INT(rgb565_dithered(0, 0, 0, 0, 0), 0);
    CHECK_EQ_INT(rgb565_dithered(255, 255, 255, 0, 0), 0xFFFF);
    CHECK_EQ_INT(rgb565_dithered(255, 255, 255, 3, 3), 0xFFFF);
    CHECK_EQ_INT(rgb565_dithered(128, 64, 32, 0, 0), 0x79E3);
    CHECK_EQ_INT(rgb565_dithered(128, 64, 32, 1, 0), 0x8204);

    const Config gc = gc9a01_config(100, 80);
    CHECK_EQ_INT(gc.width, 100);
    CHECK_EQ_INT(gc.height, 80);
    CHECK(gc.controller == Controller::Gc9a01);
    CHECK(gc.invert);
    CHECK(gc.bgr);
    CHECK(!gc.swap_xy && !gc.mirror_x && !gc.mirror_y);
    CHECK_EQ_INT(gc.x_offset, 0);
    CHECK_EQ_INT(gc.y_offset, 0);

    const Config st = st7789_config();
    CHECK_EQ_INT(st.width, 240);
    CHECK_EQ_INT(st.height, 240);
    CHECK(st.controller == Controller::St7789);
    CHECK(st.invert);
    CHECK(!st.bgr);

    // Font table spot checks.
    const uint8_t exclaim[8] = {0x18, 0x3C, 0x3C, 0x18, 0x18, 0, 0x18, 0};
    const uint8_t* g = glyph8x8('!');
    for (int i = 0; i < 8; ++i) {
        CHECK_EQ_INT(g[i], exclaim[i]);
    }
    const uint8_t letter_a[8] = {0x0C, 0x1E, 0x33, 0x63, 0x7F, 0x63, 0x63, 0};
    g = glyph8x8('A');
    for (int i = 0; i < 8; ++i) {
        CHECK_EQ_INT(g[i], letter_a[i]);
    }
    const uint8_t* space = glyph8x8(' ');
    for (int i = 0; i < 8; ++i) {
        CHECK_EQ_INT(space[i], 0);
    }
    // Lowercase 'a', tilde, and 127.
    const uint8_t letter_lower_a[8] = {0, 0, 0x1E, 0x30, 0x3E, 0x33, 0x6E, 0};
    g = glyph8x8('a');
    for (int i = 0; i < 8; ++i) {
        CHECK_EQ_INT(g[i], letter_lower_a[i]);
    }
    const uint8_t tilde[8] = {0x76, 0xDC, 0, 0, 0, 0, 0, 0};
    g = glyph8x8('~');
    for (int i = 0; i < 8; ++i) {
        CHECK_EQ_INT(g[i], tilde[i]);
    }
    const uint8_t* del = glyph8x8(127);
    for (int i = 0; i < 8; ++i) {
        CHECK_EQ_INT(del[i], 0);
    }
    // Control / non-ASCII bytes alias space.
    CHECK(glyph8x8(0) == space);
    CHECK(glyph8x8(31) == space);
    CHECK(glyph8x8(128) == space);
    CHECK(glyph8x8(255) == space);
    CHECK(glyph8x8(' ') == space);
    CHECK(glyph8x8(32) == space);
    CHECK(glyph8x8(126) != space);
}

// ---- Begin validation / failure ------------------------------------------

void test_begin_validation()
{
    {
        Bus b;
        Config cfg = st7789_config(2, 2);
        Lcd lcd(b.spi, nullptr, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd.begin() == Status::InvalidArg);
        CHECK(!lcd.begun());
        CHECK_EQ_INT(b.spi.begin_calls, 0);
    }
    {
        Bus b;
        Config cfg = st7789_config(0, 2);
        Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd.begin() == Status::InvalidArg);
        cfg.width = -1;
        Lcd lcd2(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd2.begin() == Status::InvalidArg);
        cfg = st7789_config(2, 0);
        Lcd lcd3(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd3.begin() == Status::InvalidArg);
        cfg = st7789_config(2, 2);
        cfg.x_offset = -1;
        Lcd lcd4(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd4.begin() == Status::InvalidArg);
        cfg.x_offset = 0;
        cfg.y_offset = -1;
        Lcd lcd5(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd5.begin() == Status::InvalidArg);
        cfg = st7789_config(1, 1);
        cfg.x_offset = 65536;
        Lcd lcd6(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd6.begin() == Status::InvalidArg);
        cfg.x_offset = 65535;
        cfg.y_offset = 65536;
        Lcd lcd7(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd7.begin() == Status::InvalidArg);
        cfg.y_offset = 65535;
        Lcd lcd8(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd8.begin() == Status::Ok);
        CHECK(lcd8.begun());
        cfg = st7789_config(2, 2);
        cfg.controller = static_cast<Controller>(2);
        Lcd lcd9(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd9.begin() == Status::InvalidArg);
        CHECK_EQ_INT(b.spi.begin_calls, 1);
    }
    {
        Bus b;
        Lcd::Options o = b.options();
        o.spi_hz = 0;
        Config cfg = st7789_config(2, 2);
        Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, o);
        CHECK(lcd.begin() == Status::InvalidArg);
        o = b.options();
        o.spi_mode = static_cast<hal::SpiMode>(4);
        Lcd lcd2(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, o);
        CHECK(lcd2.begin() == Status::InvalidArg);
        CHECK_EQ_INT(b.spi.begin_calls, 0);
    }
    {
        Bus b;
        b.spi.begin_status = Status::IoError;
        Lcd::Options o = b.options();
        Config cfg = st7789_config(2, 2);
        Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, o);
        CHECK(lcd.begin() == Status::IoError);
        CHECK(!lcd.begun());
        CHECK_EQ_INT(b.spi.begin_calls, 1);
        CHECK_EQ_INT(b.spi.tx.size(), 0);
        CHECK(b.cs.level);
        CHECK(!b.blk.level);
        CHECK(!lcd.begun());
        CHECK(lcd.fill(0xFFFF) == Status::Closed);
    }
}

// ---- ST7789 / GC9A01 init sequences ---------------------------------------

void test_st7789_sequence()
{
    Bus b;
    Config cfg = st7789_config(2, 2);
    Lcd::Options o = b.options();
    Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, o);
    CHECK_EQ_INT(lcd.width(), 2);
    CHECK_EQ_INT(lcd.height(), 2);
    CHECK(!lcd.begun());

    CHECK(lcd.begin() == Status::Ok);
    CHECK(lcd.begun());
    CHECK_EQ_INT(b.spi.begin_calls, 1);
    CHECK_EQ_INT(b.spi.cfg.clock_hz, 40000000);
    CHECK(b.spi.cfg.mode == hal::SpiMode::Mode3);
    CHECK(!b.spi.cfg.lsb_first);

    // Hardware reset + sleep-out + init delays.
    CHECK_EQ_INT(b.delays.size(), 3);
    if (b.delays.size() == 3) {
        CHECK_EQ_INT(b.delays[0], 10);
        CHECK_EQ_INT(b.delays[1], 10);
        CHECK_EQ_INT(b.delays[2], 100);
    }
    CHECK_EQ_INT(b.rst.log.size(), 2);
    if (b.rst.log.size() == 2) {
        CHECK(!b.rst.log[0]);
        CHECK(b.rst.log[1]);
    }
    CHECK_EQ_INT(b.blk.log.size(), 2);
    if (b.blk.log.size() == 2) {
        CHECK(!b.blk.log[0]);
        CHECK(b.blk.log[1]);
    }
    CHECK(b.cs.level);
    CHECK(b.blk.level);
    CHECK(all_cs_active(b.spi.tx));

    const std::vector<WireCmd> cmds = parse_commands(b.spi.tx);
    CHECK_EQ_INT(cmds.size(), 9);
    const std::vector<ExpCmd> expected = {
        {0x11, {}},
        {0x36, {0x00}},  // st7789_config: invert on, RGB
        {0x3A, {0x55}},
        {0xB0, {0x00, 0xF0}},
        {0x21, {}},
        {0x2A, {0x00, 0x00, 0x00, 0x01}},
        {0x2B, {0x00, 0x00, 0x00, 0x01}},
        {0x2C, fill_bytes(0x0000, 4)},
        {0x29, {}},
    };
    if (cmds.size() == expected.size()) {
        for (size_t i = 0; i < expected.size(); ++i) {
            CHECK(same_cmd(cmds[i], expected[i]));
        }
    }

    // Idempotent begin.
    const size_t tx_before = b.spi.tx.size();
    const size_t delays_before = b.delays.size();
    CHECK(lcd.begin() == Status::Ok);
    CHECK_EQ_INT(b.spi.tx.size(), tx_before);
    CHECK_EQ_INT(b.spi.begin_calls, 1);
    CHECK_EQ_INT(b.delays.size(), delays_before);

    // Invert disabled selects INVOFF and BGR/MADCTL flags.
    Bus b2;
    Config cfg2 = st7789_config(1, 1);
    cfg2.invert = false;
    cfg2.bgr = true;
    cfg2.swap_xy = true;
    cfg2.mirror_x = true;
    cfg2.mirror_y = true;
    Lcd lcd2(b2.spi, &b2.dc, &b2.cs, &b2.rst, &b2.blk, cfg2, b2.options());
    CHECK(lcd2.begin() == Status::Ok);
    const std::vector<WireCmd> cmds2 = parse_commands(b2.spi.tx);
    CHECK(cmds2.size() >= 5);
    if (cmds2.size() >= 5) {
        CHECK_EQ_INT(cmds2[1].cmd, 0x36);
        CHECK_EQ_INT(cmds2[1].data.size(), 1);
        if (cmds2[1].data.size() == 1) {
            // BGR 0x08 | MV 0x20 | MX 0x40 | MY 0x80
            CHECK_EQ_INT(cmds2[1].data[0], 0xE8);
        }
        CHECK_EQ_INT(cmds2[4].cmd, 0x20);
    }

    // Without RST: software reset + 20ms delay; no CS/BLK lines.
    Bus b3;
    Config cfg3 = st7789_config(1, 1);
    cfg3.invert = true;
    Lcd lcd3(b3.spi, &b3.dc, nullptr, nullptr, nullptr, cfg3, b3.options());
    CHECK(lcd3.begin() == Status::Ok);
    CHECK_EQ_INT(b3.delays.size(), 2);
    if (b3.delays.size() == 2) {
        CHECK_EQ_INT(b3.delays[0], 20);
        CHECK_EQ_INT(b3.delays[1], 100);
    }
    const std::vector<WireCmd> cmds3 = parse_commands(b3.spi.tx);
    CHECK_EQ_INT(cmds3.size(), 10);
    if (cmds3.size() == 10) {
        CHECK_EQ_INT(cmds3[0].cmd, 0x01);
        CHECK_EQ_INT(cmds3[1].cmd, 0x11);
        CHECK_EQ_INT(cmds3[2].cmd, 0x36);
        CHECK_EQ_INT(cmds3[5].cmd, 0x21);
        CHECK_EQ_INT(cmds3[9].cmd, 0x29);
    }
    CHECK(all_cs_active(b3.spi.tx));
}

void test_gc9a01_sequence()
{
    Bus b;
    Config cfg = gc9a01_config(1, 1);
    Lcd::Options o = b.options(20000000, hal::SpiMode::Mode0);
    Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, o);
    CHECK(lcd.begin() == Status::Ok);
    CHECK_EQ_INT(b.spi.cfg.clock_hz, 20000000);
    CHECK(b.spi.cfg.mode == hal::SpiMode::Mode0);
    CHECK(all_cs_active(b.spi.tx));

    const std::vector<WireCmd> cmds = parse_commands(b.spi.tx);
    const std::vector<ExpCmd> vendor = {
        {0xfe, {}},
        {0xef, {}},
        {0xeb, {0x14}},
        {0x84, {0x60}},
        {0x85, {0xff}},
        {0x86, {0xff}},
        {0x87, {0xff}},
        {0x8e, {0xff}},
        {0x8f, {0xff}},
        {0x88, {0x0a}},
        {0x89, {0x23}},
        {0x8a, {0x00}},
        {0x8b, {0x80}},
        {0x8c, {0x01}},
        {0x8d, {0x03}},
        {0x90, {0x08, 0x08, 0x08, 0x08}},
        {0xff, {0x60, 0x01, 0x04}},
        {0xC3, {0x13}},
        {0xC4, {0x13}},
        {0xC9, {0x30}},
        {0xbe, {0x11}},
        {0xe1, {0x10, 0x0e}},
        {0xdf, {0x21, 0x0c, 0x02}},
        {0xF0, {0x45, 0x09, 0x08, 0x08, 0x26, 0x2a}},
        {0xF1, {0x43, 0x70, 0x72, 0x36, 0x37, 0x6f}},
        {0xF2, {0x45, 0x09, 0x08, 0x08, 0x26, 0x2a}},
        {0xF3, {0x43, 0x70, 0x72, 0x36, 0x37, 0x6f}},
        {0xed, {0x1b, 0x0b}},
        {0xae, {0x77}},
        {0xcd, {0x63}},
        {0x70, {0x07, 0x07, 0x04, 0x0e, 0x0f, 0x09, 0x07, 0x08, 0x03}},
        {0xE8, {0x34}},
        {0x60, {0x38, 0x0b, 0x6D, 0x6D, 0x39, 0xf0, 0x6D, 0x6D}},
        {0x61, {0x38, 0xf4, 0x6D, 0x6D, 0x38, 0xf7, 0x6D, 0x6D}},
        {0x62, {0x38, 0x0D, 0x71, 0xED, 0x70, 0x70, 0x38, 0x0F, 0x71, 0xEF, 0x70,
                0x70}},
        {0x63, {0x38, 0x11, 0x71, 0xF1, 0x70, 0x70, 0x38, 0x13, 0x71, 0xF3, 0x70,
                0x70}},
        {0x64, {0x28, 0x29, 0xF1, 0x01, 0xF1, 0x00, 0x07}},
        {0x66, {0x3C, 0x00, 0xCD, 0x67, 0x45, 0x45, 0x10, 0x00, 0x00, 0x00}},
        {0x67, {0x00, 0x3C, 0x00, 0x00, 0x00, 0x01, 0x54, 0x10, 0x32, 0x98}},
        {0x74, {0x10, 0x45, 0x80, 0x00, 0x00, 0x4E, 0x00}},
        {0x98, {0x3e, 0x07}},
        {0x99, {0x3e, 0x07}},
    };
    CHECK_EQ_INT(vendor.size(), 42);
    const std::vector<ExpCmd> expected = {
        {0x11, {}},
        {0x36, {0x08}},  // gc9a01_config: BGR
        {0x3A, {0x55}},
    };
    CHECK_EQ_INT(cmds.size(), 3 + vendor.size() + 5);
    if (cmds.size() == 3 + vendor.size() + 5) {
        for (size_t i = 0; i < 3; ++i) {
            CHECK(same_cmd(cmds[i], expected[i]));
        }
        for (size_t i = 0; i < vendor.size(); ++i) {
            const WireCmd& got = cmds[3 + i];
            const ExpCmd& want = vendor[i];
            const bool ok = same_cmd(got, want);
            if (!ok) {
                CHECK_EQ_INT(got.cmd, want.cmd);
                CHECK(got.data == want.data);
            }
            CHECK(ok);
        }
        const size_t tail = 3 + vendor.size();
        CHECK_EQ_INT(cmds[tail + 0].cmd, 0x21);
        CHECK_EQ_INT(cmds[tail + 1].cmd, 0x2A);
        CHECK_EQ_INT(cmds[tail + 2].cmd, 0x2B);
        CHECK_EQ_INT(cmds[tail + 3].cmd, 0x2C);
        CHECK_EQ_INT(cmds[tail + 4].cmd, 0x29);
    }

    // Invert off + no reset + optional lines omitted.
    Bus b2;
    Config cfg2 = gc9a01_config(1, 1);
    cfg2.invert = false;
    Lcd lcd2(b2.spi, &b2.dc, nullptr, nullptr, nullptr, cfg2, b2.options());
    CHECK(lcd2.begin() == Status::Ok);
    const std::vector<WireCmd> cmds2 = parse_commands(b2.spi.tx);
    CHECK_EQ_INT(cmds2.size(), 1 + 2 + 1 + 42 + 1 + 3 + 1);
    if (cmds2.size() == 51) {
        CHECK_EQ_INT(cmds2[0].cmd, 0x01);
        CHECK_EQ_INT(cmds2[1].cmd, 0x11);
        CHECK_EQ_INT(cmds2[2].cmd, 0x36);
        CHECK_EQ_INT(cmds2[2].data[0], 0x08);
        CHECK_EQ_INT(cmds2[3].cmd, 0x3A);
        CHECK_EQ_INT(cmds2[3].data[0], 0x55);
        CHECK_EQ_INT(cmds2[4].cmd, 0xFE);
        CHECK_EQ_INT(cmds2[4 + 42].cmd, 0x20);
        CHECK_EQ_INT(cmds2[4 + 42 + 1].cmd, 0x2A);
        CHECK_EQ_INT(cmds2[4 + 42 + 2].cmd, 0x2B);
        CHECK_EQ_INT(cmds2[4 + 42 + 3].cmd, 0x2C);
        CHECK_EQ_INT(cmds2[4 + 42 + 4].cmd, 0x29);
    }
    CHECK_EQ_INT(b2.delays.size(), 2);
    if (b2.delays.size() == 2) {
        CHECK_EQ_INT(b2.delays[0], 20);
        CHECK_EQ_INT(b2.delays[1], 100);
    }
}

void test_begin_failures()
{
    // Successful baseline to learn transfer call positions.
    uint32_t total_calls = 0;
    {
        Bus b;
        Config cfg = st7789_config(2, 2);
        Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd.begin() == Status::Ok);
        total_calls = b.spi.calls;
        CHECK(total_calls >= 15);
    }

    // Failing on the first transfer rejects the begin and releases CS.
    {
        Bus b;
        b.spi.fail_on_call = 1;
        Config cfg = st7789_config(2, 2);
        Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd.begin() == Status::IoError);
        CHECK(!lcd.begun());
        CHECK(b.cs.level);
        CHECK_EQ_INT(b.spi.tx.size(), 0);
        // Second begin retries cleanly.
        b.spi.fail_on_call = -1;
        CHECK(lcd.begin() == Status::Ok);
        CHECK(lcd.begun());
        CHECK_EQ_INT(b.spi.begin_calls, 2);
    }

    // Failing on a data transfer during MADCTL.
    {
        Bus b;
        b.spi.fail_on_call = 3;  // CM: 0x11 cmd, 0x36 cmd, 0x36 data
        Config cfg = st7789_config(2, 2);
        Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd.begin() == Status::IoError);
        CHECK(!lcd.begun());
        CHECK(b.cs.level);
    }

    // Failing on the last (DISPON) transfer rolls back begun.
    {
        Bus b;
        b.spi.fail_on_call = static_cast<int>(total_calls);
        Config cfg = st7789_config(2, 2);
        Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd.begin() == Status::IoError);
        CHECK(!lcd.begun());
        CHECK(b.cs.level);
        CHECK(!b.blk.level);
    }

    // Failing in the middle of the initial black fill releases CS.
    {
        Bus b;
        b.spi.fail_on_call = static_cast<int>(total_calls) - 1;
        Config cfg = st7789_config(2, 2);
        Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd.begin() == Status::IoError);
        CHECK(!lcd.begun());
        CHECK(b.cs.level);
    }

    // Failing during the GC9A01 vendor table.
    {
        Bus b;
        b.spi.fail_on_call = 6;
        Config cfg = gc9a01_config(2, 2);
        Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd.begin() == Status::IoError);
        CHECK(!lcd.begun());
        CHECK(b.cs.level);
    }

    // transfer_status error path.
    {
        Bus b;
        b.spi.transfer_status = Status::Timeout;
        Config cfg = st7789_config(2, 2);
        Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
        CHECK(lcd.begin() == Status::Timeout);
        CHECK(!lcd.begun());
        b.spi.transfer_status = Status::Ok;
        b.spi.fail_on_call = -1;
        CHECK(lcd.begin() == Status::Ok);
    }
}

// ---- Drawing --------------------------------------------------------------

void test_drawing_and_clipping()
{
    // Build a started 6x5 panel with offsets (2,3).
    Bus b;
    Config cfg = st7789_config(6, 5);
    cfg.x_offset = 2;
    cfg.y_offset = 3;
    Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
    CHECK(lcd.begin() == Status::Ok);

    // fill_rect with offsets: 3x2 at (1,1) -> x 3..5, y 4..5.
    size_t mark = b.spi.tx.size();
    CHECK(lcd.fill_rect(1, 1, 3, 2, 0x1234) == Status::Ok);
    CHECK(all_cs_active(b.spi.tx, mark));
    std::vector<WireCmd> cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 3);
    if (cmds.size() == 3) {
        CHECK_EQ_INT(cmds[0].cmd, 0x2A);
        CHECK((cmds[0].data == std::vector<uint8_t>{0, 3, 0, 5}));
        CHECK_EQ_INT(cmds[1].cmd, 0x2B);
        CHECK((cmds[1].data == std::vector<uint8_t>{0, 4, 0, 5}));
        CHECK_EQ_INT(cmds[2].cmd, 0x2C);
        CHECK(cmds[2].data == fill_bytes(0x1234, 6));
    }

    // Actually parse_commands merges 2C data into cmds[2], so expect 3 commands.
    mark = b.spi.tx.size();
    CHECK(lcd.fill(0xBEEF) == Status::Ok);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 3);
    if (cmds.size() == 3) {
        CHECK((cmds[0].data == std::vector<uint8_t>{0, 2, 0, 7}));
        CHECK((cmds[1].data == std::vector<uint8_t>{0, 3, 0, 7}));
        CHECK(cmds[2].data == fill_bytes(0xBEEF, 30));
    }

    // Clipping: (-2,-1,4,3) -> 0..1 x 0..1.
    mark = b.spi.tx.size();
    CHECK(lcd.fill_rect(-2, -1, 4, 3, 0xABCD) == Status::Ok);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 3);
    if (cmds.size() == 3) {
        CHECK((cmds[0].data == std::vector<uint8_t>{0, 2, 0, 3}));
        CHECK((cmds[1].data == std::vector<uint8_t>{0, 3, 0, 4}));
        CHECK(cmds[2].data == fill_bytes(0xABCD, 4));
    }

    // Clipping right/bottom edge.
    mark = b.spi.tx.size();
    CHECK(lcd.fill_rect(4, 3, 10, 10, 0x5555) == Status::Ok);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 3);
    if (cmds.size() == 3) {
        CHECK((cmds[0].data == std::vector<uint8_t>{0, 6, 0, 7}));
        CHECK((cmds[1].data == std::vector<uint8_t>{0, 6, 0, 7}));
        CHECK(cmds[2].data == fill_bytes(0x5555, 4));
    }

    // Completely clipped rectangles emit nothing.
    mark = b.spi.tx.size();
    CHECK(lcd.fill_rect(6, 0, 1, 1, 0xFFFF) == Status::Ok);
    CHECK(lcd.fill_rect(-5, 0, 2, 1, 0xFFFF) == Status::Ok);
    CHECK(lcd.fill_rect(0, 5, 1, 1, 0xFFFF) == Status::Ok);
    CHECK(lcd.fill_rect(0, -2, 1, 2, 0xFFFF) == Status::Ok);
    CHECK_EQ_INT(b.spi.tx.size(), mark);

    // Invalid dimensions.
    CHECK(lcd.fill_rect(0, 0, 0, 1, 0) == Status::InvalidArg);
    CHECK(lcd.fill_rect(0, 0, 1, 0, 0) == Status::InvalidArg);
    CHECK(lcd.fill_rect(0, 0, -1, 1, 0) == Status::InvalidArg);
    CHECK(lcd.fill_rect(0, 0, 1, -1, 0) == Status::InvalidArg);
    CHECK_EQ_INT(b.spi.tx.size(), mark);

    // Extreme coordinates do not overflow.
    CHECK(lcd.fill_rect(INT_MAX, INT_MIN, 5, 5, 0) == Status::Ok);
    CHECK_EQ_INT(b.spi.tx.size(), mark);

    // draw_pixel: out-of-bounds no-op, in-bounds 1x1.
    CHECK(lcd.draw_pixel(-1, 0, 0xFFFF) == Status::Ok);
    CHECK(lcd.draw_pixel(6, 0, 0xFFFF) == Status::Ok);
    CHECK(lcd.draw_pixel(0, 5, 0xFFFF) == Status::Ok);
    CHECK(lcd.draw_pixel(INT_MIN, INT_MIN, 0xFFFF) == Status::Ok);
    CHECK_EQ_INT(b.spi.tx.size(), mark);
    CHECK(lcd.draw_pixel(4, 2, 0x0102) == Status::Ok);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 3);
    if (cmds.size() == 3) {
        CHECK((cmds[0].data == std::vector<uint8_t>{0, 6, 0, 6}));
        CHECK((cmds[1].data == std::vector<uint8_t>{0, 5, 0, 5}));
        CHECK(cmds[2].data == fill_bytes(0x0102, 1));
    }

    // draw_bitmap exact pixels: 3x2 at (1,2).
    const std::vector<uint16_t> bmp = {0x0001, 0x0002, 0x0003,
                                       0x0004, 0x0005, 0x0006};
    mark = b.spi.tx.size();
    CHECK(lcd.draw_bitmap(1, 2, 3, 2,
                          std::span<const uint16_t>(bmp.data(), bmp.size())) ==
          Status::Ok);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 3);
    if (cmds.size() == 3) {
        CHECK((cmds[0].data == std::vector<uint8_t>{0, 3, 0, 5}));
        CHECK((cmds[1].data == std::vector<uint8_t>{0, 5, 0, 6}));
        const std::vector<uint8_t> wanted = {0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6};
        CHECK(cmds[2].data == wanted);
    }

    // draw_bitmap clipping from negative origin uses source offset.
    const std::vector<uint16_t> bmp2 = {0x1000, 0x1001, 0x1002,
                                        0x2000, 0x2001, 0x2002,
                                        0x3000, 0x3001, 0x3002};
    mark = b.spi.tx.size();
    CHECK(lcd.draw_bitmap(-1, -2, 3, 3,
                          std::span<const uint16_t>(bmp2.data(), bmp2.size())) ==
          Status::Ok);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 3);
    if (cmds.size() == 3) {
        CHECK((cmds[0].data == std::vector<uint8_t>{0, 2, 0, 3}));
        CHECK((cmds[1].data == std::vector<uint8_t>{0, 3, 0, 3}));
        // y=-2,h=3 => clipped rows y=0 only, source row 2, cols 1..2.
        const std::vector<uint8_t> wanted = {0x30, 0x01, 0x30, 0x02};
        CHECK(cmds[2].data == wanted);
    }

    // Bottom-right clipping.
    mark = b.spi.tx.size();
    CHECK(lcd.draw_bitmap(4, 4, 3, 2,
                          std::span<const uint16_t>(bmp.data(), bmp.size())) ==
          Status::Ok);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 3);
    if (cmds.size() == 3) {
        CHECK((cmds[0].data == std::vector<uint8_t>{0, 6, 0, 7}));
        CHECK((cmds[1].data == std::vector<uint8_t>{0, 7, 0, 7}));
        const std::vector<uint8_t> wanted = {0, 1, 0, 2};
        CHECK(cmds[2].data == wanted);
    }

    // Fully clipped bitmap draws nothing.
    mark = b.spi.tx.size();
    CHECK(lcd.draw_bitmap(10, 10, 2, 2,
                          std::span<const uint16_t>(bmp.data(), bmp.size())) ==
          Status::Ok);
    CHECK(lcd.draw_bitmap(-10, 0, 2, 2,
                          std::span<const uint16_t>(bmp.data(), bmp.size())) ==
          Status::Ok);
    CHECK_EQ_INT(b.spi.tx.size(), mark);

    // Invalid bitmap arguments.
    CHECK(lcd.draw_bitmap(0, 0, 0, 1,
                          std::span<const uint16_t>(bmp.data(), bmp.size())) ==
          Status::InvalidArg);
    CHECK(lcd.draw_bitmap(0, 0, 1, 0,
                          std::span<const uint16_t>(bmp.data(), bmp.size())) ==
          Status::InvalidArg);
    CHECK(lcd.draw_bitmap(0, 0, 4, 2,
                          std::span<const uint16_t>(bmp.data(), bmp.size())) ==
          Status::InvalidArg);
    CHECK(lcd.draw_bitmap(0, 0, 1, 1, std::span<const uint16_t>{}) ==
          Status::InvalidArg);
    CHECK(lcd.draw_bitmap(0, 0, 1, 1,
                          std::span<const uint16_t>(bmp.data(), 0)) ==
          Status::InvalidArg);
    CHECK(lcd.draw_bitmap(0, 0, 3, 2,
                          std::span<const uint16_t>(bmp.data(), 5)) ==
          Status::InvalidArg);
    // Exactly enough pixels with extra trailing pixels is allowed.
    CHECK(lcd.draw_bitmap(4, 4, 3, 2,
                          std::span<const uint16_t>(bmp.data(), 6)) ==
          Status::Ok);

    // Errors during fill/bitmap propagate and release CS.
    b.spi.fail_next();
    CHECK(lcd.fill_rect(0, 0, 2, 2, 0x1111) == Status::IoError);
    CHECK(b.cs.level);
    // 2A cmd/data, 2B cmd/data, 2C cmd, then pixel data.
    b.spi.fail_on_call = static_cast<int>(b.spi.calls) + 6;
    CHECK(lcd.fill_rect(0, 0, 2, 2, 0x1111) == Status::IoError);
    CHECK(b.cs.level);
    b.spi.fail_on_call = static_cast<int>(b.spi.calls) + 6;
    CHECK(lcd.draw_bitmap(0, 0, 2, 2,
                          std::span<const uint16_t>(bmp.data(), 4)) ==
          Status::IoError);
    CHECK(b.cs.level);
    b.spi.fail_on_call = -1;
    CHECK(lcd.fill_rect(0, 0, 1, 1, 0x2222) == Status::Ok);
}

void test_text_and_chunking()
{
    // Text rendering on a 40x24 panel.
    Bus b;
    Config cfg = st7789_config(40, 24);
    Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());
    CHECK(lcd.begin() == Status::Ok);

    // Empty draw_text is a no-op.
    size_t mark = b.spi.tx.size();
    CHECK(lcd.draw_text(0, 0, "", 0xF800) == Status::Ok);
    CHECK_EQ_INT(b.spi.tx.size(), mark);

    // "!\nA": two glyphs; newline resets x and advances y.
    mark = b.spi.tx.size();
    CHECK(lcd.draw_text(2, 3, "!\nA", 0xF800) == Status::Ok);
    std::vector<WireCmd> cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 6);
    if (cmds.size() == 6) {
        // Glyph '!'
        CHECK_EQ_INT(cmds[0].cmd, 0x2A);
        CHECK((cmds[0].data == std::vector<uint8_t>{0, 2, 0, 9}));
        CHECK_EQ_INT(cmds[1].cmd, 0x2B);
        CHECK((cmds[1].data == std::vector<uint8_t>{0, 3, 0, 10}));
        CHECK_EQ_INT(cmds[2].cmd, 0x2C);
        CHECK(cmds[2].data == glyph_pixel_bytes('!', 0xF800, 8, 8));
        // Glyph 'A' at x=2, y=11
        CHECK((cmds[3].data == std::vector<uint8_t>{0, 2, 0, 9}));
        CHECK((cmds[4].data == std::vector<uint8_t>{0, 11, 0, 18}));
        CHECK(cmds[5].data == glyph_pixel_bytes('A', 0xF800, 8, 8));
    }

    // Unknown/control characters render as spaces (all background).
    mark = b.spi.tx.size();
    const std::string odd = "\x01\x7f";
    CHECK(lcd.draw_text(0, 0, odd, 0x07E0) == Status::Ok);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 6);
    if (cmds.size() == 6) {
        for (int row = 0; row < 8; ++row) {
            for (int col = 0; col < 8; ++col) {
                const size_t idx = static_cast<size_t>(row * 8 + col) * 2u;
                CHECK_EQ_INT(cmds[2].data[idx], 0);
                CHECK_EQ_INT(cmds[2].data[idx + 1], 0);
                CHECK_EQ_INT(cmds[5].data[idx], 0);
                CHECK_EQ_INT(cmds[5].data[idx + 1], 0);
            }
        }
    }

    // Clipping: at (36,20) only 4 columns and 4 rows visible.
    mark = b.spi.tx.size();
    CHECK(lcd.draw_text(36, 20, "!!", 0x001F) == Status::Ok);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 3);
    if (cmds.size() == 3) {
        CHECK((cmds[0].data == std::vector<uint8_t>{0, 36, 0, 39}));
        CHECK((cmds[1].data == std::vector<uint8_t>{0, 20, 0, 23}));
        CHECK(cmds[2].data == glyph_pixel_bytes('!', 0x001F, 4, 4));
    }

    // Fully clipped text emits nothing.
    mark = b.spi.tx.size();
    CHECK(lcd.draw_text(40, 0, "A", 0xFFFF) == Status::Ok);
    CHECK(lcd.draw_text(0, 24, "A", 0xFFFF) == Status::Ok);
    CHECK(lcd.draw_text(-8, 0, "A", 0xFFFF) == Status::Ok);
    CHECK(lcd.draw_text(0, -8, "A", 0xFFFF) == Status::Ok);
    CHECK_EQ_INT(b.spi.tx.size(), mark);

    // Error during draw_text propagates.
    b.spi.fail_next();
    CHECK(lcd.draw_text(0, 0, "A", 0xFFFF) == Status::IoError);
    CHECK(b.cs.level);
    b.spi.fail_on_call = -1;

    // ---- Chunking ---------------------------------------------------------
    const size_t chunk =
        COGITOR_DISPLAY_CHUNK_PIXELS > 0 ? COGITOR_DISPLAY_CHUNK_PIXELS : 1;

    // fill chunk count on a small panel.
    Bus c1;
    const int fw = 10;
    const int fh = 10;
    Config fcfg = st7789_config(fw, fh);
    Lcd flcd(c1.spi, &c1.dc, &c1.cs, &c1.rst, &c1.blk, fcfg, c1.options());
    CHECK(flcd.begin() == Status::Ok);
    mark = c1.spi.tx.size();
    CHECK(flcd.fill(0x5A5A) == Status::Ok);
    const std::vector<WireCmd> fcmds = parse_commands(c1.spi.tx, mark);
    CHECK_EQ_INT(fcmds.size(), 3);
    if (fcmds.size() == 3) {
        CHECK(fcmds[2].data == fill_bytes(0x5A5A, fw * fh));
    }
    // Verify each transfer after RAMWR respects the chunk byte budget.
    size_t pixel_transfers = 0;
    bool seen_ramwr = false;
    for (size_t i = mark; i < c1.spi.tx.size(); ++i) {
        const CapSpi::Tx& t = c1.spi.tx[i];
        if (!t.dc && t.data.size() == 1 && t.data[0] == 0x2C) {
            seen_ramwr = true;
            continue;
        }
        if (seen_ramwr && t.dc) {
            ++pixel_transfers;
            CHECK(t.data.size() <= chunk * 2u);
            CHECK(t.data.size() > 0);
        }
    }
    CHECK(seen_ramwr);
    CHECK_EQ_INT(pixel_transfers, (fw * fh + chunk - 1) / chunk);

    // draw_bitmap chunks per row: width chunk+3, height 2.
    const int bw = static_cast<int>(chunk + 3);
    const int bh = 2;
    Bus c2;
    Config bcfg = st7789_config(bw + 2, bh);
    Lcd blcd(c2.spi, &c2.dc, &c2.cs, &c2.rst, &c2.blk, bcfg, c2.options());
    CHECK(blcd.begin() == Status::Ok);
    std::vector<uint16_t> pixels(static_cast<size_t>(bw) * bh);
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = static_cast<uint16_t>((i * 37u + 5u) & 0xFFFFu);
    }
    mark = c2.spi.tx.size();
    CHECK(blcd.draw_bitmap(1, 0, bw, bh,
                           std::span<const uint16_t>(pixels.data(), pixels.size())) ==
          Status::Ok);
    const std::vector<WireCmd> bcmds = parse_commands(c2.spi.tx, mark);
    CHECK_EQ_INT(bcmds.size(), 3);
    if (bcmds.size() == 3) {
        std::vector<uint8_t> wanted;
        for (uint16_t px : pixels) {
            wanted.push_back(static_cast<uint8_t>((px >> 8) & 0xFF));
            wanted.push_back(static_cast<uint8_t>(px & 0xFF));
        }
        CHECK(bcmds[2].data == wanted);
    }
    // Pixel transfers for each row are chunked: ceil(bw/chunk) per row.
    const size_t per_row_transfers = (static_cast<size_t>(bw) + chunk - 1) / chunk;
    pixel_transfers = 0;
    seen_ramwr = false;
    for (size_t i = mark; i < c2.spi.tx.size(); ++i) {
        const CapSpi::Tx& t = c2.spi.tx[i];
        if (!t.dc && t.data.size() == 1 && t.data[0] == 0x2C) {
            seen_ramwr = true;
            continue;
        }
        if (seen_ramwr && t.dc) {
            ++pixel_transfers;
            CHECK(t.data.size() <= chunk * 2u);
            CHECK(t.data.size() > 0);
        }
    }
    CHECK_EQ_INT(pixel_transfers, per_row_transfers * bh);

    // A failure during chunked fill stops and still releases CS.
    c1.spi.fail_on_call = static_cast<int>(c1.spi.calls) + 4;
    CHECK(flcd.fill_rect(0, 0, fw, fh, 0x1111) == Status::IoError);
    CHECK(c1.cs.level);
    c1.spi.fail_on_call = -1;
}

void test_controls_and_closed_state()
{
    Bus b;
    Config cfg = st7789_config(4, 4);
    Lcd lcd(b.spi, &b.dc, &b.cs, &b.rst, &b.blk, cfg, b.options());

    // Before begin only backlight is available.
    CHECK(lcd.set_display(false) == Status::Closed);
    CHECK(lcd.set_invert(false) == Status::Closed);
    CHECK(lcd.fill(0) == Status::Closed);
    CHECK(lcd.fill_rect(0, 0, 1, 1, 0) == Status::Closed);
    CHECK(lcd.draw_bitmap(0, 0, 1, 1, std::span<const uint16_t>{}) ==
          Status::Closed);
    CHECK(lcd.draw_pixel(0, 0, 0) == Status::Closed);
    CHECK(lcd.draw_text(0, 0, "A", 0) == Status::Closed);
    CHECK(lcd.set_backlight(true) == Status::Ok);
    CHECK(b.blk.level);
    CHECK(lcd.set_backlight(false) == Status::Ok);
    CHECK(!b.blk.level);
    CHECK_EQ_INT(b.spi.tx.size(), 0);

    CHECK(lcd.begin() == Status::Ok);
    CHECK(b.blk.level);

    size_t mark = b.spi.tx.size();
    CHECK(lcd.set_backlight(false) == Status::Ok);
    CHECK(!b.blk.level);
    CHECK_EQ_INT(b.spi.tx.size(), mark);

    CHECK(lcd.set_display(false) == Status::Ok);
    std::vector<WireCmd> cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 1);
    if (cmds.size() == 1) {
        CHECK_EQ_INT(cmds[0].cmd, 0x28);
    }
    mark = b.spi.tx.size();
    CHECK(lcd.set_display(true) == Status::Ok);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 1);
    if (cmds.size() == 1) {
        CHECK_EQ_INT(cmds[0].cmd, 0x29);
    }

    mark = b.spi.tx.size();
    CHECK(lcd.config().invert);
    CHECK(lcd.set_invert(false) == Status::Ok);
    CHECK(!lcd.config().invert);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 1);
    if (cmds.size() == 1) {
        CHECK_EQ_INT(cmds[0].cmd, 0x20);
    }
    mark = b.spi.tx.size();
    CHECK(lcd.set_invert(true) == Status::Ok);
    CHECK(lcd.config().invert);
    cmds = parse_commands(b.spi.tx, mark);
    CHECK_EQ_INT(cmds.size(), 1);
    if (cmds.size() == 1) {
        CHECK_EQ_INT(cmds[0].cmd, 0x21);
    }

    // Failed commands propagate and do not update invert state.
    b.spi.fail_next();
    CHECK(lcd.set_invert(false) == Status::IoError);
    CHECK(lcd.config().invert);
    CHECK(b.cs.level);
    b.spi.fail_next();
    CHECK(lcd.set_display(false) == Status::IoError);
    CHECK(b.cs.level);
    b.spi.fail_on_call = -1;

    // No backlight pin: calls are harmless no-ops.
    Bus nb;
    Config ncfg = st7789_config(1, 1);
    Lcd nlcd(nb.spi, &nb.dc, nullptr, nullptr, nullptr, ncfg, nb.options());
    CHECK(nlcd.set_backlight(true) == Status::Ok);
    CHECK(nlcd.set_backlight(false) == Status::Ok);
    CHECK(nlcd.begin() == Status::Ok);
    CHECK(nlcd.set_backlight(false) == Status::Ok);
    CHECK(nlcd.set_display(false) == Status::Ok);
    CHECK(nlcd.set_invert(false) == Status::Ok);
}

void test_esp32_board_defaults()
{
    const auto pins = cogitor::display::esp32::default_pins();
    CHECK_EQ_INT(pins.host, COGITOR_DISPLAY_SPI_HOST);
    CHECK_EQ_INT(pins.sck, COGITOR_DISPLAY_PIN_SCK);
    CHECK_EQ_INT(pins.mosi, COGITOR_DISPLAY_PIN_MOSI);
    CHECK_EQ_INT(pins.miso, -1);
    CHECK_EQ_INT(pins.dc, COGITOR_DISPLAY_PIN_DC);
    CHECK_EQ_INT(pins.cs, COGITOR_DISPLAY_PIN_CS);
    CHECK_EQ_INT(pins.rst, COGITOR_DISPLAY_PIN_RST);
    CHECK_EQ_INT(pins.blk, COGITOR_DISPLAY_PIN_BLK);

    const Config cfg = cogitor::display::esp32::default_config();
    CHECK_EQ_INT(cfg.width, COGITOR_DISPLAY_WIDTH);
    CHECK_EQ_INT(cfg.height, COGITOR_DISPLAY_HEIGHT);
    CHECK_EQ_INT(cfg.x_offset, COGITOR_DISPLAY_X_OFFSET);
    CHECK_EQ_INT(cfg.y_offset, COGITOR_DISPLAY_Y_OFFSET);
    CHECK_EQ_INT(static_cast<int>(cfg.controller), COGITOR_DISPLAY_CONTROLLER ? 1 : 0);
    CHECK_EQ_INT(cfg.invert ? 1 : 0, COGITOR_DISPLAY_INVERT ? 1 : 0);
    CHECK_EQ_INT(cfg.bgr ? 1 : 0, COGITOR_DISPLAY_BGR ? 1 : 0);
    CHECK(!cfg.swap_xy);
    CHECK(!cfg.mirror_x);
    CHECK(!cfg.mirror_y);

    const Lcd::Options opts{};
    CHECK_EQ_INT(opts.spi_hz, static_cast<uint32_t>(COGITOR_DISPLAY_SPI_MHZ) * 1000000u);
    CHECK_EQ_INT(static_cast<int>(opts.spi_mode), COGITOR_DISPLAY_SPI_MODE);
    CHECK(opts.delay == nullptr);
}

} // namespace

void display()
{
    test_types_and_font();
    test_begin_validation();
    test_st7789_sequence();
    test_gc9a01_sequence();
    test_begin_failures();
    test_drawing_and_clipping();
    test_text_and_chunking();
    test_controls_and_closed_state();
    test_esp32_board_defaults();
}

} // namespace tests
