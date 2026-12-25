#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/iot/channel.hpp"

namespace cogitor::iot {

enum class QoS : uint8_t { AtMostOnce = 0, AtLeastOnce = 1 };

/// Device <-> platform transport strategy. Exactly one is active.
/// Callbacks fire on the Loop thread; payload views are valid during the call.
class Transport {
public:
    virtual ~Transport() = default;

    virtual const char* name() const noexcept = 0;
    virtual Status start() = 0;
    virtual void stop() noexcept = 0;
    virtual bool connected() const noexcept = 0;

    virtual Status send(Channel ch, std::string_view json,
                        QoS qos = QoS::AtLeastOnce, bool retain = false) = 0;

    /// Drives transport I/O, keepalive and reconnect. timeout_ms == 0 polls only.
    virtual void poll(uint32_t timeout_ms = 0) noexcept { (void)timeout_ms; }

    function_ref<void()> on_connected{};
    function_ref<void()> on_disconnected{};
    function_ref<void(Channel, std::string_view)> on_message{};
};

} // namespace cogitor::iot
