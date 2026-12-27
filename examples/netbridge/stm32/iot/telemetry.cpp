#include "iot/telemetry.hpp"

namespace cogitor_example {

bool TelemetrySource::write(cogitor::JsonWriter& out) noexcept
{
    Telemetry t;
    if (provider_ == nullptr || !provider_(t)) {
        return false;
    }

    bool ok = out.key("freeHeap") && out.u64(t.heap_free) &&
              out.key("minFreeHeap") && out.u64(t.heap_min_free) &&
              out.key("totalDram") && out.u64(t.dram_total) &&
              out.key("freeDram") && out.u64(t.dram_free) &&
              out.key("minFreeDram") && out.u64(t.dram_min_free) &&
              out.key("ccmTotalBytes") && out.u64(t.ccm_total) &&
              out.key("ccmUsedBytes") && out.u64(t.ccm_used) &&
              out.key("storageTotalBytes") && out.u64(t.flash_total) &&
              out.key("storageUsedBytes") && out.u64(t.flash_used) &&
              out.key("linkReady") && out.boolean(t.link_ready) &&
              out.key("linkBaud") && out.u64(t.link_baud) &&
              out.key("linkRxFrames") && out.u64(t.link_rx_frames) &&
              out.key("linkTxFrames") && out.u64(t.link_tx_frames) &&
              out.key("linkCrcErrors") && out.u64(t.link_crc_errors) &&
              out.key("linkOversize") && out.u64(t.link_oversize);

    if (!ok || !t.wifi_associated) {
        return ok;
    }

    ok = out.key("wifiConnected") && out.boolean(true) &&
         out.key("wifiRssi") && out.i64(t.wifi_rssi) &&
         out.key("wifiChannel") && out.u64(t.wifi_channel);
    if (!t.wifi_ssid.empty()) {
        ok = ok && out.key("wifiSsid") && out.string(t.wifi_ssid);
    }
    if (!t.wifi_ip.empty()) {
        ok = ok && out.key("wifiIp") && out.string(t.wifi_ip);
    }
    return ok;
}

} // namespace cogitor_example
