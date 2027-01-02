#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "cogitor/app/service.hpp"
#include "cogitor/core/config.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/extensions/extension_service.hpp"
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

    /// The strip driver as the console drives it: the builtin `led` extension, whose card is a panel
    /// for one strip. Its properties are the controls — point at a `gpio`, give it `count` pixels and
    /// a `brightness`, pick a `color`, then name the `action` to run (attach, fill, clear, detach).
    /// `action` is momentary and reads back as `none`; the rest of the fields echo the strip as it
    /// really is, so a reload shows what the RPCs did too. Hand it to
    /// extensions::ExtensionService::add(); start/stop are the service lifecycle, and stopping takes
    /// every strip down.
    extensions::ExtensionDef extension_def() noexcept;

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

    static const char* ext_manifest(void* ctx) noexcept;
    static bool ext_write_config(void* ctx, JsonWriter& out) noexcept;
    static Status ext_set_config(void* ctx, std::string_view config_json) noexcept;
    static bool ext_start(void* ctx) noexcept;
    static bool ext_stop(void* ctx) noexcept;
    static bool ext_running(void* ctx) noexcept;

    hal::LedStrip& hw_;
    iot::Session& session_;
    LedStripServiceOptions opts_;

    Entry entries_[kMaxStrips]{};
    LedPixel frame_[kMaxPixels]{};

    /// Where the extension card points: the strip the panel edits and what was last asked of it.
    /// These are the form's initial values before a strip is attached, so they are the manifest
    /// defaults the console seeds the panel with.
    int panel_gpio_ = 8;
    uint16_t panel_count_ = 8;
    uint8_t panel_brightness_ = COGITOR_LED_DEFAULT_BRIGHTNESS;
    char panel_color_[7] = "ff8800";

    bool initialized_ = false;
    bool started_ = false;
    bool rpc_attach_done_ = false;
    bool rpc_detach_done_ = false;
    bool rpc_list_done_ = false;
    bool rpc_set_led_done_ = false;
};

} // namespace cogitor::garland
