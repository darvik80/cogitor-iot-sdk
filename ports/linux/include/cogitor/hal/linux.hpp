#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/gpio.hpp"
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

private:
    int fd_ = -1;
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

} // namespace cogitor::hal::linux
