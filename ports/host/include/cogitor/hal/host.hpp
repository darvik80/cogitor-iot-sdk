#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "cogitor/hal/block_device.hpp"
#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/encoder.hpp"
#include "cogitor/hal/gpio.hpp"
#include "cogitor/hal/i2c.hpp"
#include "cogitor/hal/led_strip.hpp"
#include "cogitor/hal/netlink.hpp"
#include "cogitor/hal/pwm.hpp"
#include "cogitor/hal/sdio.hpp"
#include "cogitor/hal/spi.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/hal/uart.hpp"

namespace cogitor::hal::host {

/// Shared steady_clock origin used by hal::now_ms() and Loop hooks.
uint32_t clock_now_ms() noexcept;

/// Test hooks for the portable external-RAM placement API (hal/mem.hpp).
/// fake_psram_enable() backs hal::MemPlace::Psram with a malloc'd MemArena
/// region; fake_psram_prefer() overrides the COGITOR_PREFER_PSRAM opt-in.
bool fake_psram_enable(size_t bytes) noexcept;
void fake_psram_disable() noexcept;
void fake_psram_prefer(bool prefer) noexcept;
void fake_psram_prefer_reset() noexcept;

class MemoryBlockDevice final : public BlockDevice {
public:
    explicit MemoryBlockDevice(uint32_t capacity = 64u * 1024u,
                               uint32_t erase_size = 4096u,
                               uint32_t read_size = 1u,
                               uint32_t program_size = 1u);

    BlockDeviceInfo info() const override;
    Status read(uint64_t address, std::span<uint8_t> dst) override;
    Status program(uint64_t address, std::span<const uint8_t> src) override;
    Status erase(uint64_t address, uint64_t size) override;
    Status sync() override;

    void fill(uint8_t value = 0xFFu);
    void set_error(Status err) noexcept { error_ = err; }
    void clear_counters() noexcept;
    uint32_t read_calls() const noexcept { return read_calls_; }
    uint32_t program_calls() const noexcept { return program_calls_; }
    uint32_t erase_calls() const noexcept { return erase_calls_; }
    uint32_t sync_calls() const noexcept { return sync_calls_; }
    const std::vector<uint8_t>& data() const noexcept { return data_; }

private:
    std::vector<uint8_t> data_;
    BlockDeviceInfo info_{};
    Status error_ = Status::Ok;
    uint32_t read_calls_ = 0;
    uint32_t program_calls_ = 0;
    uint32_t erase_calls_ = 0;
    uint32_t sync_calls_ = 0;
};

class MemoryStorage final : public Storage {
public:
    Result<size_t> get(std::string_view key, std::span<uint8_t> dst) override;
    Status set(std::string_view key, std::span<const uint8_t> value) override;
    Status erase(std::string_view key) override;
    Status commit() override;

private:
    std::unordered_map<std::string, std::vector<uint8_t>> entries_;
};

class TcpStream final : public Stream {
public:
    TcpStream() noexcept = default;
    ~TcpStream() override;
    TcpStream(const TcpStream&) = delete;
    TcpStream& operator=(const TcpStream&) = delete;

    Status open(std::string_view host, uint16_t port, uint32_t timeout_ms) override;
    void close() noexcept override;
    bool is_open() const noexcept override;
    Result<size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) override;
    bool write(std::span<const uint8_t> head,
               std::span<const uint8_t> tail = {}) override;
    OpenFailure open_failure() const noexcept override { return failure_; }

private:
    std::intptr_t fd_ = -1;
    OpenFailure failure_ = OpenFailure::Unknown;
};

/// Connected UDP datagram endpoint (CoAP transport). recv timeout uses select.
class UdpDatagram final : public Datagram {
public:
    UdpDatagram() noexcept = default;
    ~UdpDatagram() override;
    UdpDatagram(const UdpDatagram&) = delete;
    UdpDatagram& operator=(const UdpDatagram&) = delete;

    Status open(std::string_view host, uint16_t port, uint32_t timeout_ms) override;
    void close() noexcept override;
    bool is_open() const noexcept override;
    bool send(std::span<const uint8_t> payload) override;
    Result<size_t> recv(std::span<uint8_t> dst, uint32_t timeout_ms) override;

private:
    std::intptr_t fd_ = -1;
};

class FakeNetLink final : public NetLink {
public:
    Status start() override;
    void stop() noexcept override;
    bool link_up() const noexcept override;

    void set_start_status(Status status) noexcept { start_status_ = status; }
    /// Number of link_up() polls that still report a down link (0 = up at once).
    void set_up_after_polls(uint32_t polls) noexcept { up_after_ = polls; }

    uint32_t start_calls() const noexcept { return start_calls_; }
    uint32_t stop_calls() const noexcept { return stop_calls_; }
    uint32_t polls() const noexcept { return polls_; }

private:
    Status start_status_ = Status::Ok;
    uint32_t up_after_ = 0;
    uint32_t start_calls_ = 0;
    uint32_t stop_calls_ = 0;
    mutable uint32_t polls_ = 0;
};

class FakeGpio final : public Gpio {
public:
    void write(bool high) noexcept override { level_ = high; }
    bool read() const noexcept override { return level_; }

private:
    bool level_ = false;
};

class FakeUart final : public Uart {
public:
    Status begin(uint32_t baud) override;
    bool write(std::span<const uint8_t> data) override;
    Result<size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) override;
    uint32_t baud() const noexcept { return baud_; }

private:
    uint32_t baud_ = 0;
    std::vector<uint8_t> rx_;
};

class FakeSpi final : public Spi {
public:
    Status begin(const SpiConfig& cfg) override;
    Status transfer(std::span<const uint8_t> tx, std::span<uint8_t> rx) override;

    void set_loopback(bool enabled) noexcept { loopback_ = enabled; }
    void set_read_fill(uint8_t value) noexcept { read_fill_ = value; }
    void queue_rx(std::span<const uint8_t> data);
    void reset();

    bool begun() const noexcept { return begun_; }
    const SpiConfig& config() const noexcept { return cfg_; }
    uint32_t begin_count() const noexcept { return begin_count_; }
    const std::vector<uint8_t>& tx_log() const noexcept { return tx_log_; }
    const std::vector<uint8_t>& rx_consumed() const noexcept { return rx_consumed_; }

private:
    SpiConfig cfg_{};
    bool begun_ = false;
    uint32_t begin_count_ = 0;
    bool loopback_ = false;
    uint8_t read_fill_ = 0xFF;
    std::vector<uint8_t> rx_queue_;
    size_t rx_pos_ = 0;
    std::vector<uint8_t> tx_log_;
    std::vector<uint8_t> rx_consumed_;
};

class FakeI2c final : public I2c {
public:
    Status begin(const I2cConfig& cfg) override;
    Status write(uint8_t address, std::span<const uint8_t> data) override;
    Status read(uint8_t address, std::span<uint8_t> dst) override;
    Status write_read(uint8_t address, std::span<const uint8_t> tx,
                      std::span<uint8_t> rx) override;

    void set_present(uint8_t address, bool present);
    void queue_rx(std::span<const uint8_t> data);
    void set_read_fill(uint8_t value) noexcept { read_fill_ = value; }
    void set_error(Status err) noexcept { error_ = err; }
    void reset();

    bool begun() const noexcept { return begun_; }
    const I2cConfig& config() const noexcept { return cfg_; }
    uint32_t begin_count() const noexcept { return begin_count_; }
    uint8_t last_address() const noexcept { return last_address_; }
    const std::vector<std::vector<uint8_t>>& writes() const noexcept { return writes_; }
    const std::vector<uint8_t>& rx_consumed() const noexcept { return rx_consumed_; }

private:
    Status check_ready(uint8_t address) const noexcept;
    bool present(uint8_t address) const noexcept;

    I2cConfig cfg_{};
    bool begun_ = false;
    uint32_t begin_count_ = 0;
    Status error_ = Status::Ok;
    uint8_t read_fill_ = 0xFF;
    uint8_t last_address_ = 0;
    std::vector<uint8_t> absent_;
    std::vector<uint8_t> rx_queue_;
    size_t rx_pos_ = 0;
    std::vector<std::vector<uint8_t>> writes_;
    std::vector<uint8_t> rx_consumed_;
};

class FakePwm final : public Pwm {
public:
    Status begin(const PwmConfig& cfg) override;
    Status set_frequency(uint32_t frequency_hz) override;
    Status set_duty(uint16_t duty_bp) override;
    Status set_enabled(bool enabled) override;

    void set_error(Status err) noexcept { error_ = err; }
    void reset();

    bool begun() const noexcept { return begun_; }
    const PwmConfig& config() const noexcept { return cfg_; }
    uint32_t frequency_hz() const noexcept { return frequency_hz_; }
    uint16_t duty_bp() const noexcept { return duty_bp_; }
    bool output_enabled() const noexcept { return enabled_; }
    uint32_t begin_count() const noexcept { return begin_count_; }
    uint32_t frequency_writes() const noexcept { return frequency_writes_; }
    uint32_t duty_writes() const noexcept { return duty_writes_; }
    uint32_t enable_writes() const noexcept { return enable_writes_; }

private:
    PwmConfig cfg_{};
    bool begun_ = false;
    uint32_t frequency_hz_ = 0;
    uint16_t duty_bp_ = 0;
    bool enabled_ = false;
    Status error_ = Status::Ok;
    uint32_t begin_count_ = 0;
    uint32_t frequency_writes_ = 0;
    uint32_t duty_writes_ = 0;
    uint32_t enable_writes_ = 0;
};

class FakeEncoder final : public Encoder {
public:
    Status begin(const EncoderConfig& cfg) override;
    Result<int32_t> position() override;
    Status reset() override;

    void set_counts(int32_t counts) noexcept { counts_ = counts; }
    void add_counts(int32_t delta) noexcept;
    void set_error(Status err) noexcept { error_ = err; }

    bool begun() const noexcept { return begun_; }
    const EncoderConfig& config() const noexcept { return cfg_; }
    int32_t raw_counts() const noexcept { return counts_; }
    uint32_t begin_count() const noexcept { return begin_count_; }
    uint32_t reset_count() const noexcept { return reset_count_; }

private:
    EncoderConfig cfg_{};
    bool begun_ = false;
    int32_t counts_ = 0;
    Status error_ = Status::Ok;
    uint32_t begin_count_ = 0;
    uint32_t reset_count_ = 0;
};

class FakeLedStrip final : public LedStrip {
public:
    Status attach(int gpio, uint16_t count) override;
    void detach(int gpio) noexcept override;
    void detach_all() noexcept override;
    bool attached(int gpio) const noexcept override;
    Status show(int gpio, std::span<const LedPixel> pixels) override;

    void set_error(Status err) noexcept { show_error_ = err; }
    void set_attach_error(Status err) noexcept { attach_error_ = err; }
    void reset();

    uint32_t attach_calls() const noexcept { return attach_calls_; }
    uint32_t detach_calls() const noexcept { return detach_calls_; }
    uint32_t show_calls() const noexcept { return show_calls_; }
    uint32_t shows_for(int gpio) const noexcept;
    const std::vector<LedPixel>* frame(int gpio) const noexcept;

private:
    struct Entry {
        int gpio = -1;
        uint16_t count = 0;
        std::vector<LedPixel> frame;
        uint32_t shows = 0;
    };
    Entry* find(int gpio) noexcept;
    const Entry* find(int gpio) const noexcept;

    std::vector<Entry> entries_;
    Status show_error_ = Status::Ok;
    Status attach_error_ = Status::Ok;
    uint32_t attach_calls_ = 0;
    uint32_t detach_calls_ = 0;
    uint32_t show_calls_ = 0;
};

struct FakeSdioCall {
    uint8_t index = 0;
    uint32_t arg = 0;
    SdioResponseType response = SdioResponseType::None;
    SdioDataDirection data = SdioDataDirection::None;
    uint32_t block_size = 0;
    uint32_t timeout_ms = 0;
    size_t data_len = 0;
};

class FakeSdio final : public Sdio {
public:
    Status begin(const SdioConfig& cfg) override;
    Status send_command(const SdioCommand& cmd, SdioResponse& resp) override;

    void set_next_error(Status err) noexcept { next_error_ = err; }
    void set_busy(bool busy) noexcept { busy_ = busy; }
    void push_response(const SdioResponse& resp);
    void reset();

    bool begun() const noexcept { return begun_; }
    const SdioConfig& config() const noexcept { return cfg_; }
    uint32_t begin_count() const noexcept { return begin_count_; }
    const std::vector<FakeSdioCall>& calls() const noexcept { return calls_; }
    const std::vector<uint8_t>& write_log() const noexcept { return write_log_; }

private:
    SdioConfig cfg_{};
    bool begun_ = false;
    uint32_t begin_count_ = 0;
    bool busy_ = false;
    Status next_error_ = Status::Ok;
    std::vector<SdioResponse> responses_;
    size_t response_pos_ = 0;
    std::vector<FakeSdioCall> calls_;
    std::vector<uint8_t> write_log_;
};

} // namespace cogitor::hal::host
