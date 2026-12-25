#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/iot/channel.hpp"
#include "cogitor/iot/transport.hpp"
#include "cogitor/proto/mqtt/client.hpp"

namespace cogitor::adapter::thingsboard {

using iot::Channel;
using iot::QoS;
using iot::Transport;

inline constexpr size_t kHostMaxLen = 127;      // embed rejects >= 128
inline constexpr size_t kTokenMaxLen = 127;     // embed rejects >= 128
inline constexpr size_t kUsernameMaxLen = 127;  // embed rejects >= 128
inline constexpr size_t kPasswordMaxLen = 127;  // embed rejects >= 128
inline constexpr size_t kClientIdMaxLen = 63;   // embed rejects >= 64
inline constexpr size_t kTopicMax = 256;
inline constexpr size_t kBodyMax = COGITOR_IOT_JSON_BUF;

using TopicString = FixedString<kTopicMax>;

enum class TopicStyle : uint8_t { Standard, Short };

struct Credentials {
    FixedString<128> username{};
    FixedString<128> password{};
    FixedString<64> client_id{};
};

std::string_view default_client_id() noexcept;

Status build_client_id(std::string_view device_id, FixedString<64>& out) noexcept;
Status build_access_token_credentials(std::string_view token,
                                      std::string_view client_id,
                                      Credentials& out) noexcept;
Status build_basic_credentials(std::string_view username, std::string_view password,
                               std::string_view client_id,
                               Credentials& out) noexcept;
Status build_uri(std::string_view host, uint16_t port, bool tls,
                 FixedString<256>& out) noexcept;

enum class TopicKind : uint8_t {
    Telemetry,
    Attributes,
    AttrRequest,
    AttrResponse,
    RpcRequest,
    RpcResponse,
};

Status build_topic(TopicKind kind, std::string_view id, TopicStyle style,
                   TopicString& out) noexcept;

enum class UplinkKind : uint8_t { Telemetry, AttrReport, AttrRequest, RpcResponse };

struct UplinkTopic {
    UplinkKind kind = UplinkKind::Telemetry;
    std::string_view id{};
};

enum class DownlinkKind : uint8_t { AttrUpdate, AttrResponse, RpcRequest };

struct DownlinkTopic {
    DownlinkKind kind = DownlinkKind::AttrUpdate;
    std::string_view id{};
};

bool parse_uplink_topic(std::string_view topic, TopicStyle style,
                        UplinkTopic& out) noexcept;
bool parse_downlink_topic(std::string_view topic, TopicStyle style,
                          DownlinkTopic& out) noexcept;
bool topic_id_valid(std::string_view id) noexcept;

// Converts an internal Session payload into ThingsBoard wire form.
Status encode_uplink(Channel ch, std::string_view json, std::string_view message_id,
                     TopicStyle style, TopicString& topic_out,
                     std::span<char> body_out, size_t& body_len) noexcept;

// Converts a ThingsBoard downlink topic/payload into channel + internal payload.
Status decode_downlink(std::string_view topic, std::string_view payload,
                       TopicStyle style, Channel& channel_out,
                       std::span<char> json_out, size_t& json_len) noexcept;

struct Config {
    std::string_view host{};
    uint16_t port = 1883;
    std::string_view device_id{};
    std::string_view access_token{};
    TopicStyle style = TopicStyle::Standard;
    std::string_view client_id{}; ///< empty: derived from device_id / credentials
    uint16_t keep_alive_s = 60;
};

struct ThingsBoardOptions {
    using ClockFn = uint32_t (*)() noexcept;

    uint32_t connect_timeout_ms = 5000;
    uint32_t reconnect_min_ms = 2000;
    uint32_t reconnect_max_ms = 60000;
    ClockFn clock = nullptr;
};

/// ThingsBoard transport over the generic MQTT client.
class ThingsBoardTransport final : public Transport {
public:
    ThingsBoardTransport(mqtt::Client& client, const Config& cfg,
                         const ThingsBoardOptions& opts = {}) noexcept;
    ThingsBoardTransport(mqtt::Client& client, const Config& cfg,
                         const Credentials& creds,
                         const ThingsBoardOptions& opts = {}) noexcept;

    const char* name() const noexcept override { return "thingsboard"; }
    Status start() override;
    void stop() noexcept override;
    bool connected() const noexcept override;
    Status send(Channel ch, std::string_view json,
                QoS qos = QoS::AtLeastOnce, bool retain = false) override;

    void poll(uint32_t timeout_ms = 0) noexcept;

private:
    Status prepare() noexcept;
    Status connect_once() noexcept;
    void schedule_reconnect(uint32_t now) noexcept;
    void handle_link_lost() noexcept;
    void on_client_publish(const mqtt::PublishView& msg) noexcept;
    uint32_t now_ms() const noexcept;

    mqtt::Client& client_;
    Config cfg_;
    ThingsBoardOptions opts_;
    ThingsBoardOptions::ClockFn clock_ = nullptr;
    bool has_custom_creds_ = false;
    Credentials custom_creds_{};

    TopicString telemetry_topic_{};
    TopicString attributes_topic_{};
    TopicString sub_filters_[3]{};
    TopicString uplink_topic_{};
    char uplink_body_[kBodyMax] = {};
    char downlink_body_[kBodyMax] = {};

    FixedString<128> username_{};
    FixedString<128> password_{};
    FixedString<64> client_id_{};

    bool started_ = false;
    bool connected_ = false;
    bool prepared_ = false;
    bool reconnect_delay_armed_ = false;
    uint32_t reconnect_delay_ms_ = 2000;
    uint32_t next_reconnect_at_ms_ = 0;
    uint32_t message_seq_ = 0;
};

using TbTransport = ThingsBoardTransport;

} // namespace cogitor::adapter::thingsboard

namespace cogitor::adapter {
namespace tb = thingsboard;
} // namespace cogitor::adapter
