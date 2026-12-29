#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/core/fixed_string.hpp"
#include "cogitor/iot/channel.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/transport.hpp"
#include "cogitor/proto/mqtt/client.hpp"

namespace cogitor::iot {

struct MqttTransportOptions {
    using ClockFn = uint32_t (*)() noexcept;

    uint32_t connect_timeout_ms = 5000;
    uint32_t reconnect_min_ms = 2000;
    uint32_t reconnect_max_ms = 60000;
    ClockFn clock = nullptr; ///< Monotonic ms for reconnect backoff; nullptr: hal::now_ms
};

/// Cogitor IoT protocol v1 over MQTT: channel <-> topic mapping and session wiring
/// on top of the transport-agnostic MQTT client.
class MqttTransport final : public Transport {
public:
    MqttTransport(mqtt::Client& client, const DeviceConfig& cfg,
                  const MqttTransportOptions& opts = {}) noexcept;

    const char* name() const noexcept override { return "mqtt"; }
    Status start() override;
    void stop() noexcept override;
    bool connected() const noexcept override;
    Status send(Channel ch, std::string_view json,
                QoS qos = QoS::AtLeastOnce, bool retain = false) override;

    /// Drives receive, keepalive and reconnect. timeout_ms == 0 polls without waiting.
    void poll(uint32_t timeout_ms = 0) noexcept override;

    /// Maps a native protocol v1 topic (short v1/me/..., legacy v1/..., or full
    /// iot/v1/<product>/<device>/down/...) to a downlink channel.
    static bool classify(std::string_view topic, Channel& out) noexcept;

private:
    Status prepare() noexcept;
    Status connect_once() noexcept;
    void schedule_reconnect(uint32_t now) noexcept;
    void handle_link_lost() noexcept;
    bool build_uplink_topic(Channel ch, char* dst, size_t cap, size_t& len) const noexcept;
    bool topic_matches_device(std::string_view topic) const noexcept;
    void on_client_publish(const mqtt::PublishView& msg) noexcept;
    uint32_t now_ms() const noexcept;

    mqtt::Client& client_;
    DeviceConfig cfg_;
    MqttTransportOptions opts_;
    MqttTransportOptions::ClockFn clock_ = nullptr;

    FixedString<256> client_id_{};
    char status_topic_[COGITOR_MQTT_TOPIC_MAX] = {};
    size_t status_topic_len_ = 0;
    char full_down_filter_[COGITOR_MQTT_TOPIC_MAX] = {};
    size_t full_down_filter_len_ = 0;

    bool started_ = false;
    bool connected_ = false;
    bool prepared_ = false;
    bool reconnect_delay_armed_ = false;
    uint32_t reconnect_delay_ms_ = 2000;
    uint32_t next_reconnect_at_ms_ = 0;
};

} // namespace cogitor::iot
