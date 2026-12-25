#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/gpio.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/hal/system.hpp"
#include "cogitor/hal/tls.hpp"
#include "cogitor/hal/uart.hpp"

namespace cogitor::hal::esp32 {

uint32_t clock_now_ms() noexcept;

/// lwIP socket-backed TCP client stream.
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

/// lwIP socket-backed UDP datagram endpoint for CoAP.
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

/// esp-tls backed TLS stream (CA PEM verification or PSK when enabled in sdkconfig).
class TlsStream final : public cogitor::hal::TlsStream {
public:
    TlsStream() noexcept = default;
    ~TlsStream() override;
    TlsStream(const TlsStream&) = delete;
    TlsStream& operator=(const TlsStream&) = delete;

    Status configure(const TlsConfig& cfg) noexcept override;
    Status open(std::string_view host, uint16_t port, uint32_t timeout_ms) override;
    void close() noexcept override;
    bool is_open() const noexcept override;
    Result<size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) override;
    bool write(std::span<const uint8_t> head,
               std::span<const uint8_t> tail = {}) override;

private:
    TlsConfig cfg_{};
    void* tls_ = nullptr;
    bool configured_ = false;
};

/// NVS key-value storage. Arbitrary HAL keys are mapped to 15-char NVS keys.
class NvsStorage final : public Storage {
public:
    static constexpr std::size_t kMaxNamespace = 15;
    static constexpr std::size_t kMaxPartition = 15;

    explicit NvsStorage(std::string_view ns = "cogitor",
                        std::string_view partition = "") noexcept;
    ~NvsStorage() override;
    NvsStorage(const NvsStorage&) = delete;
    NvsStorage& operator=(const NvsStorage&) = delete;

    Status init() noexcept;
    bool initialized() const noexcept { return initialized_; }

    Result<size_t> get(std::string_view key, std::span<uint8_t> dst) override;
    Status set(std::string_view key, std::span<const uint8_t> value) override;
    Status erase(std::string_view key) override;
    Status commit() override;

private:
    uint32_t handle_ = 0;
    bool initialized_ = false;
    char ns_[kMaxNamespace + 1] = {};
    char partition_[kMaxPartition + 1] = {};
};

enum class Pull : uint8_t { None, Up, Down };

class GpioPin final : public cogitor::hal::Gpio {
public:
    explicit GpioPin(int pin) noexcept : pin_(pin) {}

    Status begin(bool output, bool initial = false, Pull pull = Pull::None) noexcept;
    bool configured() const noexcept { return configured_; }

    void write(bool high) noexcept override;
    bool read() const noexcept override;

private:
    int pin_;
    bool output_ = false;
    bool configured_ = false;
    bool level_ = false;
};

/// UART driver with RX/TX ring buffers. Pass -1 for a default board pin.
class Uart final : public cogitor::hal::Uart {
public:
    Uart(int port, int tx_pin, int rx_pin, int rx_buf = 1024, int tx_buf = 256) noexcept;
    ~Uart() override;
    Uart(const Uart&) = delete;
    Uart& operator=(const Uart&) = delete;

    Status begin(uint32_t baud) override;
    bool write(std::span<const uint8_t> data) override;
    Result<size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) override;

    void close() noexcept;
    bool installed() const noexcept { return installed_; }
    bool started() const noexcept { return started_; }

private:
    int port_;
    int tx_pin_;
    int rx_pin_;
    int rx_buf_;
    int tx_buf_;
    bool installed_ = false;
    bool started_ = false;
};

} // namespace cogitor::hal::esp32
