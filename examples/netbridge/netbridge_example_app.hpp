#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/app/iot_service.hpp"
#include "cogitor/app/metrics_service.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/iot/transport.hpp"

namespace cogitor_example {

/// Shared business glue for the ESP32 and STM32 netbridge examples. The caller
/// owns the transport (MqttTransport over hal::Stream or CoapTransport over
/// hal::Datagram), so both transports drive the same session and metrics.
class NetbridgeExampleApp {
public:
    NetbridgeExampleApp(cogitor::iot::Transport& transport, cogitor::Loop& loop,
                        const cogitor::iot::DeviceConfig& cfg,
                        cogitor::hal::Storage& storage,
                        const cogitor::app::IotServiceOptions& iot_opts = {}) noexcept
        : session_(transport, cfg, storage), iot_(session_, loop, iot_opts),
          metrics_(session_, loop)
    {
    }

    bool setup() noexcept
    {
        return session_.register_rpc(
                   "ping", cogitor::bind<&NetbridgeExampleApp::on_ping>(this)) ==
               cogitor::Status::Ok;
    }

    cogitor::app::IotService& iot() noexcept { return iot_; }
    cogitor::app::MetricsService& metrics() noexcept { return metrics_; }
    cogitor::iot::Session& session() noexcept { return session_; }

private:
    int on_ping(std::string_view, cogitor::JsonWriter& resp) noexcept
    {
        const bool ok = resp.begin_object() && resp.key("pong") &&
                        resp.boolean(true) && resp.end_object();
        return ok ? 0 : 1;
    }

    cogitor::iot::Session session_;
    cogitor::app::IotService iot_;
    cogitor::app::MetricsService metrics_;
};

} // namespace cogitor_example
