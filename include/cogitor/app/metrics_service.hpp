#pragma once

#include <cstddef>
#include <cstdint>

#include "cogitor/app/service.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/hal/metrics.hpp"
#include "cogitor/iot/session.hpp"

namespace cogitor::app {

struct MetricsServiceOptions {
    using UptimeFn = uint64_t (*)() noexcept;

    uint32_t interval_ms = 30000; ///< 0 publishes only through report().
    UptimeFn uptime = nullptr;    ///< Seconds since boot; nullptr: hal::uptime_s
};

struct MetricsServiceStats {
    uint32_t frames_sent = 0;
    uint32_t frames_dropped = 0;
};

/// Publishes one telemetry frame per period: uptime plus every registered
/// hal::MetricsSource. Sources are not owned and must outlive the service.
class MetricsService final : public Service {
public:
    static constexpr uint8_t kMaxSources = 8;
    static constexpr size_t kJsonBytes = 640;

    MetricsService(iot::Session& session, Loop& loop,
                   const MetricsServiceOptions& opts = {}) noexcept;

    const char* name() const noexcept override { return "metrics"; }
    bool init() noexcept override;
    bool start() noexcept override;
    void stop() noexcept override;
    bool healthy() const noexcept override;

    Status add_source(hal::MetricsSource& source) noexcept;

    /// Builds and publishes one frame now; Closed while the session is offline.
    Status report() noexcept;

    const MetricsServiceStats& stats() const noexcept { return stats_; }

private:
    void on_tick() noexcept;
    uint64_t uptime_seconds() const noexcept;

    iot::Session& session_;
    Loop& loop_;
    MetricsServiceOptions opts_;
    hal::MetricsSource* sources_[kMaxSources] = {};
    uint8_t source_count_ = 0;
    TimerId timer_id_ = 0;
    MetricsServiceStats stats_{};
    bool started_ = false;
    char buf_[kJsonBytes] = {};
};

} // namespace cogitor::app
