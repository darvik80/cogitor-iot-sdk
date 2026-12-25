#include "cogitor/hal/esp32.hpp"

#include <climits>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_err.h"

namespace cogitor::hal::esp32 {

namespace {

Status map_i2c_error(esp_err_t err) noexcept
{
    switch (err) {
    case ESP_OK:               return Status::Ok;
    case ESP_ERR_INVALID_ARG:  return Status::InvalidArg;
    case ESP_ERR_NO_MEM:       return Status::NoMem;
    case ESP_ERR_TIMEOUT:      return Status::Timeout;
    case ESP_ERR_NOT_FOUND:    return Status::NotFound;
    case ESP_ERR_INVALID_STATE: return Status::IoError;
    case ESP_ERR_NOT_SUPPORTED: return Status::Unsupported;
    default:                   return Status::IoError;
    }
}

} // namespace

I2c::I2c(int port, int sda, int scl, uint32_t timeout_ms) noexcept
    : port_(port),
      sda_(sda),
      scl_(scl),
      timeout_ms_(timeout_ms)
{
}

I2c::~I2c()
{
    close();
}

void I2c::close() noexcept
{
    for (void*& dev : dev_) {
        if (dev != nullptr) {
            (void)i2c_master_bus_rm_device(
                static_cast<i2c_master_dev_handle_t>(dev));
            dev = nullptr;
        }
    }
    if (bus_ != nullptr) {
        (void)i2c_del_master_bus(static_cast<i2c_master_bus_handle_t>(bus_));
        bus_ = nullptr;
    }
    clock_hz_ = 0u;
    started_ = false;
}

Status I2c::begin(const I2cConfig& cfg)
{
    close();
    if (cfg.clock_hz == 0u) {
        return Status::InvalidArg;
    }
    if (timeout_ms_ == 0u || timeout_ms_ > static_cast<uint32_t>(INT_MAX)) {
        return Status::InvalidArg;
    }
    if (port_ < -1 || sda_ < 0 || scl_ < 0 || sda_ == scl_) {
        return Status::InvalidArg;
    }
    if (!GPIO_IS_VALID_GPIO(sda_) || !GPIO_IS_VALID_GPIO(scl_)) {
        return Status::InvalidArg;
    }

    i2c_master_bus_config_t bus{};
    bus.i2c_port = static_cast<i2c_port_num_t>(port_);
    bus.sda_io_num = static_cast<gpio_num_t>(sda_);
    bus.scl_io_num = static_cast<gpio_num_t>(scl_);
    bus.clk_source = I2C_CLK_SRC_DEFAULT;
    bus.glitch_ignore_cnt = 7;
    bus.intr_priority = 0;
    bus.trans_queue_depth = 0;
    bus.flags.enable_internal_pullup = 0;
    bus.flags.allow_pd = 0;
    i2c_master_bus_handle_t handle = nullptr;
    const esp_err_t err = i2c_new_master_bus(&bus, &handle);
    if (err != ESP_OK) {
        return map_i2c_error(err);
    }
    bus_ = handle;
    clock_hz_ = cfg.clock_hz;
    started_ = true;
    return Status::Ok;
}

Status I2c::write(uint8_t address, std::span<const uint8_t> data)
{
    if (!started_ || bus_ == nullptr) {
        return Status::Closed;
    }
    if (address > 0x7Fu) {
        return Status::InvalidArg;
    }
    const int timeout = static_cast<int>(timeout_ms_);
    if (data.empty()) {
        return map_i2c_error(i2c_master_probe(
            static_cast<i2c_master_bus_handle_t>(bus_), address, timeout));
    }
    if (dev_[address] == nullptr) {
        i2c_device_config_t cfg{};
        cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        cfg.device_address = address;
        cfg.scl_speed_hz = clock_hz_;
        i2c_master_dev_handle_t dev = nullptr;
        const esp_err_t err = i2c_master_bus_add_device(
            static_cast<i2c_master_bus_handle_t>(bus_), &cfg, &dev);
        if (err != ESP_OK) {
            return map_i2c_error(err);
        }
        dev_[address] = dev;
    }
    const auto dev = static_cast<i2c_master_dev_handle_t>(dev_[address]);
    return map_i2c_error(i2c_master_transmit(
        dev, data.data(), data.size(), timeout));
}

Status I2c::read(uint8_t address, std::span<uint8_t> dst)
{
    if (!started_ || bus_ == nullptr) {
        return Status::Closed;
    }
    if (address > 0x7Fu) {
        return Status::InvalidArg;
    }
    if (dst.empty()) {
        return Status::Ok;
    }
    if (dev_[address] == nullptr) {
        i2c_device_config_t cfg{};
        cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        cfg.device_address = address;
        cfg.scl_speed_hz = clock_hz_;
        i2c_master_dev_handle_t dev = nullptr;
        const esp_err_t err = i2c_master_bus_add_device(
            static_cast<i2c_master_bus_handle_t>(bus_), &cfg, &dev);
        if (err != ESP_OK) {
            return map_i2c_error(err);
        }
        dev_[address] = dev;
    }
    const auto dev = static_cast<i2c_master_dev_handle_t>(dev_[address]);
    const int timeout = static_cast<int>(timeout_ms_);
    return map_i2c_error(i2c_master_receive(dev, dst.data(), dst.size(), timeout));
}

Status I2c::write_read(uint8_t address, std::span<const uint8_t> tx,
                       std::span<uint8_t> dst)
{
    if (!started_ || bus_ == nullptr) {
        return Status::Closed;
    }
    if (address > 0x7Fu) {
        return Status::InvalidArg;
    }
    if (tx.empty() && dst.empty()) {
        return write(address, {});
    }
    if (dst.empty()) {
        return write(address, tx);
    }
    if (tx.empty()) {
        return read(address, dst);
    }
    if (dev_[address] == nullptr) {
        i2c_device_config_t cfg{};
        cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        cfg.device_address = address;
        cfg.scl_speed_hz = clock_hz_;
        i2c_master_dev_handle_t dev = nullptr;
        const esp_err_t err = i2c_master_bus_add_device(
            static_cast<i2c_master_bus_handle_t>(bus_), &cfg, &dev);
        if (err != ESP_OK) {
            return map_i2c_error(err);
        }
        dev_[address] = dev;
    }
    const auto dev = static_cast<i2c_master_dev_handle_t>(dev_[address]);
    const int timeout = static_cast<int>(timeout_ms_);
    return map_i2c_error(i2c_master_transmit_receive(
        dev, tx.data(), tx.size(), dst.data(), dst.size(), timeout));
}

} // namespace cogitor::hal::esp32
