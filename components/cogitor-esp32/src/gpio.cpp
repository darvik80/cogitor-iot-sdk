#include "cogitor/hal/esp32.hpp"

#include "driver/gpio.h"

namespace cogitor::hal::esp32 {

Status GpioPin::begin(bool output, bool initial, Pull pull) noexcept
{
    configured_ = false;
    output_ = false;
    if (pin_ < 0 || pin_ >= GPIO_PIN_COUNT || !GPIO_IS_VALID_GPIO(pin_)) {
        return Status::InvalidArg;
    }
    if (output && !GPIO_IS_VALID_OUTPUT_GPIO(pin_)) {
        return Status::InvalidArg;
    }
    gpio_config_t cfg{};
    cfg.pin_bit_mask = 1ull << static_cast<uint32_t>(pin_);
    cfg.mode = output ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT;
    cfg.pull_up_en = pull == Pull::Up ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    cfg.pull_down_en = pull == Pull::Down ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    const esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        return Status::IoError;
    }
    if (output) {
        gpio_set_level(static_cast<gpio_num_t>(pin_), initial ? 1 : 0);
    }
    output_ = output;
    configured_ = true;
    level_ = output ? initial : (pull == Pull::Up);
    return Status::Ok;
}

void GpioPin::write(bool high) noexcept
{
    level_ = high;
    if (!configured_ || !output_) {
        return;
    }
    gpio_set_level(static_cast<gpio_num_t>(pin_), high ? 1 : 0);
}

bool GpioPin::read() const noexcept
{
    if (!configured_) {
        return level_;
    }
    return gpio_get_level(static_cast<gpio_num_t>(pin_)) != 0;
}

} // namespace cogitor::hal::esp32
