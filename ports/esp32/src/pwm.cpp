#include "cogitor/hal/esp32.hpp"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_err.h"

namespace cogitor::hal::esp32 {

namespace {

constexpr ledc_mode_t kMode = LEDC_LOW_SPEED_MODE;
constexpr int kMaxBits = 13;
constexpr int kMinBits = 2;

Status map_ledc_error(esp_err_t err) noexcept
{
    switch (err) {
    case ESP_OK:                return Status::Ok;
    case ESP_ERR_INVALID_ARG:   return Status::InvalidArg;
    case ESP_ERR_INVALID_STATE: return Status::Closed;
    case ESP_ERR_NO_MEM:        return Status::NoMem;
    case ESP_ERR_NOT_FOUND:     return Status::NotFound;
    case ESP_ERR_NOT_SUPPORTED: return Status::Unsupported;
    default:                    return Status::IoError;
    }
}

bool pin_valid(int pin) noexcept
{
    return pin >= 0 && pin < GPIO_PIN_COUNT && GPIO_IS_VALID_OUTPUT_GPIO(pin);
}

} // namespace

Pwm::~Pwm()
{
    close();
}

void Pwm::close() noexcept
{
    if (started_) {
        (void)ledc_stop(kMode, static_cast<ledc_channel_t>(channel_), 0);
    }
    frequency_hz_ = 0;
    duty_bp_ = 0;
    period_ticks_ = 0;
    started_ = false;
    enabled_ = false;
    inverted_ = false;
}

Status Pwm::configure_timer(uint32_t frequency_hz) noexcept
{
    for (int bits = kMaxBits; bits >= kMinBits; --bits) {
        ledc_timer_config_t cfg{};
        cfg.speed_mode = kMode;
        cfg.timer_num = static_cast<ledc_timer_t>(timer_);
        cfg.duty_resolution = static_cast<ledc_timer_bit_t>(bits);
        cfg.freq_hz = frequency_hz;
        cfg.clk_cfg = LEDC_AUTO_CLK;
        if (ledc_timer_config(&cfg) == ESP_OK) {
            period_ticks_ = 1u << bits;
            return Status::Ok;
        }
    }
    return Status::InvalidArg;
}

uint32_t Pwm::raw_for(bool enabled) const noexcept
{
    if (!enabled || period_ticks_ == 0u) {
        return 0u;
    }
    const uint64_t logical =
        (static_cast<uint64_t>(period_ticks_) * duty_bp_ + (kPwmDutyMax / 2u)) /
        kPwmDutyMax;
    const uint32_t raw = static_cast<uint32_t>(logical);
    return inverted_ ? (period_ticks_ - raw) : raw;
}

Status Pwm::write_raw(uint32_t raw) noexcept
{
    const ledc_channel_t ch = static_cast<ledc_channel_t>(channel_);
    esp_err_t err = ledc_set_duty(kMode, ch, raw);
    if (err != ESP_OK) {
        return map_ledc_error(err);
    }
    err = ledc_update_duty(kMode, ch);
    if (err != ESP_OK) {
        return map_ledc_error(err);
    }
    return Status::Ok;
}

Status Pwm::begin(const PwmConfig& cfg)
{
    close();
    if (!pin_valid(pin_) || channel_ < 0 || channel_ >= LEDC_CHANNEL_MAX ||
        timer_ < 0 || timer_ >= LEDC_TIMER_MAX) {
        return Status::InvalidArg;
    }
    if (cfg.frequency_hz == 0u || cfg.duty_bp > kPwmDutyMax) {
        return Status::InvalidArg;
    }
    const Status timer_status = configure_timer(cfg.frequency_hz);
    if (timer_status != Status::Ok) {
        return timer_status;
    }
    ledc_channel_config_t ccfg{};
    ccfg.gpio_num = pin_;
    ccfg.speed_mode = kMode;
    ccfg.channel = static_cast<ledc_channel_t>(channel_);
    ccfg.timer_sel = static_cast<ledc_timer_t>(timer_);
    ccfg.duty = 0;
    ccfg.hpoint = 0;
    const esp_err_t err = ledc_channel_config(&ccfg);
    if (err != ESP_OK) {
        period_ticks_ = 0;
        return map_ledc_error(err);
    }
    inverted_ = cfg.inverted;
    frequency_hz_ = cfg.frequency_hz;
    duty_bp_ = cfg.duty_bp;
    started_ = true;
    enabled_ = false;
    return Status::Ok;
}

Status Pwm::set_frequency(uint32_t frequency_hz)
{
    if (!started_) {
        return Status::Closed;
    }
    if (frequency_hz == 0u) {
        return Status::InvalidArg;
    }
    const bool was_enabled = enabled_;
    const Status zero = write_raw(0u);
    if (zero != Status::Ok) {
        return zero;
    }
    const uint32_t old_period = period_ticks_;
    const Status timer_status = configure_timer(frequency_hz);
    if (timer_status != Status::Ok) {
        period_ticks_ = old_period;
        if (was_enabled && write_raw(raw_for(true)) != Status::Ok) {
            enabled_ = false;
        }
        return timer_status;
    }
    frequency_hz_ = frequency_hz;
    if (was_enabled) {
        const Status st = write_raw(raw_for(true));
        if (st != Status::Ok) {
            enabled_ = false;
            return st;
        }
    }
    enabled_ = was_enabled;
    return Status::Ok;
}

Status Pwm::set_duty(uint16_t duty_bp)
{
    if (!started_) {
        return Status::Closed;
    }
    if (duty_bp > kPwmDutyMax) {
        return Status::InvalidArg;
    }
    const uint16_t previous = duty_bp_;
    duty_bp_ = duty_bp;
    if (enabled_) {
        const Status st = write_raw(raw_for(true));
        if (st != Status::Ok) {
            duty_bp_ = previous;
            return st;
        }
    }
    return Status::Ok;
}

Status Pwm::set_enabled(bool enabled)
{
    if (!started_) {
        return Status::Closed;
    }
    const Status st = write_raw(raw_for(enabled));
    if (st != Status::Ok) {
        return st;
    }
    enabled_ = enabled;
    return Status::Ok;
}

} // namespace cogitor::hal::esp32
