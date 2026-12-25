#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/app/iot_service.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/hal/system.hpp"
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
          iot_(session_, loop)
    {
    }

    bool setup() noexcept
    {
        if (session_.register_rpc(
                "ping", cogitor::bind<&NetbridgeExampleApp::on_ping>(this)) !=
            cogitor::Status::Ok) {
            return false;
        }
        telemetry_timer_ = loop_.add_timer(
            kTelemetryPeriodMs, true,
            cogitor::bind<&NetbridgeExampleApp::on_telemetry>(this));
        return telemetry_timer_ != 0;
    }

    cogitor::app::IotService& iot() noexcept { return iot_; }
    cogitor::iot::Session& session() noexcept { return session_; }

private:
    static constexpr uint32_t kTelemetryPeriodMs = 30000;

    int on_ping(std::string_view, cogitor::JsonWriter& resp) noexcept
    {
        const bool ok = resp.begin_object() && resp.key("pong") &&
                        resp.boolean(true) && resp.end_object();
        return ok ? 0 : 1;
    }

    void on_telemetry() noexcept
    {
        if (!iot_.online()) {
            return;
        }
        char buf[64] = {};
        cogitor::JsonWriter writer(std::span<char>(buf, sizeof(buf)));
        const bool shaped = writer.begin_object() && writer.key("uptime_ms") &&
                            writer.u64(cogitor::hal::now_ms()) && writer.end_object();
        const cogitor::Result<size_t> finished = writer.finish();
        if (shaped && finished) {
            (void)session_.telemetry(
                std::string_view(buf, finished.value()));
        }
    }

    cogitor::Loop& loop_;
    cogitor::mqtt::Client client_;
    cogitor::iot::MqttTransport transport_;
    cogitor::iot::Session session_;
    cogitor::app::IotService iot_;
    cogitor::TimerId telemetry_timer_ = 0;
};

} // namespace cogitor_example
