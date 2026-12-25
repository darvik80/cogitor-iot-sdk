#include "cogitor/hal/esp32.hpp"

#include <limits>

#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_err.h"

namespace cogitor::hal::esp32 {

namespace {

constexpr int kHighLimit = 32767;
constexpr int kLowLimit = -32767;
constexpr int kGlitchNs = 1000;

Status map_pcnt_error(esp_err_t err) noexcept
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
    return pin >= 0 && pin < GPIO_PIN_COUNT && GPIO_IS_VALID_GPIO(pin);
}

int32_t clamp_and_invert(int64_t count, bool inverted) noexcept
{
    constexpr int64_t kMin = std::numeric_limits<int32_t>::min();
    constexpr int64_t kMax = std::numeric_limits<int32_t>::max();
    int64_t value = count;
    if (value > kMax) {
        value = kMax;
    } else if (value < kMin) {
        value = kMin;
    }
    if (inverted) {
        value = -value;
    }
    if (value > kMax) {
        value = kMax;
    } else if (value < kMin) {
        value = kMin;
    }
    return static_cast<int32_t>(value);
}

} // namespace

Encoder::~Encoder()
{
    close();
}

void Encoder::close() noexcept
{
    if (unit_ == nullptr) {
        started_ = false;
        enabled_ = false;
        return;
    }
    pcnt_unit_handle_t unit = static_cast<pcnt_unit_handle_t>(unit_);
    if (enabled_) {
        if (started_) {
            (void)pcnt_unit_stop(unit);
        }
        (void)pcnt_unit_disable(unit);
    }
    if (chan_a_ != nullptr) {
        (void)pcnt_del_channel(static_cast<pcnt_channel_handle_t>(chan_a_));
        chan_a_ = nullptr;
    }
    if (chan_b_ != nullptr) {
        (void)pcnt_del_channel(static_cast<pcnt_channel_handle_t>(chan_b_));
        chan_b_ = nullptr;
    }
    (void)pcnt_del_unit(unit);
    unit_ = nullptr;
    started_ = false;
    enabled_ = false;
}

Status Encoder::begin(const EncoderConfig& cfg)
{
    close();
    if (cfg.counts_per_rev == 0u) {
        return Status::InvalidArg;
    }
    if (!pin_valid(pin_a_) || !pin_valid(pin_b_) || pin_a_ == pin_b_) {
        return Status::InvalidArg;
    }
    inverted_ = cfg.inverted;

    pcnt_unit_config_t ucfg{};
    ucfg.high_limit = kHighLimit;
    ucfg.low_limit = kLowLimit;
    ucfg.flags.accum_count = 1;
    pcnt_unit_handle_t unit = nullptr;
    esp_err_t err = pcnt_new_unit(&ucfg, &unit);
    if (err != ESP_OK) {
        return map_pcnt_error(err);
    }
    unit_ = unit;

    pcnt_glitch_filter_config_t filter{};
    filter.max_glitch_ns = kGlitchNs;
    (void)pcnt_unit_set_glitch_filter(unit, &filter);

    err = pcnt_unit_add_watch_point(unit, kHighLimit);
    if (err == ESP_OK) {
        err = pcnt_unit_add_watch_point(unit, kLowLimit);
    }
    if (err != ESP_OK) {
        close();
        return map_pcnt_error(err);
    }

    pcnt_chan_config_t a_cfg{};
    a_cfg.edge_gpio_num = pin_a_;
    a_cfg.level_gpio_num = pin_b_;
    pcnt_channel_handle_t chan_a = nullptr;
    err = pcnt_new_channel(unit, &a_cfg, &chan_a);
    if (err != ESP_OK) {
        close();
        return map_pcnt_error(err);
    }
    chan_a_ = chan_a;
    err = pcnt_channel_set_edge_action(chan_a, PCNT_CHANNEL_EDGE_ACTION_DECREASE,
                                       PCNT_CHANNEL_EDGE_ACTION_INCREASE);
    if (err == ESP_OK) {
        err = pcnt_channel_set_level_action(chan_a, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                            PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    }
    if (err != ESP_OK) {
        close();
        return map_pcnt_error(err);
    }

    pcnt_chan_config_t b_cfg{};
    b_cfg.edge_gpio_num = pin_b_;
    b_cfg.level_gpio_num = pin_a_;
    pcnt_channel_handle_t chan_b = nullptr;
    err = pcnt_new_channel(unit, &b_cfg, &chan_b);
    if (err != ESP_OK) {
        close();
        return map_pcnt_error(err);
    }
    chan_b_ = chan_b;
    err = pcnt_channel_set_edge_action(chan_b, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                                       PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    if (err == ESP_OK) {
        err = pcnt_channel_set_level_action(chan_b, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                            PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
    }
    if (err != ESP_OK) {
        close();
        return map_pcnt_error(err);
    }

    err = pcnt_unit_clear_count(unit);
    if (err == ESP_OK) {
        err = pcnt_unit_enable(unit);
    }
    if (err != ESP_OK) {
        close();
        return map_pcnt_error(err);
    }
    enabled_ = true;
    err = pcnt_unit_start(unit);
    if (err != ESP_OK) {
        close();
        return map_pcnt_error(err);
    }
    started_ = true;
    return Status::Ok;
}

Result<int32_t> Encoder::position()
{
    if (!started_) {
        return Status::Closed;
    }
    int count = 0;
    const esp_err_t err =
        pcnt_unit_get_count(static_cast<pcnt_unit_handle_t>(unit_), &count);
    if (err != ESP_OK) {
        return map_pcnt_error(err);
    }
    return clamp_and_invert(static_cast<int64_t>(count), inverted_);
}

Status Encoder::reset()
{
    if (!started_) {
        return Status::Closed;
    }
    const esp_err_t err =
        pcnt_unit_clear_count(static_cast<pcnt_unit_handle_t>(unit_));
    return map_pcnt_error(err);
}

} // namespace cogitor::hal::esp32
