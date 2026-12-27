#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/core/json.hpp"
#include "cogitor/hal/metrics.hpp"

namespace cogitor_example {

/// What the node knows about itself when a telemetry frame is built. Plain data
/// filled by the application from the services it owns, so the source needs no
/// service, no port header and no board - the same frame is rendered in the
/// desktop test suite.
struct Telemetry {
    uint32_t heap_free = 0;
    uint32_t heap_min_free = 0;
    uint32_t heap_total = 0;
    std::string_view wifi_ssid;   ///< Empty while the bridge has no association.
    std::string_view wifi_ip;     ///< Empty before DHCP.
    int32_t wifi_rssi = 0;        ///< dBm, meaningful only when associated.
    uint32_t wifi_channel = 0;
    uint32_t link_baud = 0;       ///< Negotiated netlink rate, bit/s.
    uint32_t link_rx_frames = 0;  ///< Netlink counters, cumulative since boot.
    uint32_t link_tx_frames = 0;
    uint32_t link_crc_errors = 0;
    uint32_t link_oversize = 0;
    bool link_ready = false;      ///< Netlink handshake with the bridge completed.
    bool wifi_associated = false;
};

/// Fills one snapshot; false means the node has nothing to report this cycle.
using TelemetryProvider = bool (*)(Telemetry&) noexcept;

/// Device metrics for `app::MetricsService`: heap watermarks from the FreeRTOS
/// heap, the netlink state, and the radio report the bridge last sent. Key names
/// follow the platform's metric schema (`freeHeap`, `wifiRssi`, ...) so a
/// dashboard built for one example reads the other.
class TelemetrySource final : public cogitor::hal::MetricsSource {
public:
    explicit TelemetrySource(TelemetryProvider provider) noexcept
        : provider_(provider)
    {
    }

    /// Heap and link fields always; the Wi-Fi block only after an association,
    /// and within it `wifiIp`/`wifiSsid` only when the value is actually known.
    /// The link counters are kept while the link is down too: a line that never
    /// completes its handshake is exactly when their growth is the whole story.
    bool write(cogitor::JsonWriter& out) noexcept override;

private:
    TelemetryProvider provider_;
};

} // namespace cogitor_example
