#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"

namespace cogitor_example {

/// What the status page shows. Filled by the application from the services it
/// owns, so the renderer needs no service, no port header and no board: the same
/// code runs on a desktop in the test suite.
struct NodeStatus {
    std::string_view fw_version;
    std::string_view platform_host;
    std::string_view product_id;
    std::string_view device_id;
    std::string_view ssid;      ///< Wi-Fi name as the bridge reports it.
    std::string_view ip;        ///< This node's address, empty before DHCP.
    std::string_view iot_last_error;  ///< Last failed connect, empty when it never failed.
    uint32_t link_baud = 0;     ///< Negotiated netlink rate, bit/s.
    uint32_t uptime_s = 0;
    uint32_t heap_free = 0;
    int32_t rssi = 0;           ///< dBm; 0 when not associated.
    uint32_t channel = 0;
    uint32_t iot_connects = 0;
    uint32_t iot_reconnects = 0;
    uint32_t iot_connect_failures = 0;
    uint32_t metrics_sent = 0;
    bool link_ready = false;    ///< Netlink handshake with the bridge completed.
    bool wifi_associated = false;
    bool net_up = false;
    bool iot_online = false;
    bool iot_tls = false;       ///< The platform session is a TLS session.
    bool ntp_synced = false;
    bool led_on = false;
};

/// Bytes of JSON describing one snapshot. Content-Type is application/json.
///
/// NoMem (which the caller turns into a 500) instead of a truncated body: a
/// half-written object is worse for the page than an error, and it would be
/// indistinguishable from a legitimate short answer.
cogitor::Result<std::size_t> render_status(const NodeStatus& st,
                                           std::span<char> out) noexcept;

/// Self-contained page: no framework, no external asset, one fetch loop.
std::string_view index_html() noexcept;

} // namespace cogitor_example
