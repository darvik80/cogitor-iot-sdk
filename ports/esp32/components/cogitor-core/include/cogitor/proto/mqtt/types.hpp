#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace cogitor::mqtt {

enum class QoS : uint8_t { AtMostOnce = 0, AtLeastOnce = 1 };

enum class Status : uint8_t {
    Ok = 0,
    Timeout,
    ConnectionLost,
    ProtocolError,
    Rejected,
    Busy,
    InvalidArg,
    NoMem,
    IoError,
};

struct ConnectConfig {
    std::string_view client_id;
    std::string_view username;
    std::string_view password;
    uint16_t keep_alive_s = 60;
    bool clean_start = true;
    std::string_view will_topic;
    std::string_view will_payload;
    QoS will_qos = QoS::AtLeastOnce;
    bool will_retain = true;
};

struct Subscription {
    std::string_view filter;
    QoS qos = QoS::AtLeastOnce;
};

/// Outbound PUBLISH: topic and payload are borrowed for the duration of publish().
struct Publish {
    std::string_view topic;
    std::span<const uint8_t> payload;
    QoS qos = QoS::AtLeastOnce;
    bool retain = false;
};

/// Inbound PUBLISH view, valid only inside the on_publish callback.
struct PublishView {
    std::string_view topic;
    std::span<const uint8_t> payload;
    QoS qos = QoS::AtMostOnce;
    bool retain = false;
};

} // namespace cogitor::mqtt
