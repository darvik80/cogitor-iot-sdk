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
#include "cogitor/hal/sdio.hpp"
#include "cogitor/hal/spi.hpp"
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

/// Registers a contiguous external RAM region (SDRAM, or memory-mapped QSPI on
/// H7) that the application initialized at runtime; the region then serves
/// hal::MemPlace::Psram / PreferPsram allocations. Fails when a region is already
/// registered or the region is too small. Free all PSRAM allocations before
/// calling psram_unregister_region().
bool psram_register_region(void* base, size_t bytes) noexcept;
void psram_unregister_region() noexcept;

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

/// Polled SPI master. Chip select is driven by the caller; pins (SCK/MISO/MOSI
/// and CS) must be configured for the SPI alternate function beforehand.
/// H743 uses the new SPI IP with a FIFO; F407 uses the classic SPI register set.
class Spi final : public cogitor::hal::Spi {
public:
    enum class Instance : uint8_t { Spi1, Spi2, Spi3, Spi4, Spi5, Spi6 };

    Spi(Instance instance, uint32_t pclk_hz) noexcept
        : instance_(instance), pclk_hz_(pclk_hz) {}

    Status begin(const SpiConfig& cfg) override;
    Status transfer(std::span<const uint8_t> tx, std::span<uint8_t> rx) override;

    bool started() const noexcept { return started_; }

private:
    Instance instance_;
    uint32_t pclk_hz_;
    bool started_ = false;
};

/// Polled I2C master. Pins (SCL/SDA) must be configured for the I2C alternate
/// function beforehand. F407 uses the v1 register set, H743 the v2 register set.
class I2c final : public cogitor::hal::I2c {
public:
    enum class Instance : uint8_t { I2c1, I2c2, I2c3, I2c4 };

    I2c(Instance instance, uint32_t pclk_hz) noexcept
        : instance_(instance), pclk_hz_(pclk_hz) {}

    Status begin(const I2cConfig& cfg) override;
    Status write(uint8_t address, std::span<const uint8_t> data) override;
    Status read(uint8_t address, std::span<uint8_t> dst) override;
    Status write_read(uint8_t address, std::span<const uint8_t> tx,
                      std::span<uint8_t> rx) override;

    bool started() const noexcept { return started_; }

private:
    Instance instance_;
    uint32_t pclk_hz_;
    bool started_ = false;
};

/// Timer PWM output. Pins (CH1..CH4) must be configured for the timer alternate
/// function beforehand. timer_clock_hz is the timer counter clock after the
/// APB prescaler. Channels sharing a timer share PSC/ARR, so use one frequency
/// per timer. The period is limited to 16 bits to keep CCxE and 100% duty valid
/// across both timer widths.
class Pwm final : public cogitor::hal::Pwm {
public:
    enum class Instance : uint8_t { Tim1, Tim2, Tim3, Tim4, Tim5, Tim8 };
    enum class Channel : uint8_t { Ch1 = 1, Ch2, Ch3, Ch4 };

    Pwm(Instance instance, Channel channel, uint32_t timer_clock_hz) noexcept
        : instance_(instance), channel_(channel), timer_clock_hz_(timer_clock_hz) {}

    Status begin(const PwmConfig& cfg) override;
    Status set_frequency(uint32_t frequency_hz) override;
    Status set_duty(uint16_t duty_bp) override;
    Status set_enabled(bool enabled) override;

    bool started() const noexcept { return started_; }
    bool enabled() const noexcept { return enabled_; }
    uint32_t frequency_hz() const noexcept { return frequency_hz_; }
    uint16_t duty_bp() const noexcept { return duty_bp_; }
    uint16_t arr() const noexcept { return arr_; }

private:
    Instance instance_;
    Channel channel_;
    uint32_t timer_clock_hz_;
    uint32_t frequency_hz_ = 0;
    uint16_t duty_bp_ = 0;
    uint16_t arr_ = 0;
    bool started_ = false;
    bool enabled_ = false;
};

/// Quadrature encoder using a general-purpose timer in encoder mode (TI1/TI2).
/// Pins must be configured for the timer alternate function beforehand.
/// TIM2/TIM5 use their full 32-bit counter; TIM3/TIM4 wrap at 16 bits.
class Encoder final : public cogitor::hal::Encoder {
public:
    enum class Instance : uint8_t { Tim2, Tim3, Tim4, Tim5 };

    explicit Encoder(Instance instance) noexcept : instance_(instance) {}

    Status begin(const EncoderConfig& cfg) override;
    Result<int32_t> position() override;
    Status reset() override;

    bool started() const noexcept { return started_; }

private:
    Instance instance_;
    int64_t count_ = 0;
    uint32_t last_cnt_ = 0;
    bool started_ = false;
    bool wide_ = false;
    bool inverted_ = false;
};

/// Raw SD/SDIO host-controller interface (no card initialization). Pins must be
/// configured for the SDIO/SDMMC alternate function and the kernel clock must
/// already be selected by the board. kernel_hz is the SDMMC/SDIO clock source.
/// R2 responses fill words[0..3] from RESP1..RESP4. R1b bus-busy on D0 is not
/// waited for; the caller must poll the card or D0 if it needs busy completion.
class Sdio final : public cogitor::hal::Sdio {
public:
    enum class Instance : uint8_t { Sdio1, Sdio2 };

    Sdio(Instance instance, uint32_t kernel_hz) noexcept
        : instance_(instance), kernel_hz_(kernel_hz) {}

    Status begin(const SdioConfig& cfg) override;
    Status send_command(const SdioCommand& cmd, SdioResponse& resp) override;

    bool started() const noexcept { return started_; }

private:
    Instance instance_;
    uint32_t kernel_hz_;
    uint32_t clock_hz_ = 0;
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
