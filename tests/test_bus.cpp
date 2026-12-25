#include "harness.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "cogitor/hal/host.hpp"
#include "cogitor/hal/i2c.hpp"
#include "cogitor/hal/sdio.hpp"
#include "cogitor/hal/spi.hpp"

namespace tests {
namespace {

using cogitor::Status;
using namespace cogitor::hal;
using namespace cogitor::hal::host;

void test_spi_fake()
{
    FakeSpi spi;
    const uint8_t tx[] = {1, 2, 3};
    uint8_t rx[3] = {};

    CHECK(spi.transfer(tx, rx) == Status::Closed);
    CHECK(spi.write(tx) == Status::Closed);
    CHECK(spi.read(rx) == Status::Closed);

    SpiConfig bad{};
    bad.clock_hz = 0;
    CHECK(spi.begin(bad) == Status::InvalidArg);
    CHECK(!spi.begun());
    CHECK_EQ_INT(spi.begin_count(), 1);

    bad.clock_hz = 1000000;
    bad.mode = static_cast<SpiMode>(4);
    CHECK(spi.begin(bad) == Status::InvalidArg);
    CHECK(!spi.begun());

    SpiConfig cfg{};
    cfg.clock_hz = 2000000;
    cfg.mode = SpiMode::Mode3;
    cfg.lsb_first = true;
    CHECK(spi.begin(cfg) == Status::Ok);
    CHECK(spi.begun());
    CHECK_EQ_INT(spi.begin_count(), 3);
    CHECK_EQ_INT(spi.config().clock_hz, 2000000);
    CHECK(spi.config().mode == SpiMode::Mode3);
    CHECK(spi.config().lsb_first);

    CHECK(spi.transfer({}, {}) == Status::Ok);
    CHECK(spi.tx_log().empty());
    CHECK(spi.rx_consumed().empty());

    CHECK(spi.write(tx) == Status::Ok);
    CHECK_EQ_INT(spi.tx_log().size(), 3);
    CHECK(spi.tx_log()[0] == 1 && spi.tx_log()[1] == 2 && spi.tx_log()[2] == 3);
    CHECK(spi.rx_consumed().empty());

    uint8_t two[2] = {};
    CHECK(spi.read(two) == Status::Ok);
    CHECK(two[0] == 0xFF && two[1] == 0xFF);
    CHECK_EQ_INT(spi.rx_consumed().size(), 2);

    spi.set_read_fill(0x00);
    const uint8_t queued[] = {0xAA, 0xBB, 0xCC};
    spi.queue_rx(queued);
    CHECK(spi.read(two) == Status::Ok);
    CHECK(two[0] == 0xAA && two[1] == 0xBB);
    CHECK(spi.read(two) == Status::Ok);
    CHECK(two[0] == 0xCC && two[1] == 0x00);

    uint8_t three[3] = {};
    const uint8_t mismatch_tx[] = {1, 2};
    CHECK(spi.transfer(mismatch_tx, three) == Status::InvalidArg);
    CHECK_EQ_INT(spi.tx_log().size(), 3);

    spi.reset();
    CHECK(!spi.begun());
    CHECK(spi.tx_log().empty());
    CHECK(spi.rx_consumed().empty());
    CHECK(spi.begin(cfg) == Status::Ok);

    spi.set_loopback(true);
    const uint8_t loop_tx[] = {4, 5, 6};
    uint8_t loop_rx[3] = {};
    CHECK(spi.transfer(loop_tx, loop_rx) == Status::Ok);
    CHECK(loop_rx[0] == 4 && loop_rx[1] == 5 && loop_rx[2] == 6);
    CHECK(spi.read(two) == Status::Ok);
    CHECK(two[0] == 0xFF && two[1] == 0xFF);

    spi.set_loopback(false);
    const uint8_t single_tx[] = {9};
    uint8_t single_rx[1] = {};
    CHECK(spi.transfer(single_tx, single_rx) == Status::Ok);
    CHECK(single_rx[0] == 0xFF);
}

void test_i2c_fake()
{
    FakeI2c i2c;
    const uint8_t data[] = {1, 2, 3};
    uint8_t buf[2] = {};

    CHECK(i2c.write(0x50, data) == Status::Closed);
    CHECK(i2c.read(0x50, buf) == Status::Closed);
    CHECK(i2c.write_read(0x50, data, buf) == Status::Closed);
    CHECK(i2c.probe(0x50) == Status::Closed);

    I2cConfig bad{};
    bad.clock_hz = 0;
    CHECK(i2c.begin(bad) == Status::InvalidArg);
    CHECK(!i2c.begun());
    CHECK_EQ_INT(i2c.begin_count(), 1);

    I2cConfig cfg{};
    cfg.clock_hz = 400000;
    CHECK(i2c.begin(cfg) == Status::Ok);
    CHECK(i2c.begun());
    CHECK_EQ_INT(i2c.config().clock_hz, 400000);

    CHECK(i2c.write(0x80, data) == Status::InvalidArg);
    CHECK(i2c.read(0x80, buf) == Status::InvalidArg);
    CHECK(i2c.write_read(0x80, data, buf) == Status::InvalidArg);
    CHECK(i2c.write_read(0x50, data, buf) == Status::Ok);
    CHECK(i2c.write(0x80, {}) == Status::InvalidArg);

    uint8_t expected_queue[] = {0x42, 0x43};
    i2c.queue_rx(expected_queue);
    CHECK(i2c.write_read(0x50, data, buf) == Status::Ok);
    CHECK(buf[0] == 0x42 && buf[1] == 0x43);
    CHECK(i2c.last_address() == 0x50);
    CHECK_EQ_INT(i2c.writes().size(), 2);
    CHECK_EQ_INT(i2c.writes()[0].size(), 3);
    CHECK_EQ_INT(i2c.writes()[1].size(), 3);
    CHECK(i2c.writes()[1][0] == 1 && i2c.writes()[1][1] == 2 && i2c.writes()[1][2] == 3);

    CHECK(i2c.read(0x50, buf) == Status::Ok);
    CHECK(buf[0] == 0xFF && buf[1] == 0xFF);
    i2c.set_read_fill(0x11);
    uint8_t one[1] = {};
    CHECK(i2c.read(0x50, one) == Status::Ok);
    CHECK(one[0] == 0x11);
    CHECK(i2c.read(0x50, {}) == Status::Ok);

    i2c.set_present(0x51, false);
    CHECK(i2c.probe(0x51) == Status::NotFound);
    CHECK(i2c.write(0x51, data) == Status::NotFound);
    CHECK(i2c.read(0x51, buf) == Status::NotFound);
    CHECK(i2c.write_read(0x51, data, buf) == Status::NotFound);
    CHECK(i2c.write_read(0x51, {}, {}) == Status::NotFound);
    i2c.set_present(0x51, true);
    CHECK(i2c.probe(0x51) == Status::Ok);
    i2c.set_present(0x51, false);
    i2c.set_present(0x51, false);
    i2c.set_present(0x51, true);
    CHECK(i2c.probe(0x51) == Status::Ok);

    uint8_t queued_one[] = {0x77};
    i2c.queue_rx(queued_one);
    CHECK(i2c.write_read(0x50, {}, buf[0] ? std::span<uint8_t>(buf, 1) : std::span<uint8_t>(buf, 1)) == Status::Ok);
    CHECK(buf[0] == 0x77);

    const size_t writes_before = i2c.writes().size();
    const uint8_t rx_empty_tx[] = {0x10};
    CHECK(i2c.write_read(0x50, rx_empty_tx, {}) == Status::Ok);
    CHECK_EQ_INT(i2c.writes().size(), writes_before + 1);
    CHECK(i2c.writes().back()[0] == 0x10);

    i2c.set_error(Status::IoError);
    CHECK(i2c.write(0x50, data) == Status::IoError);
    CHECK(i2c.read(0x50, buf) == Status::IoError);
    CHECK(i2c.write_read(0x50, data, buf) == Status::IoError);
    i2c.set_error(Status::Ok);
    CHECK(i2c.write(0x50, data) == Status::Ok);

    i2c.reset();
    CHECK(!i2c.begun());
    CHECK(i2c.write(0x50, data) == Status::Closed);
}

void test_sdio_fake()
{
    FakeSdio sdio;
    SdioResponse resp{};

    SdioCommand simple{};
    simple.index = 0;
    simple.timeout_ms = 100;
    simple.block_size = 1;
    CHECK(sdio.send_command(simple, resp) == Status::Closed);

    SdioConfig bad{};
    bad.clock_hz = 0;
    CHECK(sdio.begin(bad) == Status::InvalidArg);
    bad.clock_hz = 400000;
    bad.bus_width = 3;
    CHECK(sdio.begin(bad) == Status::InvalidArg);
    CHECK(!sdio.begun());

    SdioConfig cfg{};
    cfg.clock_hz = 20000000;
    cfg.bus_width = 4;
    CHECK(sdio.begin(cfg) == Status::Ok);
    CHECK_EQ_INT(sdio.begin_count(), 3);
    CHECK_EQ_INT(sdio.config().bus_width, 4);

    SdioCommand bad_index = simple;
    bad_index.index = 64;
    CHECK(sdio.send_command(bad_index, resp) == Status::InvalidArg);
    SdioCommand bad_block = simple;
    bad_block.block_size = 0;
    CHECK(sdio.send_command(bad_block, resp) == Status::InvalidArg);
    SdioCommand bad_timeout = simple;
    bad_timeout.timeout_ms = 0;
    CHECK(sdio.send_command(bad_timeout, resp) == Status::InvalidArg);

    uint8_t read_buf[8] = {};
    uint8_t write_buf[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    SdioCommand bad_none = simple;
    bad_none.data = SdioDataDirection::None;
    bad_none.read_buf = read_buf;
    CHECK(sdio.send_command(bad_none, resp) == Status::InvalidArg);
    bad_none.read_buf = {};
    bad_none.write_buf = write_buf;
    CHECK(sdio.send_command(bad_none, resp) == Status::InvalidArg);

    SdioCommand bad_read = simple;
    bad_read.data = SdioDataDirection::Read;
    CHECK(sdio.send_command(bad_read, resp) == Status::InvalidArg);
    bad_read.read_buf = read_buf;
    bad_read.write_buf = write_buf;
    CHECK(sdio.send_command(bad_read, resp) == Status::InvalidArg);
    bad_read.write_buf = {};
    bad_read.block_size = 512;
    CHECK(sdio.send_command(bad_read, resp) == Status::InvalidArg);

    SdioCommand bad_write = simple;
    bad_write.data = SdioDataDirection::Write;
    CHECK(sdio.send_command(bad_write, resp) == Status::InvalidArg);
    bad_write.write_buf = write_buf;
    bad_write.read_buf = read_buf;
    CHECK(sdio.send_command(bad_write, resp) == Status::InvalidArg);
    bad_write.read_buf = {};
    bad_write.block_size = 512;
    CHECK(sdio.send_command(bad_write, resp) == Status::InvalidArg);

    CHECK_EQ_INT(sdio.calls().size(), 0);

    SdioCommand cmd = simple;
    cmd.index = 5;
    cmd.arg = 0x12345678;
    cmd.response = SdioResponseType::R1;
    CHECK(sdio.send_command(cmd, resp) == Status::Ok);
    CHECK_EQ_INT(resp.length, 1);
    CHECK_EQ_INT(resp.words[0], 0);
    CHECK_EQ_INT(sdio.calls().size(), 1);
    CHECK_EQ_INT(sdio.calls()[0].index, 5);
    CHECK_EQ_INT(sdio.calls()[0].arg, 0x12345678);

    SdioResponse preset{};
    preset.words[0] = 0xAABBCCDD;
    preset.length = 1;
    sdio.push_response(preset);
    cmd.response = SdioResponseType::R3;
    CHECK(sdio.send_command(cmd, resp) == Status::Ok);
    CHECK_EQ_INT(resp.words[0], 0xAABBCCDD);
    CHECK_EQ_INT(resp.length, 1);

    cmd.response = SdioResponseType::R2;
    CHECK(sdio.send_command(cmd, resp) == Status::Ok);
    CHECK_EQ_INT(resp.length, 4);

    cmd.response = SdioResponseType::None;
    CHECK(sdio.send_command(cmd, resp) == Status::Ok);
    CHECK_EQ_INT(resp.length, 0);

    cmd.arg = 0x10;
    cmd.response = SdioResponseType::R1b;
    sdio.set_busy(true);
    const size_t calls_before_busy = sdio.calls().size();
    CHECK(sdio.send_command(cmd, resp) == Status::Timeout);
    CHECK_EQ_INT(sdio.calls().size(), calls_before_busy);
    sdio.set_busy(false);
    CHECK(sdio.send_command(cmd, resp) == Status::Ok);

    SdioCommand read_cmd = simple;
    read_cmd.index = 17;
    read_cmd.arg = 0x20;
    read_cmd.response = SdioResponseType::R1;
    read_cmd.data = SdioDataDirection::Read;
    read_cmd.read_buf = read_buf;
    read_cmd.block_size = 4;
    CHECK(sdio.send_command(read_cmd, resp) == Status::Ok);
    CHECK(read_buf[0] == 0x20 && read_buf[1] == 0x21 && read_buf[7] == 0x27);
    CHECK_EQ_INT(sdio.calls().back().data_len, 8);

    SdioCommand write_cmd = simple;
    write_cmd.index = 25;
    write_cmd.arg = 0x30;
    write_cmd.data = SdioDataDirection::Write;
    write_cmd.write_buf = write_buf;
    write_cmd.block_size = 4;
    CHECK(sdio.send_command(write_cmd, resp) == Status::Ok);
    CHECK_EQ_INT(sdio.write_log().size(), 8);
    CHECK(sdio.write_log()[0] == 1 && sdio.write_log()[7] == 8);

    sdio.set_next_error(Status::IoError);
    const size_t calls_before_err = sdio.calls().size();
    CHECK(sdio.send_command(simple, resp) == Status::IoError);
    CHECK_EQ_INT(sdio.calls().size(), calls_before_err);
    CHECK(sdio.send_command(simple, resp) == Status::Ok);

    sdio.reset();
    CHECK(!sdio.begun());
    CHECK(sdio.send_command(simple, resp) == Status::Closed);
}

void test_polymorphic_usage()
{
    FakeSpi spi_impl;
    Spi& spi = spi_impl;
    SpiConfig scfg{};
    CHECK(spi.begin(scfg) == Status::Ok);
    const uint8_t tx[] = {0x55};
    uint8_t rx[1] = {};
    spi_impl.set_loopback(true);
    CHECK(spi.transfer(tx, rx) == Status::Ok);
    CHECK(rx[0] == 0x55);

    FakeI2c i2c_impl;
    I2c& i2c = i2c_impl;
    I2cConfig icfg{};
    CHECK(i2c.begin(icfg) == Status::Ok);
    CHECK(i2c.probe(0x20) == Status::Ok);

    FakeSdio sdio_impl;
    Sdio& sdio = sdio_impl;
    SdioConfig dcfg{};
    CHECK(sdio.begin(dcfg) == Status::Ok);
    SdioCommand cmd{};
    cmd.timeout_ms = 10;
    cmd.block_size = 1;
    SdioResponse resp{};
    CHECK(sdio.send_command(cmd, resp) == Status::Ok);
}

} // namespace

void buses()
{
    test_spi_fake();
    test_i2c_fake();
    test_sdio_fake();
    test_polymorphic_usage();
}

} // namespace tests
