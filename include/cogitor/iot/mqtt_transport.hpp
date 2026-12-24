#pragma once

#include <string_view>

#include "cogitor/iot/channel.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/transport.hpp"
#include "cogitor/proto/mqtt/client.hpp"

namespace cogitor::iot {

/// Cogitor IoT protocol v1 over MQTT: channel <-> topic mapping and session wiring
/// on top of the transport-agnostic MQTT client.
class MqttTransport final : public Transport {
public:
    MqttTransport(mqtt::Client& client, const DeviceConfig& cfg) noexcept;

    const char* name() const noexcept override { return "mqtt"; }
    Status start() override;
    void stop() noexcept override;
    bool connected() const noexcept override;
    Status send(Channel ch, std::string_view json,
                QoS qos = QoS::AtLeastOnce, bool retain = false) override;

private:
    mqtt::Client& client_;
    DeviceConfig cfg_;
};

} // namespace cogitor::iot
