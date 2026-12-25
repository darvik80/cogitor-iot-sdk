#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/gpio.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/hal/uart.hpp"

namespace cogitor::hal::host {

/// Shared steady_clock origin used by hal::now_ms() and Loop hooks.
uint32_t clock_now_ms() noexcept;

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

private:
    std::intptr_t fd_ = -1;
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

} // namespace cogitor::hal::host
