#include "cogitor/iot/mqtt_transport.hpp"

#include <cstring>

#include "cogitor/core/config.hpp"
#include "cogitor/hal/system.hpp"

namespace cogitor::iot {

namespace {

constexpr std::string_view kLwtPayload = "{\"online\":false,\"ts\":0,\"reason\":\"lwt\"}";

struct DownlinkDef {
    std::string_view suffix;
    Channel channel;
};

constexpr DownlinkDef kShortDownlinks[] = {
    {"a/res", Channel::AttrResponse},
    {"a/upd", Channel::AttrUpdate},
    {"r/req", Channel::RpcRequest},
    {"r/cres", Channel::RpcClientResponse},
    {"n/res", Channel::NtpResponse},
    {"o/upd", Channel::OtaUpdate},
    {"o/can", Channel::OtaCancel},
};

constexpr DownlinkDef kFullDownlinks[] = {
    {"attributes/response", Channel::AttrResponse},
    {"attributes/update", Channel::AttrUpdate},
    {"rpc/request", Channel::RpcRequest},
    {"rpc/response", Channel::RpcClientResponse},
    {"ntp/response", Channel::NtpResponse},
    {"ota/update", Channel::OtaUpdate},
    {"ota/cancel", Channel::OtaCancel},
};

constexpr std::string_view kShortSubscribe[] = {
    "v1/me/a/res",
    "v1/me/a/upd",
    "v1/me/r/req",
    "v1/me/r/cres",
    "v1/me/n/res",
    "v1/me/o/upd",
    "v1/me/o/can",
};

constexpr std::string_view full_uplink_suffix(Channel ch) noexcept
{
    switch (ch) {
    case Channel::Status:           return "status";
    case Channel::Telemetry:        return "telemetry/data";
    case Channel::Events:           return "events/post";
    case Channel::AttrReport:       return "attributes/report";
    case Channel::AttrRequest:      return "attributes/request";
    case Channel::RpcResponse:      return "rpc/response";
    case Channel::RpcClientRequest: return "rpc/request";
    case Channel::NtpRequest:       return "ntp/request";
    case Channel::OtaVersion:       return "ota/version";
    case Channel::OtaQuery:         return "ota/query";
    case Channel::OtaProgress:      return "ota/progress";
    case Channel::Logs:             return "logs/report";
    default:                        return {};
    }
}

constexpr bool time_reached(uint32_t now, uint32_t deadline) noexcept
{
    return static_cast<int32_t>(now - deadline) >= 0;
}

bool append_bytes(char* dst, size_t cap, size_t& len, std::string_view s) noexcept
{
    if (s.size() > cap - len) {
        return false;
    }
    if (!s.empty()) {
        std::memcpy(dst + len, s.data(), s.size());
    }
    len += s.size();
    return true;
}

Status map_mqtt(mqtt::Status st) noexcept
{
    switch (st) {
    case mqtt::Status::Ok:             return Status::Ok;
    case mqtt::Status::Timeout:        return Status::Timeout;
    case mqtt::Status::ConnectionLost: return Status::Closed;
    case mqtt::Status::ProtocolError:  return Status::IoError;
    case mqtt::Status::Rejected:       return Status::IoError;
    case mqtt::Status::Busy:           return Status::Busy;
    case mqtt::Status::InvalidArg:     return Status::InvalidArg;
    case mqtt::Status::NoMem:          return Status::NoMem;
    case mqtt::Status::IoError:        return Status::IoError;
    }
    return Status::IoError;
}

} // namespace

MqttTransport::MqttTransport(mqtt::Client& client, const DeviceConfig& cfg,
                             const MqttTransportOptions& opts) noexcept
    : client_(client), cfg_(cfg), opts_(opts)
{
    client_.on_publish(cogitor::bind<&MqttTransport::on_client_publish>(this));
}

uint32_t MqttTransport::now_ms() const noexcept
{
    return clock_ != nullptr ? clock_() : hal::now_ms();
}

Status MqttTransport::prepare() noexcept
{
    if (cfg_.host.empty() || cfg_.port == 0u || cfg_.product_id.empty() ||
        cfg_.device_id.empty() || cfg_.access_token.empty()) {
        return Status::InvalidArg;
    }
    const size_t id_len = cfg_.product_id.size() + 1u + cfg_.device_id.size();
    if (id_len > client_id_.capacity) {
        return Status::InvalidArg;
    }
    char id_buf[FixedString<256>::capacity];
    size_t pos = 0;
    if (!append_bytes(id_buf, sizeof(id_buf), pos, cfg_.product_id) ||
        !append_bytes(id_buf, sizeof(id_buf), pos, ".") ||
        !append_bytes(id_buf, sizeof(id_buf), pos, cfg_.device_id) ||
        !client_id_.assign(std::string_view(id_buf, pos))) {
        return Status::InvalidArg;
    }

    status_topic_len_ = 0;
    full_down_filter_len_ = 0;
    if (cfg_.style == TopicStyle::Short) {
        if (!append_bytes(status_topic_, sizeof(status_topic_), status_topic_len_,
                          "v1/me/") ||
            !append_bytes(status_topic_, sizeof(status_topic_), status_topic_len_,
                          channelPath(Channel::Status))) {
            return Status::NoMem;
        }
    } else {
        if (!append_bytes(status_topic_, sizeof(status_topic_), status_topic_len_,
                          "iot/v1/") ||
            !append_bytes(status_topic_, sizeof(status_topic_), status_topic_len_,
                          cfg_.product_id) ||
            !append_bytes(status_topic_, sizeof(status_topic_), status_topic_len_, "/") ||
            !append_bytes(status_topic_, sizeof(status_topic_), status_topic_len_,
                          cfg_.device_id) ||
            !append_bytes(status_topic_, sizeof(status_topic_), status_topic_len_,
                          "/up/status")) {
            return Status::NoMem;
        }
    }
    if (!append_bytes(full_down_filter_, sizeof(full_down_filter_), full_down_filter_len_,
                      "iot/v1/") ||
        !append_bytes(full_down_filter_, sizeof(full_down_filter_), full_down_filter_len_,
                      cfg_.product_id) ||
        !append_bytes(full_down_filter_, sizeof(full_down_filter_), full_down_filter_len_, "/") ||
        !append_bytes(full_down_filter_, sizeof(full_down_filter_), full_down_filter_len_,
                      cfg_.device_id) ||
        !append_bytes(full_down_filter_, sizeof(full_down_filter_), full_down_filter_len_,
                      "/down/#")) {
        return Status::NoMem;
    }
    prepared_ = true;
    return Status::Ok;
}

Status MqttTransport::connect_once() noexcept
{
    if (!prepared_) {
        const Status st = prepare();
        if (st != Status::Ok) {
            return st;
        }
    }

    mqtt::ConnectConfig cc{};
    cc.client_id = client_id_.view();
    cc.username = client_id_.view();
    cc.password = cfg_.access_token;
    cc.keep_alive_s = cfg_.keep_alive_s;
    cc.clean_start = true;
    cc.will_topic = std::string_view(status_topic_, status_topic_len_);
    cc.will_payload = kLwtPayload;
    cc.will_qos = mqtt::QoS::AtLeastOnce;
    cc.will_retain = true;

    mqtt::Status ms = client_.connect(cfg_.host, cfg_.port, cc, opts_.connect_timeout_ms);
    if (ms != mqtt::Status::Ok) {
        return map_mqtt(ms);
    }

    mqtt::Subscription subs[8] = {};
    constexpr size_t kShortCount = sizeof(kShortSubscribe) / sizeof(kShortSubscribe[0]);
    size_t count = 0;
    for (const std::string_view filter : kShortSubscribe) {
        subs[count].filter = filter;
        subs[count].qos = mqtt::QoS::AtLeastOnce;
        ++count;
    }
    subs[count].filter = std::string_view(full_down_filter_, full_down_filter_len_);
    subs[count].qos = mqtt::QoS::AtLeastOnce;
    ++count;
    (void)kShortCount;

    ms = client_.subscribe(std::span<const mqtt::Subscription>(subs, count));
    if (ms != mqtt::Status::Ok) {
        (void)client_.disconnect();
        return map_mqtt(ms);
    }

    connected_ = true;
    reconnect_delay_armed_ = false;
    next_reconnect_at_ms_ = 0;
    if (on_connected) {
        on_connected();
    }
    return Status::Ok;
}

Status MqttTransport::start()
{
    if (started_) {
        return Status::Ok;
    }
    clock_ = opts_.clock != nullptr ? opts_.clock : &hal::now_ms;
    prepared_ = false;
    reconnect_delay_armed_ = false;
    started_ = true;
    const Status st = connect_once();
    if (st != Status::Ok) {
        started_ = false;
        connected_ = false;
        (void)client_.disconnect();
        return st;
    }
    return Status::Ok;
}

void MqttTransport::stop() noexcept
{
    const bool was_connected = connected_;
    started_ = false;
    connected_ = false;
    reconnect_delay_armed_ = false;
    (void)client_.disconnect();
    if (was_connected && on_disconnected) {
        on_disconnected();
    }
}

bool MqttTransport::connected() const noexcept
{
    return started_ && connected_ && client_.connected();
}

void MqttTransport::schedule_reconnect(uint32_t now) noexcept
{
    uint32_t min_ms = opts_.reconnect_min_ms;
    const uint32_t max_ms = opts_.reconnect_max_ms < min_ms ? min_ms : opts_.reconnect_max_ms;
    if (!reconnect_delay_armed_) {
        reconnect_delay_ms_ = min_ms;
        reconnect_delay_armed_ = true;
    }
    next_reconnect_at_ms_ = now + reconnect_delay_ms_;
    const uint64_t doubled = static_cast<uint64_t>(reconnect_delay_ms_) * 2u;
    reconnect_delay_ms_ = doubled > max_ms ? max_ms : static_cast<uint32_t>(doubled);
}

void MqttTransport::handle_link_lost() noexcept
{
    const bool was_connected = connected_;
    connected_ = false;
    if (was_connected && on_disconnected) {
        on_disconnected();
    }
    if (started_) {
        schedule_reconnect(now_ms());
    }
}

bool MqttTransport::build_uplink_topic(Channel ch, char* dst, size_t cap,
                                       size_t& len) const noexcept
{
    len = 0;
    if (is_downlink(ch)) {
        return false;
    }
    if (cfg_.style == TopicStyle::Short) {
        const std::string_view tail = channelPath(ch);
        return !tail.empty() &&
               append_bytes(dst, cap, len, "v1/me/") &&
               append_bytes(dst, cap, len, tail);
    }
    const std::string_view tail = full_uplink_suffix(ch);
    return !tail.empty() &&
           append_bytes(dst, cap, len, "iot/v1/") &&
           append_bytes(dst, cap, len, cfg_.product_id) &&
           append_bytes(dst, cap, len, "/") &&
           append_bytes(dst, cap, len, cfg_.device_id) &&
           append_bytes(dst, cap, len, "/up/") &&
           append_bytes(dst, cap, len, tail);
}

Status MqttTransport::send(Channel ch, std::string_view json, QoS qos, bool retain)
{
    if (is_downlink(ch) || json.empty()) {
        return Status::InvalidArg;
    }
    if (!connected()) {
        return Status::Closed;
    }
    char topic[COGITOR_MQTT_TOPIC_MAX];
    size_t topic_len = 0;
    if (!build_uplink_topic(ch, topic, sizeof(topic), topic_len)) {
        return Status::NoMem;
    }

    mqtt::Publish msg{};
    msg.topic = std::string_view(topic, topic_len);
    msg.payload = std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(json.data()), json.size());
    msg.qos = qos == QoS::AtMostOnce ? mqtt::QoS::AtMostOnce : mqtt::QoS::AtLeastOnce;
    msg.retain = retain;

    const mqtt::Status ms = client_.publish(msg);
    if ((ms == mqtt::Status::ConnectionLost || ms == mqtt::Status::ProtocolError) &&
        !client_.connected()) {
        handle_link_lost();
    }
    return map_mqtt(ms);
}

void MqttTransport::poll(uint32_t timeout_ms) noexcept
{
    if (!started_) {
        return;
    }
    if (!connected_) {
        const uint32_t now = now_ms();
        if (!time_reached(now, next_reconnect_at_ms_)) {
            return;
        }
        const Status st = connect_once();
        if (st != Status::Ok) {
            schedule_reconnect(now);
            return;
        }
        if (!connected_) {
            return;
        }
    }

    const mqtt::Status ms = client_.poll(timeout_ms);
    if (ms != mqtt::Status::Ok && !client_.connected()) {
        handle_link_lost();
    }
}

bool MqttTransport::classify(std::string_view topic, Channel& out) noexcept
{
    // Short protocol: v1/me/<suffix>; legacy: v1/<suffix>.
    if (topic.rfind("v1/me/", 0) == 0 || topic.rfind("v1/", 0) == 0) {
        const std::string_view suffix = topic.rfind("v1/me/", 0) == 0
                                            ? topic.substr(6)
                                            : topic.substr(3);
        for (const DownlinkDef& def : kShortDownlinks) {
            if (suffix == def.suffix) {
                out = def.channel;
                return true;
            }
        }
        return false;
    }

    // Full protocol: iot/v1/<product>/<device>/down/<tail>.
    constexpr std::string_view kPrefix = "iot/v1/";
    if (topic.rfind(kPrefix, 0) != 0) {
        return false;
    }
    std::string_view rest = topic.substr(kPrefix.size());
    const size_t p = rest.find('/');
    if (p == std::string_view::npos || p == 0u) {
        return false;
    }
    rest.remove_prefix(p + 1u);
    const size_t d = rest.find('/');
    if (d == std::string_view::npos || d == 0u) {
        return false;
    }
    rest.remove_prefix(d + 1u);
    if (rest.rfind("down/", 0) != 0) {
        return false;
    }
    const std::string_view tail = rest.substr(5);
    for (const DownlinkDef& def : kFullDownlinks) {
        if (tail == def.suffix) {
            out = def.channel;
            return true;
        }
    }
    return false;
}

bool MqttTransport::topic_matches_device(std::string_view topic) const noexcept
{
    constexpr std::string_view kPrefix = "iot/v1/";
    if (topic.rfind(kPrefix, 0) != 0) {
        return true;
    }
    std::string_view rest = topic.substr(kPrefix.size());
    const size_t p = rest.find('/');
    if (p == std::string_view::npos || rest.substr(0, p) != cfg_.product_id) {
        return false;
    }
    rest.remove_prefix(p + 1u);
    const size_t d = rest.find('/');
    if (d == std::string_view::npos || rest.substr(0, d) != cfg_.device_id) {
        return false;
    }
    return true;
}

void MqttTransport::on_client_publish(const mqtt::PublishView& msg) noexcept
{
    Channel ch{};
    if (!classify(msg.topic, ch) || !topic_matches_device(msg.topic)) {
        return;
    }
    if (!on_message) {
        return;
    }
    on_message(ch, std::string_view(reinterpret_cast<const char*>(msg.payload.data()),
                                    msg.payload.size()));
}

} // namespace cogitor::iot
