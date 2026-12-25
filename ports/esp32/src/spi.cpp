#include "cogitor/hal/esp32.hpp"

#include <climits>
#include <cstring>

#include "driver/spi_master.h"
#include "esp_err.h"

namespace cogitor::hal::esp32 {

namespace {

Status map_spi_error(esp_err_t err) noexcept
{
    switch (err) {
    case ESP_OK:               return Status::Ok;
    case ESP_ERR_INVALID_ARG:  return Status::InvalidArg;
    case ESP_ERR_NO_MEM:       return Status::NoMem;
    case ESP_ERR_INVALID_STATE: return Status::Busy;
    case ESP_ERR_TIMEOUT:      return Status::Timeout;
    case ESP_ERR_NOT_FOUND:    return Status::Unsupported;
    case ESP_ERR_NOT_SUPPORTED: return Status::Unsupported;
    default:                   return Status::IoError;
    }
}

} // namespace

Spi::Spi(int host, int sck, int miso, int mosi, int cs_pin,
         int max_transfer_bytes) noexcept
    : host_(host),
      sck_(sck),
      miso_(miso),
      mosi_(mosi),
      cs_pin_(cs_pin),
      max_transfer_bytes_(max_transfer_bytes)
{
}

Spi::~Spi()
{
    close();
}

void Spi::close() noexcept
{
    if (dev_ != nullptr) {
        (void)spi_bus_remove_device(static_cast<spi_device_handle_t>(dev_));
        dev_ = nullptr;
    }
    if (bus_ready_) {
        (void)spi_bus_free(static_cast<spi_host_device_t>(host_));
        bus_ready_ = false;
    }
    started_ = false;
}

Status Spi::begin(const SpiConfig& cfg)
{
    close();
    if (host_ < 0 || sck_ < 0 || max_transfer_bytes_ <= 0) {
        return Status::InvalidArg;
    }
    if (mosi_ < -1 || miso_ < -1 || cs_pin_ < -1) {
        return Status::InvalidArg;
    }
    if (cfg.clock_hz == 0u || cfg.clock_hz > static_cast<uint32_t>(INT_MAX)) {
        return Status::InvalidArg;
    }
    if (static_cast<uint8_t>(cfg.mode) > 3u) {
        return Status::InvalidArg;
    }

    const spi_host_device_t host = static_cast<spi_host_device_t>(host_);
    spi_bus_config_t bus{};
    bus.mosi_io_num = mosi_;
    bus.miso_io_num = miso_;
    bus.sclk_io_num = sck_;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = max_transfer_bytes_;
    esp_err_t err = spi_bus_initialize(host, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        return map_spi_error(err);
    }
    bus_ready_ = true;

    spi_device_interface_config_t dev{};
    dev.mode = static_cast<uint8_t>(cfg.mode);
    dev.clock_speed_hz = static_cast<int>(cfg.clock_hz);
    dev.spics_io_num = cs_pin_;
    dev.flags = cfg.lsb_first ? SPI_DEVICE_BIT_LSBFIRST : 0u;
    dev.clock_source = SPI_CLK_SRC_DEFAULT;
    dev.queue_size = 1;
    spi_device_handle_t handle = nullptr;
    err = spi_bus_add_device(host, &dev, &handle);
    if (err != ESP_OK) {
        (void)spi_bus_free(host);
        bus_ready_ = false;
        return map_spi_error(err);
    }
    dev_ = handle;
    started_ = true;
    return Status::Ok;
}

Status Spi::transfer(std::span<const uint8_t> tx, std::span<uint8_t> rx)
{
    if (!started_ || dev_ == nullptr) {
        return Status::Closed;
    }
    if (tx.empty() && rx.empty()) {
        return Status::Ok;
    }
    if (!tx.empty() && !rx.empty() && tx.size() != rx.size()) {
        return Status::InvalidArg;
    }

    const size_t frames = tx.size() > rx.size() ? tx.size() : rx.size();
    const bool read_only = tx.empty() && !rx.empty();
    const size_t chunk_cap = read_only
        ? static_cast<size_t>(max_transfer_bytes_ < 64 ? max_transfer_bytes_ : 64)
        : static_cast<size_t>(max_transfer_bytes_);
    spi_device_handle_t dev = static_cast<spi_device_handle_t>(dev_);
    bool held = false;
    size_t offset = 0;

    while (offset < frames) {
        const size_t remaining = frames - offset;
        const size_t chunk = remaining < chunk_cap ? remaining : chunk_cap;
        const bool keep_active = cs_pin_ >= 0 && (offset + chunk) < frames;
        uint8_t ff[64];
        spi_transaction_t trans{};
        trans.length = chunk * 8u;
        if (read_only) {
            std::memset(ff, 0xFF, chunk);
            trans.tx_buffer = ff;
            trans.rx_buffer = rx.data() + offset;
            trans.rxlength = chunk * 8u;
        } else if (rx.empty()) {
            trans.tx_buffer = tx.data() + offset;
            trans.rx_buffer = nullptr;
            trans.rxlength = 0;
        } else {
            trans.tx_buffer = tx.data() + offset;
            trans.rx_buffer = rx.data() + offset;
            trans.rxlength = chunk * 8u;
        }
        if (keep_active) {
            trans.flags = SPI_TRANS_CS_KEEP_ACTIVE;
        }
        const esp_err_t err = spi_device_polling_transmit(dev, &trans);
        if (err != ESP_OK) {
            if (cs_pin_ >= 0 && (keep_active || held)) {
                spi_device_release_bus(dev);
            }
            return map_spi_error(err);
        }
        held = keep_active;
        offset += chunk;
    }
    return Status::Ok;
}

} // namespace cogitor::hal::esp32
