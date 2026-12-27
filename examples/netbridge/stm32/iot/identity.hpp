#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"

namespace cogitor_example {

/// The stable part of what the node is: silicon, link wiring, what the uplink is
/// secured with. Everything that moves lives in the telemetry frame instead, and
/// `firmwareVersion`/`otaModule` are published by the session itself.
struct Identity {
    std::string_view mcu;
    std::string_view netlink;   ///< How the bridge is wired: "spi2" or "usart3".
    uint32_t core_hz = 0;       ///< SYSCLK the board layer actually runs at.
    uint32_t http_port = 0;     ///< Port the status page listens on.
    bool tls = false;           ///< The uplink cannot be plaintext on this port.
};

/// Reported attributes as one JSON object. NoMem rather than a truncated object:
/// a partial document would replace the node's whole reported attribute set with
/// garbage on the platform side.
cogitor::Result<std::size_t> render_identity(const Identity& id,
                                             std::span<char> out) noexcept;

} // namespace cogitor_example
