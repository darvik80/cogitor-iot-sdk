#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/gpio.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/hal/system.hpp"
#include "cogitor/hal/uart.hpp"

namespace cogitor::hal::stm32 {

/// Monotonic millisecond clock (SysTick on bare-metal, kernel ticks on FreeRTOS).
uint32_t clock_now_ms() noexcept;

/// Bare-metal: starts the 1 kHz SysTick timebase (0 or default uses SystemCoreClock).
/// FreeRTOS builds: no-op, the kernel owns SysTick.
void timebase_init(uint32_t core_hz = 0) noexcept;

using LogSink = void (*)(LogLevel, std::string_view, std::string_view) noexcept;

/// Routes hal::log_write() to a platform sink; nullptr disables output.
void log_set_sink(LogSink sink) noexcept;

enum class Port : uint8_t { A, B, C, D, E, F, G, H, I, J, K };
enum class Pull : uint8_t { None, Up, Down };

class GpioPin final : public cogitor::hal::Gpio {
public:
    constexpr GpioPin(Port port, uint8_t pin) noexcept : port_(port), pin_(pin) {}

    /// Enables the port clock and configures the pin (push-pull output or input).
    Status begin(bool output, bool initial = false, Pull pull = Pull::None) noexcept;
    bool configured() const noexcept { return configured_; }

    void write(bool high) noexcept override;
    bool read() const noexcept override;

private:
    Port port_;
    uint8_t pin_;
    bool configured_ = false;
    bool level_ = false;
};

/// Polled 8N1 USART/UART driver. The caller supplies the APB clock for the instance.
class Uart final : public cogitor::hal::Uart {
public:
    enum class Instance : uint8_t { Usart1, Usart2, Usart3, Uart4, Uart5, Usart6, Uart7, Uart8 };

    Uart(Instance instance, uint32_t pclk_hz) noexcept
        : instance_(instance), pclk_hz_(pclk_hz) {}

    Status begin(uint32_t baud) override;
    bool write(std::span<const uint8_t> data) override;
    Result<size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) override;

    bool started() const noexcept { return started_; }

private:
    Instance instance_;
    uint32_t pclk_hz_;
    bool started_ = false;
};

/// lwIP socket-backed TCP stream. Declared always; only defined when the port is
/// built with COGITOR_STM32_LWIP_SOCKETS=ON (requires lwIP with LWIP_SOCKET=1).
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

/// lwIP socket-backed UDP datagram endpoint. Only defined when the port is
/// built with COGITOR_STM32_LWIP_SOCKETS=ON.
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

} // namespace cogitor::hal::stm32
