#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "cogitor/app/service.hpp"
#include "cogitor/core/config.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/hal/led_strip.hpp"
#include "cogitor/iot/session.hpp"

namespace cogitor::garland {

using hal::LedPixel;

struct LedStripInfo {
    int gpio = -1;
    uint16_t count = 0;
    uint8_t brightness = 0;
};

struct LedStripServiceOptions {
    uint8_t default_brightness = COGITOR_LED_DEFAULT_BRIGHTNESS;
};

/// Multiple WS2812 strips over hal::LedStrip with RPC control.
class LedStripService final : public app::Service {
public:
    static constexpr size_t kMaxStrips =
        COGITOR_LED_MAX_STRIPS > 0 ? COGITOR_LED_MAX_STRIPS : 1;
    static constexpr size_t kMaxPixels =
        COGITOR_LED_MAX_PIXELS > 0 ? COGITOR_LED_MAX_PIXELS : 1;

    static const char* manifest_json() noexcept;

    LedStripService(hal::LedStrip& hw, iot::Session& session,
                    const LedStripServiceOptions& opts = {}) noexcept;
    ~LedStripService() override;

    const char* name() const noexcept override { return "led"; }
    bool init() noexcept override;
    bool start() noexcept override;
    void stop() noexcept override;
    bool healthy() const noexcept override;

    /// Creates or replaces a strip on `gpio`. brightness 0 selects the default.
    Status attach(int gpio, uint16_t count, uint8_t brightness = 0) noexcept;
    bool detach(int gpio) noexcept;
    void detach_all() noexcept;

    bool attached(int gpio) const noexcept;
    uint16_t led_count(int gpio) const noexcept;
    uint8_t brightness(int gpio) const noexcept;
    uint8_t strip_count() const noexcept;
    uint8_t list(LedStripInfo* out, uint8_t max) const noexcept;

    bool set_brightness(int gpio, uint8_t brightness) noexcept;
    bool set_pixel(int gpio, uint16_t index, uint8_t r, uint8_t g, uint8_t b) noexcept;
    bool set_range(int gpio, uint16_t offset, uint16_t length, uint8_t r, uint8_t g,
                   uint8_t b) noexcept;
    bool fill(int gpio, uint8_t r, uint8_t g, uint8_t b) noexcept;
    bool clear(int gpio) noexcept;
    bool refresh(int gpio) noexcept;

    bool started() const noexcept { return started_; }

private:
    struct Entry {
        int gpio = -1;
        uint16_t count = 0;
        uint8_t brightness = 0;
        LedPixel pixels[kMaxPixels]{};
    };

    Entry* find(int gpio) noexcept;
    const Entry* find(int gpio) const noexcept;
    Entry* alloc_slot() noexcept;
    void destroy_strip(Entry& entry) noexcept;
    bool refresh_entry(Entry& entry) noexcept;
    Status show_pixels(int gpio, std::span<const LedPixel> pixels) noexcept;

    bool register_rpcs() noexcept;
    int rpc_attach(std::string_view params, JsonWriter& resp) noexcept;
    int rpc_detach(std::string_view params, JsonWriter& resp) noexcept;
    int rpc_list(std::string_view params, JsonWriter& resp) noexcept;
    int rpc_set_led(std::string_view params, JsonWriter& resp) noexcept;

    hal::LedStrip& hw_;
    iot::Session& session_;
    LedStripServiceOptions opts_;

    Entry entries_[kMaxStrips]{};
    LedPixel frame_[kMaxPixels]{};

    bool initialized_ = false;
    bool started_ = false;
    bool rpc_attach_done_ = false;
    bool rpc_detach_done_ = false;
    bool rpc_list_done_ = false;
    bool rpc_set_led_done_ = false;
};

} // namespace cogitor::garland
