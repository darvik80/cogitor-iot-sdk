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
    uint32_t heap_free = 0;       ///< What `pvPortMalloc()` can serve right now.
    uint32_t heap_min_free = 0;   ///< Lowest free bytes that pool ever had.
    uint32_t dram_total = 0;      ///< User SRAM of the part, all banks.
    uint32_t dram_free = 0;       ///< RAM no owner in this image claims.
    uint32_t dram_min_free = 0;   ///< Lowest `dram_free` ever sampled.
    uint32_t ccm_total = 0;       ///< DTCM size; the ccm* pair is separate because
    uint32_t ccm_used = 0;        ///<     DMA cannot reach that region.
    uint32_t flash_total = 0;     ///< Internal flash array, bytes - not RAM.
    uint32_t flash_used = 0;      ///< What this image occupies of it.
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

/// Device metrics for `app::MetricsService`: the memory picture (what the allocator
/// can serve and what the part has), the netlink state, and the radio report the
/// bridge last sent. Key names follow the platform's metric schema (`freeHeap`,
/// `totalDram`, `wifiRssi`, ...) so the dashboard built for the ESP32 example or for
/// stm32-appcore reads this node too.
class TelemetrySource final : public cogitor::hal::MetricsSource {
public:
    explicit TelemetrySource(TelemetryProvider provider) noexcept
        : provider_(provider)
    {
    }

    /// Memory and link fields always; the Wi-Fi block only after an association,
    /// and within it `wifiIp`/`wifiSsid` only when the value is actually known.
    /// The link counters are kept while the link is down too: a line that never
    /// completes its handshake is exactly when their growth is the whole story.
    bool write(cogitor::JsonWriter& out) noexcept override;

private:
    TelemetryProvider provider_;
};

} // namespace cogitor_example
