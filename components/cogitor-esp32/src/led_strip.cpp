#include "cogitor/hal/esp32.hpp"

#include <cstddef>

#include "driver/gpio.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace cogitor::hal::esp32 {

namespace {

constexpr const char* kTag = "cogitor-led";

Status status_from_esp(esp_err_t err) noexcept
{
    switch (err) {
    case ESP_OK:
        return Status::Ok;
    case ESP_ERR_INVALID_ARG:
        return Status::InvalidArg;
    case ESP_ERR_TIMEOUT:
        return Status::Timeout;
    case ESP_ERR_NO_MEM:
        return Status::NoMem;
    case ESP_ERR_NOT_FOUND:
        return Status::NotFound;
    case ESP_ERR_NOT_SUPPORTED:
        return Status::Unsupported;
    case ESP_ERR_INVALID_STATE:
        return Status::Busy;
    default:
        return Status::IoError;
    }
}

constexpr uint32_t kResolutionHz = 40'000'000u;
constexpr uint16_t kBit0High = 12; // 0.30 us
constexpr uint16_t kBit0Low = 36;  // 0.90 us
constexpr uint16_t kBit1High = 36; // 0.90 us
constexpr uint16_t kBit1Low = 12;  // 0.30 us
constexpr size_t kRmtMemSymbols = 64;
constexpr size_t kRmtQueueDepth = 2;
constexpr uint32_t kTransmitTimeoutMs = 100;

} // namespace

LedStrip::~LedStrip()
{
    detach_all();
}

LedStrip::Channel* LedStrip::find(int gpio) noexcept
{
    for (auto& channel : channels_) {
        if (channel.gpio == gpio) {
            return &channel;
        }
    }
    return nullptr;
}

const LedStrip::Channel* LedStrip::find(int gpio) const noexcept
{
    for (const auto& channel : channels_) {
        if (channel.gpio == gpio) {
            return &channel;
        }
    }
    return nullptr;
}

LedStrip::Channel* LedStrip::alloc_slot() noexcept
{
    for (auto& channel : channels_) {
        if (channel.gpio < 0) {
            return &channel;
        }
    }
    return nullptr;
}

void LedStrip::destroy(Channel& ch) noexcept
{
    if (ch.channel != nullptr) {
        auto chan = static_cast<rmt_channel_handle_t>(ch.channel);
        if (ch.enabled) {
            rmt_disable(chan);
            ch.enabled = false;
        }
        if (ch.encoder != nullptr) {
            rmt_del_encoder(static_cast<rmt_encoder_handle_t>(ch.encoder));
            ch.encoder = nullptr;
        }
        rmt_del_channel(chan);
        ch.channel = nullptr;
    } else if (ch.encoder != nullptr) {
        rmt_del_encoder(static_cast<rmt_encoder_handle_t>(ch.encoder));
        ch.encoder = nullptr;
    }
    if (ch.gpio >= 0) {
        gpio_reset_pin(static_cast<gpio_num_t>(ch.gpio));
    }
    ch.gpio = -1;
    ch.count = 0;
}

Status LedStrip::attach(int gpio, uint16_t count)
{
    if (gpio < 0 || count == 0 || count > kMaxPixels) {
        return Status::InvalidArg;
    }
    if (gpio_is_flash_bound(gpio)) {
        ESP_LOGW(kTag, "gpio %d drives the SPI flash/PSRAM bus; strip not attached", gpio);
        return Status::InvalidArg;
    }
    Channel* existing = find(gpio);
    if (existing != nullptr) {
        destroy(*existing);
    } else {
        existing = alloc_slot();
        if (existing == nullptr) {
            return Status::NoMem;
        }
    }

    rmt_tx_channel_config_t chan_cfg{};
    chan_cfg.gpio_num = static_cast<gpio_num_t>(gpio);
    chan_cfg.clk_src = RMT_CLK_SRC_DEFAULT;
    chan_cfg.resolution_hz = kResolutionHz;
    chan_cfg.mem_block_symbols = kRmtMemSymbols;
    chan_cfg.trans_queue_depth = kRmtQueueDepth;
    chan_cfg.intr_priority = 0;
    chan_cfg.flags.invert_out = 0;
    chan_cfg.flags.with_dma = 0;
    chan_cfg.flags.io_loop_back = 0;
    chan_cfg.flags.io_od_mode = 0;
    chan_cfg.flags.allow_pd = 0;

    rmt_channel_handle_t chan = nullptr;
    esp_err_t err = rmt_new_tx_channel(&chan_cfg, &chan);
    if (err != ESP_OK) {
        existing->gpio = -1;
        existing->count = 0;
        return status_from_esp(err);
    }

    rmt_bytes_encoder_config_t enc_cfg{};
    enc_cfg.bit0.duration0 = kBit0High;
    enc_cfg.bit0.level0 = 1;
    enc_cfg.bit0.duration1 = kBit0Low;
    enc_cfg.bit0.level1 = 0;
    enc_cfg.bit1.duration0 = kBit1High;
    enc_cfg.bit1.level0 = 1;
    enc_cfg.bit1.duration1 = kBit1Low;
    enc_cfg.bit1.level1 = 0;
    enc_cfg.flags.msb_first = 1;

    rmt_encoder_handle_t encoder = nullptr;
    err = rmt_new_bytes_encoder(&enc_cfg, &encoder);
    if (err != ESP_OK) {
        rmt_del_channel(chan);
        existing->gpio = -1;
        existing->count = 0;
        return status_from_esp(err);
    }

    err = rmt_enable(chan);
    if (err != ESP_OK) {
        rmt_del_encoder(encoder);
        rmt_del_channel(chan);
        existing->gpio = -1;
        existing->count = 0;
        return status_from_esp(err);
    }

    existing->gpio = gpio;
    existing->count = count;
    existing->channel = chan;
    existing->encoder = encoder;
    existing->enabled = true;
    return Status::Ok;
}

void LedStrip::detach(int gpio) noexcept
{
    Channel* channel = find(gpio);
    if (channel != nullptr) {
        destroy(*channel);
    }
}

void LedStrip::detach_all() noexcept
{
    for (auto& channel : channels_) {
        if (channel.gpio >= 0) {
            destroy(channel);
        }
    }
}

bool LedStrip::attached(int gpio) const noexcept
{
    return find(gpio) != nullptr;
}

Status LedStrip::show(int gpio, std::span<const LedPixel> pixels)
{
    Channel* channel = find(gpio);
    if (channel == nullptr) {
        return Status::NotFound;
    }
    if (pixels.empty() || pixels.size() > kMaxPixels ||
        pixels.size() != channel->count) {
        return Status::InvalidArg;
    }
    ++show_calls_;

    const size_t bytes = pixels.size() * 3u;
    for (size_t i = 0; i < pixels.size(); ++i) {
        staging_[i * 3u + 0u] = pixels[i].g;
        staging_[i * 3u + 1u] = pixels[i].r;
        staging_[i * 3u + 2u] = pixels[i].b;
    }

    rmt_transmit_config_t tx_cfg{};
    tx_cfg.loop_count = 0;
    tx_cfg.flags.eot_level = 0;
    tx_cfg.flags.queue_nonblocking = 0;

    auto chan = static_cast<rmt_channel_handle_t>(channel->channel);
    auto enc = static_cast<rmt_encoder_handle_t>(channel->encoder);
    esp_err_t err = rmt_transmit(chan, enc, staging_, bytes, &tx_cfg);
    if (err != ESP_OK) {
        return status_from_esp(err);
    }
    err = rmt_tx_wait_all_done(chan, kTransmitTimeoutMs);
    if (err != ESP_OK) {
        return status_from_esp(err);
    }

    // WS2812 reset: hold the line low for at least 50 us.
    TickType_t ticks = pdMS_TO_TICKS(1);
    if (ticks == 0) {
        ticks = 1;
    }
    vTaskDelay(ticks);
    return Status::Ok;
}

} // namespace cogitor::hal::esp32
