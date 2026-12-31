#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/hal/block_device.hpp"
#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/encoder.hpp"
#include "cogitor/hal/gpio.hpp"
#include "cogitor/hal/i2c.hpp"
#include "cogitor/hal/led_strip.hpp"
#include "cogitor/hal/metrics.hpp"
#include "cogitor/hal/netlink.hpp"
#include "cogitor/hal/pwm.hpp"
#include "cogitor/hal/sdio.hpp"
#include "cogitor/hal/spi.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/hal/system.hpp"
#include "cogitor/hal/tls.hpp"
#include "cogitor/hal/uart.hpp"

namespace cogitor::hal::esp32 {

uint32_t clock_now_ms() noexcept;

/// ESP-IDF data partition (SPI flash) exposed as a BlockDevice.
class FlashBlockDevice final : public cogitor::hal::BlockDevice {
public:
    explicit FlashBlockDevice(std::string_view label = "storage") noexcept;
    ~FlashBlockDevice() override;
    FlashBlockDevice(const FlashBlockDevice&) = delete;
    FlashBlockDevice& operator=(const FlashBlockDevice&) = delete;

    Status init() noexcept;
    void deinit() noexcept;
    bool ready() const noexcept { return partition_ != nullptr; }

    BlockDeviceInfo info() const override;
    Status read(uint64_t address, std::span<uint8_t> dst) override;
    Status program(uint64_t address, std::span<const uint8_t> src) override;
    Status erase(uint64_t address, uint64_t size) override;
    Status sync() override;

private:
    char label_[17] = {};
    bool label_ok_ = false;
    const void* partition_ = nullptr;
    uint32_t size_ = 0;
    uint32_t erase_size_ = 0;
};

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
    OpenFailure open_failure() const noexcept override { return failure_; }

private:
    int fd_ = -1;
    OpenFailure failure_ = OpenFailure::Unknown;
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

/// esp-tls backed TLS stream. Trust::Pinned verifies against the supplied CA PEM,
/// Trust::Bundle against the esp-idf CA bundle (CONFIG_MBEDTLS_CERTIFICATE_BUNDLE);
/// PSK auth is available when enabled in sdkconfig.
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
    OpenFailure open_failure() const noexcept override { return failure_; }

private:
    TlsConfig cfg_{};
    void* tls_ = nullptr;
    bool configured_ = false;
    OpenFailure failure_ = OpenFailure::Unknown;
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

/// SPI master bus bound to one device. The class owns the host bus; CS is
/// controlled by the caller unless a non-negative cs_pin is supplied.
class Spi final : public cogitor::hal::Spi {
public:
    Spi(int host, int sck, int miso, int mosi, int cs_pin = -1,
        int max_transfer_bytes = 4096) noexcept;
    ~Spi() override;
    Spi(const Spi&) = delete;
    Spi& operator=(const Spi&) = delete;

    Status begin(const SpiConfig& cfg) override;
    Status transfer(std::span<const uint8_t> tx, std::span<uint8_t> rx) override;

    void close() noexcept;
    bool started() const noexcept { return started_; }

private:
    int host_;
    int sck_;
    int miso_;
    int mosi_;
    int cs_pin_;
    int max_transfer_bytes_;
    void* dev_ = nullptr;
    bool bus_ready_ = false;
    bool started_ = false;
};

/// I2C master bus. Device handles are cached per 7-bit address.
class I2c final : public cogitor::hal::I2c {
public:
    I2c(int port, int sda, int scl, uint32_t timeout_ms = 1000) noexcept;
    ~I2c() override;
    I2c(const I2c&) = delete;
    I2c& operator=(const I2c&) = delete;

    Status begin(const I2cConfig& cfg) override;
    Status write(uint8_t address, std::span<const uint8_t> data) override;
    Status read(uint8_t address, std::span<uint8_t> dst) override;
    Status write_read(uint8_t address, std::span<const uint8_t> tx,
                      std::span<uint8_t> dst) override;

    void close() noexcept;
    bool started() const noexcept { return started_; }

private:
    int port_;
    int sda_;
    int scl_;
    uint32_t timeout_ms_;
    uint32_t clock_hz_ = 0;
    void* bus_ = nullptr;
    void* dev_[128] = {};
    bool started_ = false;
};

/// LEDC PWM output. Channels sharing a timer share the frequency, so use one
/// timer per frequency group. Duty resolution is selected from the frequency.
class Pwm final : public cogitor::hal::Pwm {
public:
    Pwm(int pin, int channel = 0, int timer = 0) noexcept
        : pin_(pin), channel_(channel), timer_(timer) {}
    ~Pwm() override;
    Pwm(const Pwm&) = delete;
    Pwm& operator=(const Pwm&) = delete;

    Status begin(const PwmConfig& cfg) override;
    Status set_frequency(uint32_t frequency_hz) override;
    Status set_duty(uint16_t duty_bp) override;
    Status set_enabled(bool enabled) override;

    void close() noexcept;
    bool started() const noexcept { return started_; }
    bool enabled() const noexcept { return enabled_; }
    uint32_t frequency_hz() const noexcept { return frequency_hz_; }
    uint16_t duty_bp() const noexcept { return duty_bp_; }

private:
    Status configure_timer(uint32_t frequency_hz) noexcept;
    uint32_t raw_for(bool enabled) const noexcept;
    Status write_raw(uint32_t raw) noexcept;

    int pin_;
    int channel_;
    int timer_;
    uint32_t frequency_hz_ = 0;
    uint16_t duty_bp_ = 0;
    uint32_t period_ticks_ = 0;
    bool started_ = false;
    bool enabled_ = false;
    bool inverted_ = false;
};

/// PCNT quadrature encoder using both edges of A and B (x4). Pull-ups must be
/// configured by the caller; float pins will produce noise counts. The driver
/// accumulates 16-bit counter overflow in a watch-point ISR.
class Encoder final : public cogitor::hal::Encoder {
public:
    Encoder(int pin_a, int pin_b) noexcept : pin_a_(pin_a), pin_b_(pin_b) {}
    ~Encoder() override;
    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;

    Status begin(const EncoderConfig& cfg) override;
    Result<int32_t> position() override;
    Status reset() override;

    void close() noexcept;
    bool started() const noexcept { return started_; }

private:
    int pin_a_;
    int pin_b_;
    void* unit_ = nullptr;
    void* chan_a_ = nullptr;
    void* chan_b_ = nullptr;
    bool started_ = false;
    bool enabled_ = false;
    bool inverted_ = false;
};

/// GPIOs hard-wired to the SPI flash / PSRAM bus. Driving one of them from RMT,
/// PWM or plain GPIO takes the bus down while the CPU is fetching from it, which
/// shows up as a crash or corrupted read rather than a dark strip. The map is
/// chip-specific: the S3 moved the flash lines and puts octal PSRAM above them.
enum class FlashGpios {
    Esp32,        ///< GPIO6..GPIO11 (SPI0/1) and GPIO28..GPIO31 (flash on D0WDQ6)
    Esp32S3,      ///< GPIO26..GPIO32 (SPI0/1)
    Esp32S3Psram, ///< GPIO26..GPIO37 (flash plus PSRAM data/strobe lines)
    Esp32C3,      ///< GPIO11..GPIO17 (SPI0/1)
};

/// Flash wiring of the target this image was built for. Host builds see Esp32;
/// pass a layout explicitly to test another chip.
#if defined(CONFIG_IDF_TARGET_ESP32S3)
#  if defined(CONFIG_SPIRAM)
inline constexpr FlashGpios kTargetFlashGpios = FlashGpios::Esp32S3Psram;
#  else
inline constexpr FlashGpios kTargetFlashGpios = FlashGpios::Esp32S3;
#  endif
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
inline constexpr FlashGpios kTargetFlashGpios = FlashGpios::Esp32C3;
#else
inline constexpr FlashGpios kTargetFlashGpios = FlashGpios::Esp32;
#endif

inline constexpr bool gpio_is_flash_bound(FlashGpios layout, int gpio) noexcept
{
    switch (layout) {
    case FlashGpios::Esp32:
        return (gpio >= 6 && gpio <= 11) || (gpio >= 28 && gpio <= 31);
    case FlashGpios::Esp32S3:
        return gpio >= 26 && gpio <= 32;
    case FlashGpios::Esp32S3Psram:
        return gpio >= 26 && gpio <= 37;
    case FlashGpios::Esp32C3:
        return gpio >= 11 && gpio <= 17;
    }
    return false;
}

inline constexpr bool gpio_is_flash_bound(int gpio) noexcept
{
    return gpio_is_flash_bound(kTargetFlashGpios, gpio);
}

/// WS2812-compatible addressable LED strips over ESP-IDF RMT TX channels.
/// Each attached GPIO owns one RMT channel; frames are sent in GRB order.
/// Attaching a flash-bound GPIO is refused with Status::InvalidArg.
class LedStrip final : public cogitor::hal::LedStrip {
public:
    static constexpr unsigned kMaxStrips = COGITOR_LED_MAX_STRIPS;
    static constexpr unsigned kMaxPixels = COGITOR_LED_MAX_PIXELS;

    LedStrip() noexcept = default;
    ~LedStrip() override;
    LedStrip(const LedStrip&) = delete;
    LedStrip& operator=(const LedStrip&) = delete;

    Status attach(int gpio, uint16_t count) override;
    void detach(int gpio) noexcept override;
    void detach_all() noexcept override;
    bool attached(int gpio) const noexcept override;
    Status show(int gpio, std::span<const LedPixel> pixels) override;

    uint32_t show_calls() const noexcept { return show_calls_; }

private:
    struct Channel {
        int gpio = -1;
        uint16_t count = 0;
        void* channel = nullptr;
        void* encoder = nullptr;
        bool enabled = false;
    };

    Channel* find(int gpio) noexcept;
    const Channel* find(int gpio) const noexcept;
    Channel* alloc_slot() noexcept;
    void destroy(Channel& ch) noexcept;

    Channel channels_[kMaxStrips > 0 ? kMaxStrips : 1]{};
    uint8_t staging_[kMaxPixels > 0 ? kMaxPixels * 3u : 3u]{};
    uint32_t show_calls_ = 0;
};

/// SDMMC slot pin mapping. Unused data pins are -1.
struct SdioPins {
    int slot = 0;
    int clk = -1;
    int cmd = -1;
    int d0 = -1;
    int d1 = -1;
    int d2 = -1;
    int d3 = -1;
    int d4 = -1;
    int d5 = -1;
    int d6 = -1;
    int d7 = -1;
};

/// Raw SDMMC host-controller commands through the ESP-IDF sdmmc host driver.
class Sdio final : public cogitor::hal::Sdio {
public:
    explicit Sdio(const SdioPins& pins) noexcept : pins_(pins) {}
    ~Sdio() override;
    Sdio(const Sdio&) = delete;
    Sdio& operator=(const Sdio&) = delete;

    Status begin(const SdioConfig& cfg) override;
    Status send_command(const SdioCommand& cmd, SdioResponse& resp) override;

    void close() noexcept;
    bool started() const noexcept { return started_; }

private:
    SdioPins pins_;
    bool slot_ready_ = false;
    bool started_ = false;
};

/// Wi-Fi station link over esp_netif/esp_wifi. Credentials are copied at
/// construction and the driver keeps reconnecting until stop().
class WifiSta final : public cogitor::hal::NetLink, public cogitor::hal::MetricsSource {
public:
    static constexpr std::size_t kMaxSsid = 32;
    static constexpr std::size_t kMaxPassword = 64;

    WifiSta(std::string_view ssid, std::string_view password) noexcept;
    ~WifiSta() override;
    WifiSta(const WifiSta&) = delete;
    WifiSta& operator=(const WifiSta&) = delete;

    Status start() override;
    void stop() noexcept override;
    bool link_up() const noexcept override;

    /// wifiConnected plus, while associated, wifiRssi, wifiChannel, wifiSsid
    /// and wifiIp.
    bool write(cogitor::JsonWriter& out) noexcept override;

private:
    static void on_event(void* arg, const char* base, int32_t id, void* data);

    char ssid_[kMaxSsid + 1] = {};
    char password_[kMaxPassword + 1] = {};
    void* netif_ = nullptr;
    void* wifi_event_ = nullptr;
    void* ip_event_ = nullptr;
    bool started_ = false;
    volatile bool link_up_ = false;
};

/// Heap and PSRAM counters of the running firmware: freeHeap/minFreeHeap/
/// largestFreeBlock over all 8-bit caps, freeDram/minFreeDram/largestFreeDramBlock/
/// totalDram over internal 8-bit RAM, freePsram/minFreePsram over SPIRAM.
class HeapMetrics final : public cogitor::hal::MetricsSource {
public:
    bool write(cogitor::JsonWriter& out) noexcept override;
};

} // namespace cogitor::hal::esp32
