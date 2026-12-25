#pragma once

#include <cstdint>

#include "cogitor/app/service.hpp"
#include "esp_netif.h"
#include "net/net_link_task.h"

namespace cogitor::app {

struct NetbridgeEsp32Options {
    uint32_t task_priority = 20;
    uint32_t stack_bytes = 5120;
    bool set_default_netif = true;
};

/// Runs netbridge as a Service and makes its esp_netif the default interface,
/// so hal::net_up/net_ip and the socket adapters use the bridged link.
class NetbridgeEsp32 final : public Service {
public:
    explicit NetbridgeEsp32(const NetbridgeEsp32Options& opts = {}) noexcept;

    const char* name() const noexcept override { return "netbridge"; }
    bool init() noexcept override;
    bool start() noexcept override;
    void stop() noexcept override;
    bool healthy() const noexcept override;

    net::NetLinkTask& link() noexcept { return link_; }
    const net::NetLinkTask& link() const noexcept { return link_; }

    esp_netif_t* netif() const noexcept { return link_.netif(); }
    bool ready() const noexcept { return started_ && link_.ready(); }
    uint32_t baud() const noexcept { return link_.baud(); }

    netlink::Status configure_wifi(const char* ssid, const char* pass,
                                   bool save = false) noexcept;
    netlink::Status connect_wifi() noexcept;
    netlink::Status disconnect_wifi() noexcept;

private:
    NetbridgeEsp32Options opts_;
    net::NetLinkTask link_;
    esp_netif_t* previous_default_ = nullptr;
    bool started_ = false;
};

} // namespace cogitor::app
