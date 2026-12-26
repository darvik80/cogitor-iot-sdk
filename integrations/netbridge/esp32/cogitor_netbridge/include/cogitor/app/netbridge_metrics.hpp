#pragma once

#include "cogitor/app/netbridge_esp32.hpp"
#include "cogitor/hal/metrics.hpp"

namespace cogitor::app {

/// Bridge-side metrics: Wi-Fi association and link counters reported by the
/// netlink peer (ESP32-C3 or BW16).
class NetbridgeMetrics final : public hal::MetricsSource {
public:
    explicit NetbridgeMetrics(NetbridgeEsp32& bridge) noexcept : bridge_(bridge) {}

    /// linkReady and linkBaud always; wifiRssiDbm, wifiChannel and wifiSsid after
    /// the first association; bridge and link counters from the peer's Stats reply.
    /// The Stats request is a queued netlink control call, so this blocks until the
    /// bridge answers (or the netlink control timeout expires).
    bool write(cogitor::JsonWriter& out) noexcept override;

private:
    NetbridgeEsp32& bridge_;
};

} // namespace cogitor::app
