#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/app/iot_service.hpp"
#include "cogitor/app/metrics_service.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/mqtt_transport.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/proto/mqtt/client.hpp"

namespace cogitor_example {

/// Shared business glue for the ESP32 and STM32 netbridge examples.
class NetbridgeExampleApp {
public:
    NetbridgeExampleApp(cogitor::Loop& loop, cogitor::hal::Stream& stream,
                        const cogitor::iot::DeviceConfig& cfg,
                        cogitor::hal::Storage& storage) noexcept
        : loop_(loop),
          client_(stream),
          transport_(client_, cfg),
          session_(transport_, cfg, storage),
          iot_(session_, loop),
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

    cogitor::Loop& loop_;
    cogitor::mqtt::Client client_;
    cogitor::iot::MqttTransport transport_;
    cogitor::iot::Session session_;
    cogitor::app::IotService iot_;
    cogitor::app::MetricsService metrics_;
};

} // namespace cogitor_example
