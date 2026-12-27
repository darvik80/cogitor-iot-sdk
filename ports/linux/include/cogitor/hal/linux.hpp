#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/encoder.hpp"
#include "cogitor/hal/gpio.hpp"
#include "cogitor/hal/i2c.hpp"
#include "cogitor/hal/pwm.hpp"
#include "cogitor/hal/spi.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/hal/uart.hpp"

namespace cogitor::hal::linux {

/// Shared CLOCK_MONOTONIC origin used by hal::now_ms() and Loop hooks.
uint32_t clock_now_ms() noexcept;

/// POSIX TCP client stream (blocking after connect, timeouts via select/poll).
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
    int fd_ = -1;
    OpenFailure failure_ = OpenFailure::Unknown;
};

/// POSIX connected UDP datagram endpoint for CoAP.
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
    int fd_ = -1;
};

/// File-per-key storage under one directory. set() is atomic (tmp + fsync + rename),
/// erase() unlinks immediately, commit() fsyncs the directory.
class FileStorage final : public Storage {
public:
    static constexpr std::size_t kMaxDir = 200;
    static constexpr std::size_t kMaxKey = 64;

    explicit FileStorage(std::string_view dir) noexcept;

    Result<size_t> get(std::string_view key, std::span<uint8_t> dst) override;
    Status set(std::string_view key, std::span<const uint8_t> value) override;
    Status erase(std::string_view key) override;
    Status commit() override;

    bool initialized() const noexcept { return ok_; }

private:
    char dir_[kMaxDir + 1] = {};
    bool ok_ = false;
};

/// Linux GPIO character-device line (kernel uAPI v1; works on Debian/Ubuntu/RPi OS).
class GpioLine final : public Gpio {
public:
    GpioLine() noexcept = default;
    ~GpioLine() override;
    GpioLine(const GpioLine&) = delete;
    GpioLine& operator=(const GpioLine&) = delete;

    /// chip_path e.g. "/dev/gpiochip0", line is the offset inside the chip.
    Status begin(const char* chip_path, uint32_t line, bool output, bool initial = false) noexcept;
    void close() noexcept;
    bool is_open() const noexcept { return fd_ >= 0; }

    void write(bool high) noexcept override;
    bool read() const noexcept override;

private:
    int fd_ = -1;
    bool level_ = false;
};

/// PWM channel through Linux sysfs (/sys/class/pwm/pwmchipN). open() takes the
/// chip directory; begin() exports the channel if needed and leaves output off.
class PwmSysfs final : public Pwm {
public:
    static constexpr std::size_t kMaxPath = 200;

    explicit PwmSysfs(uint32_t channel = 0) noexcept : channel_(channel) {}
    ~PwmSysfs() override;
    PwmSysfs(const PwmSysfs&) = delete;
    PwmSysfs& operator=(const PwmSysfs&) = delete;

    Status open(const char* chip_path) noexcept;
    void close() noexcept;
    bool is_open() const noexcept { return opened_; }
    bool begun() const noexcept { return begun_; }
    bool enabled() const noexcept { return enabled_; }
    uint32_t frequency_hz() const noexcept { return frequency_hz_; }
    uint16_t duty_bp() const noexcept { return duty_bp_; }

    Status begin(const PwmConfig& cfg) override;
    Status set_frequency(uint32_t frequency_hz) override;
    Status set_duty(uint16_t duty_bp) override;
    Status set_enabled(bool enabled) override;

private:
    Status write_attr(const char* attr, std::string_view text) noexcept;
    Status write_attr_u64(const char* attr, uint64_t value) noexcept;
    Status write_chip_attr(const char* attr, std::string_view text) noexcept;
    Status ensure_exported() noexcept;
    Status apply_period_duty(uint64_t period_ns, uint16_t duty_bp,
                             bool enable) noexcept;

    char chip_[kMaxPath + 1] = {};
    uint32_t channel_ = 0;
    uint64_t period_ns_ = 0;
    uint32_t frequency_hz_ = 0;
    uint16_t duty_bp_ = 0;
    bool opened_ = false;
    bool begun_ = false;
    bool enabled_ = false;
    bool exported_ = false;
};

/// Software quadrature decoder sampling two GPIO inputs. Both pins must be
/// configured as inputs (pull-ups recommended) before begin().
class GpioEncoder final : public Encoder {
public:
    GpioEncoder(Gpio& a, Gpio& b) noexcept : a_(a), b_(b) {}
    ~GpioEncoder() override = default;
    GpioEncoder(const GpioEncoder&) = delete;
    GpioEncoder& operator=(const GpioEncoder&) = delete;

    Status begin(const EncoderConfig& cfg) override;
    Result<int32_t> position() override;
    Status reset() override;

    bool begun() const noexcept { return begun_; }

private:
    uint8_t sample() const noexcept;

    Gpio& a_;
    Gpio& b_;
    EncoderConfig cfg_{};
    uint8_t prev_state_ = 0;
    int64_t count_ = 0;
    bool begun_ = false;
};

/// Termios TTY in raw 8N1 mode. open() takes e.g. "/dev/serial0"; begin() applies baud.
class TtyUart final : public Uart {
public:
    TtyUart() noexcept = default;
    ~TtyUart() override;
    TtyUart(const TtyUart&) = delete;
    TtyUart& operator=(const TtyUart&) = delete;

    Status open(const char* device_path) noexcept;
    void close() noexcept;
    bool is_open() const noexcept { return fd_ >= 0; }

    Status begin(uint32_t baud) override;
    bool write(std::span<const uint8_t> data) override;
    Result<size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) override;

private:
    int fd_ = -1;
};

/// SPI master through Linux spidev. open() takes e.g. "/dev/spidev0.0";
/// begin() applies mode, bit order and clock. Chip-select is controlled by
/// the spidev device.
class SpiDev final : public Spi {
public:
    SpiDev() noexcept = default;
    ~SpiDev() override;
    SpiDev(const SpiDev&) = delete;
    SpiDev& operator=(const SpiDev&) = delete;

    Status open(const char* device_path) noexcept;
    void close() noexcept;
    bool is_open() const noexcept { return fd_ >= 0; }
    bool begun() const noexcept { return begun_; }

    Status begin(const SpiConfig& cfg) override;
    Status transfer(std::span<const uint8_t> tx, std::span<uint8_t> rx) override;

private:
    int fd_ = -1;
    SpiConfig cfg_{};
    bool begun_ = false;
};

/// I2C master through Linux i2c-dev. open() takes e.g. "/dev/i2c-1"; begin()
/// accepts the bus clock as advisory since i2c-dev exposes no clock ioctl.
class I2cDev final : public I2c {
public:
    I2cDev() noexcept = default;
    ~I2cDev() override;
    I2cDev(const I2cDev&) = delete;
    I2cDev& operator=(const I2cDev&) = delete;

    Status open(const char* device_path) noexcept;
    void close() noexcept;
    bool is_open() const noexcept { return fd_ >= 0; }
    bool begun() const noexcept { return begun_; }

    Status begin(const I2cConfig& cfg) override;
    Status write(uint8_t address, std::span<const uint8_t> data) override;
    Status read(uint8_t address, std::span<uint8_t> dst) override;
    Status write_read(uint8_t address, std::span<const uint8_t> tx,
                      std::span<uint8_t> rx) override;

private:
    int fd_ = -1;
    I2cConfig cfg_{};
    bool begun_ = false;
};

} // namespace cogitor::hal::linux
