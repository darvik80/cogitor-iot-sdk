#include "cogitor/app/netbridge_metrics.hpp"

#include <cstddef>
#include <string_view>

namespace cogitor::app {

namespace {

size_t bounded_len(const char* s, size_t max) noexcept
{
    size_t n = 0;
    while (n < max && s[n] != '\0') {
        ++n;
    }
    return n;
}

} // namespace

bool NetbridgeMetrics::write(cogitor::JsonWriter& out) noexcept
{
    net::NetLinkTask& link = bridge_.link();
    const bool ready = bridge_.ready();
    bool ok = out.key("linkReady") && out.boolean(ready) &&
              out.key("linkBaud") && out.u64(link.baud());

    const net::NetLink::WifiUp wifi = link.wifi_up();
    const size_t ssid_len = bounded_len(wifi.ssid, sizeof(wifi.ssid));
    if (ok && ssid_len > 0u) {
        ok = out.key("wifiRssiDbm") && out.i64(wifi.rssi) &&
             out.key("wifiChannel") && out.u64(wifi.channel) &&
             out.key("wifiSsid") && out.string(std::string_view(wifi.ssid, ssid_len));
    }

    netlink::LinkStats stats{};
    if (ok && ready && link.stats(stats) == netlink::Status::Ok) {
        ok = out.key("bridgeHeapFree") && out.u64(stats.heap_free) &&
             out.key("bridgeHeapMin") && out.u64(stats.heap_min_free) &&
             out.key("linkCrcErrors") && out.u64(stats.crc_errors) &&
             out.key("linkOversize") && out.u64(stats.oversize) &&
             out.key("linkRxFrames") && out.u64(stats.frames);
    }
    return ok;
}

} // namespace cogitor::app
