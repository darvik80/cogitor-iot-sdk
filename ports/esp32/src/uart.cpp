#include "cogitor/hal/esp32.hpp"

#include <climits>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace cogitor::hal::esp32 {

namespace {

TickType_t timeout_to_ticks(uint32_t timeout_ms) noexcept
{
    const uint64_t ticks =
        (static_cast<uint64_t>(timeout_ms) * static_cast<uint64_t>(configTICK_RATE_HZ)) / 1000ull;
    if (ticks == 0ull) {
        return 1;
    }
    if (ticks > static_cast<uint64_t>(portMAX_DELAY)) {
        return portMAX_DELAY;
    }
    return static_cast<TickType_t>(ticks);
}

Status map_uart_error(esp_err_t err) noexcept
{
    switch (err) {
    case ESP_OK:              return Status::Ok;
    case ESP_ERR_INVALID_ARG: return Status::InvalidArg;
    case ESP_ERR_NO_MEM:      return Status::NoMem;
    case ESP_ERR_INVALID_STATE: return Status::Busy;
    default:                  return Status::IoError;
    }
}

} // namespace

Uart::Uart(int port, int tx_pin, int rx_pin, int rx_buf, int tx_buf) noexcept
    : port_(port),
      tx_pin_(tx_pin),
      rx_pin_(rx_pin),
      rx_buf_(rx_buf),
      tx_buf_(tx_buf)
{
}

Uart::~Uart()
{
    close();
}

void Uart::close() noexcept
{
    if (installed_) {
        uart_driver_delete(static_cast<uart_port_t>(port_));
        installed_ = false;
    }
    started_ = false;
}

Status Uart::begin(uint32_t baud)
{
    if (port_ < 0 || port_ >= static_cast<int>(UART_NUM_MAX)) {
        return Status::InvalidArg;
    }
    if (baud == 0u || baud > static_cast<uint32_t>(INT_MAX)) {
        return Status::InvalidArg;
    }
    if (rx_buf_ <= 0 || tx_buf_ < 0) {
        return Status::InvalidArg;
    }
    if (tx_pin_ != UART_PIN_NO_CHANGE &&
        (tx_pin_ < 0 || tx_pin_ >= GPIO_PIN_COUNT ||
         !GPIO_IS_VALID_OUTPUT_GPIO(tx_pin_))) {
        return Status::InvalidArg;
    }
    if (rx_pin_ != UART_PIN_NO_CHANGE &&
        (rx_pin_ < 0 || rx_pin_ >= GPIO_PIN_COUNT || !GPIO_IS_VALID_GPIO(rx_pin_))) {
        return Status::InvalidArg;
    }
    if (tx_pin_ != UART_PIN_NO_CHANGE && tx_pin_ == rx_pin_) {
        return Status::InvalidArg;
    }

    const uart_port_t port = static_cast<uart_port_t>(port_);
    if (installed_) {
        const Status st = map_uart_error(
            uart_set_baudrate(port, static_cast<uint32_t>(baud)));
        if (st != Status::Ok) {
            return st;
        }
        started_ = true;
        return Status::Ok;
    }

    esp_err_t err = uart_driver_install(port, rx_buf_, tx_buf_, 0, nullptr, 0);
    if (err != ESP_OK) {
        return map_uart_error(err);
    }

    uart_config_t cfg{};
    cfg.baud_rate = static_cast<int>(baud);
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_DEFAULT;

    err = uart_param_config(port, &cfg);
    if (err == ESP_OK) {
        err = uart_set_pin(port, tx_pin_, rx_pin_, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    if (err != ESP_OK) {
        uart_driver_delete(port);
        return map_uart_error(err);
    }
    installed_ = true;
    started_ = true;
    return Status::Ok;
}

bool Uart::write(std::span<const uint8_t> data)
{
    if (!started_) {
        return false;
    }
    const uart_port_t port = static_cast<uart_port_t>(port_);
    size_t offset = 0;
    while (offset < data.size()) {
        const int n = uart_write_bytes(port, data.data() + offset, data.size() - offset);
        if (n <= 0) {
            return false;
        }
        offset += static_cast<size_t>(n);
    }
    return uart_wait_tx_done(port, pdMS_TO_TICKS(5000)) == ESP_OK;
}

Result<size_t> Uart::read(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    if (!started_) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return size_t{0};
    }
    const uart_port_t port = static_cast<uart_port_t>(port_);
    size_t avail = 0;
    if (uart_get_buffered_data_len(port, &avail) != ESP_OK) {
        return Status::IoError;
    }
    if (avail == 0u) {
        if (timeout_ms == 0u) {
            return size_t{0};
        }
        uint8_t first = 0;
        const int n = uart_read_bytes(port, &first, 1, timeout_to_ticks(timeout_ms));
        if (n < 0) {
            return Status::IoError;
        }
        if (n == 0) {
            return size_t{0};
        }
        dst[0] = first;
        size_t got = 1;
        if (got < dst.size() &&
            uart_get_buffered_data_len(port, &avail) == ESP_OK && avail > 0u) {
            const size_t want = avail < dst.size() - got ? avail : dst.size() - got;
            const int m = uart_read_bytes(port, dst.data() + got,
                                          static_cast<uint32_t>(want), 0);
            if (m > 0) {
                got += static_cast<size_t>(m);
            }
        }
        return got;
    }
    const size_t want = avail < dst.size() ? avail : dst.size();
    const int n = uart_read_bytes(port, dst.data(), static_cast<uint32_t>(want), 0);
    if (n < 0) {
        return Status::IoError;
    }
    return static_cast<size_t>(n);
}

} // namespace cogitor::hal::esp32
