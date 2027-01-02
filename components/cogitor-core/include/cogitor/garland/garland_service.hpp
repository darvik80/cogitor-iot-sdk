#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "cogitor/app/service.hpp"
#include "cogitor/core/config.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/extensions/extension_service.hpp"
#include "cogitor/garland/config.hpp"
#include "cogitor/garland/led_strip_service.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/iot/session.hpp"

namespace cogitor::garland {

struct GarlandServiceOptions {
    using MinuteFn = int (*)() noexcept;

    const char* storage_key = "garland_cfg";
    MinuteFn minute_of_day = nullptr;  ///< nullptr: (hal::now_ms()/60000) % 1440
};

/// On-device LED garland engine. Persists its config, schedules frames on Loop
/// and drives LedStripService.
class GarlandService final : public app::Service {
public:
    static constexpr size_t kMaxStrips = kMaxConfigStrips;
    static constexpr size_t kMaxCmd =
        COGITOR_GARLAND_MAX_CMD > 0 ? COGITOR_GARLAND_MAX_CMD : 1;
    static constexpr size_t kConfigMax = COGITOR_GARLAND_CONFIG_MAX;

    static const char* manifest_json() noexcept;

    /// The engine as the console drives it: the builtin `garland` extension, whose card is the effect
    /// panel. Its config is the engine's own JSON, so every field the console shows is a field
    /// set_config accepts and persists — strips, mode, effect, timing, brightness, windows. Depends on
    /// the `led` card, which owns the strips underneath. Hand it to
    /// extensions::ExtensionService::add().
    extensions::ExtensionDef extension_def() noexcept;

    GarlandService(LedStripService& leds, iot::Session& session,
                   hal::Storage& storage, Loop& loop,
                   const GarlandServiceOptions& opts = {}) noexcept;
    ~GarlandService() override;

    const char* name() const noexcept override { return "garland"; }
    bool init() noexcept override;
    bool start() noexcept override;
    void stop() noexcept override;
    bool healthy() const noexcept override;

    bool started() const noexcept { return started_; }
    const Config& config() const noexcept { return cfg_; }
    int frame() const noexcept { return frame_; }
    TimerId timer_id() const noexcept { return timer_id_; }

    Result<size_t> config_json(std::span<char> out) const noexcept;
    Status set_config(std::string_view json) noexcept;

    /// Renders one frame immediately (scheduling windows and auto cycle apply).
    void paint() noexcept;

private:
    void load_config() noexcept;
    Status save_config() const noexcept;
    void attach_strips() noexcept;
    void reschedule() noexcept;
    void on_tick() noexcept;
    int current_minute() const noexcept;

    bool register_rpcs() noexcept;
    int rpc_get(std::string_view params, JsonWriter& resp) noexcept;
    int rpc_set(std::string_view params, JsonWriter& resp) noexcept;

    static const char* ext_manifest(void* ctx) noexcept;
    static bool ext_write_config(void* ctx, JsonWriter& out) noexcept;
    static Status ext_set_config(void* ctx, std::string_view config_json) noexcept;
    static bool ext_start(void* ctx) noexcept;
    static bool ext_stop(void* ctx) noexcept;
    static bool ext_running(void* ctx) noexcept;

    LedStripService& leds_;
    iot::Session& session_;
    hal::Storage& storage_;
    Loop& loop_;
    GarlandServiceOptions opts_;

    Config cfg_{};
    int frame_ = 0;
    TimerId timer_id_ = 0;
    bool initialized_ = false;
    bool started_ = false;
    bool rpc_get_done_ = false;
    bool rpc_set_done_ = false;
    mutable char config_buf_[kConfigMax]{};
};

} // namespace cogitor::garland
