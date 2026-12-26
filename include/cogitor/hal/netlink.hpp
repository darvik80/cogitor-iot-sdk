#pragma once

#include <cstdint>

#include "cogitor/core/result.hpp"
#include "cogitor/hal/system.hpp"

namespace cogitor::hal {

/// Port-owned network link (Wi-Fi station, Ethernet, netif). start() is
/// non-blocking: associating and DHCP take seconds, so callers poll
/// link_up() or use wait_link().
class NetLink {
public:
    virtual ~NetLink() = default;

    /// Brings the interface up and starts associating. Ok means the port
    /// accepted the request, not that the link is usable yet.
    virtual Status start() = 0;
    virtual void stop() noexcept = 0;
    /// True while the link carries an IP address.
    virtual bool link_up() const noexcept = 0;
};

/// Polls the link until it is up. Ok once it is up, Timeout otherwise.
inline Status wait_link(NetLink& link, uint32_t timeout_ms, uint32_t poll_ms = 50)
{
    if (link.link_up()) {
        return Status::Ok;
    }
    const uint32_t step = poll_ms == 0 ? 1u : poll_ms;
    const uint32_t deadline = now_ms() + timeout_ms;
    while (static_cast<int32_t>(now_ms() - deadline) < 0) {
        delay_ms(step);
        if (link.link_up()) {
            return Status::Ok;
        }
    }
    return Status::Timeout;
}

} // namespace cogitor::hal
