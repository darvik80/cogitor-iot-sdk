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

namespace cogitor::adapter::alicloud {

using iot::Channel;
using iot::QoS;
using iot::Transport;

inline constexpr std::string_view kDefaultTimestamp = "2524608000000";
inline constexpr std::string_view kDefaultRegion = "ap-southeast-1";
inline constexpr std::string_view kDefaultClientModel = "ESP32-S3";

inline constexpr size_t kProductKeyMaxLen = 63; // embed rejects >= 64
inline constexpr size_t kDeviceNameMaxLen = 63; // embed rejects >= 64
inline constexpr size_t kUsernameMaxLen = 127;  // embed rejects >= 128
inline constexpr size_t kClientIdMaxLen = 255;  // embed rejects >= 256
inline constexpr size_t kTopicMax = 256;
inline constexpr size_t kBodyMax = COGITOR_IOT_JSON_BUF;

using TopicString = FixedString<kTopicMax>;

struct AlinkCredentials {
    FixedString<128> username{};
    FixedString<64> password{};
    FixedString<256> client_id{};
};

std::string_view default_timestamp() noexcept;
std::string_view timestamp_from_client_id(std::string_view client_id) noexcept;

Status build_username(std::string_view product, std::string_view device,
                      FixedString<128>& out) noexcept;
Status build_sign(std::string_view secret, std::string_view product,
                  std::string_view device, std::string_view timestamp,
                  FixedString<64>& out) noexcept;
bool verify_auth(std::string_view password, std::string_view secret,
                 std::string_view product, std::string_view device,
                 std::string_view client_id) noexcept;
Status build_client_id(std::string_view product, std::string_view device,
                       std::string_view timestamp,
                       FixedString<256>& out,
                       std::string_view model = kDefaultClientModel) noexcept;
Status build_credentials(std::string_view product, std::string_view device,
                         std::string_view secret, std::string_view timestamp,
                         AlinkCredentials& out,
                         std::string_view model = kDefaultClientModel) noexcept;

Status build_sys_topic(std::string_view product, std::string_view device,
                       std::string_view tail, TopicString& out) noexcept;
Status build_ntp_topic(std::string_view product, std::string_view device,
                       std::string_view suffix, TopicString& out) noexcept;
Status build_ota_topic(std::string_view suffix, std::string_view product,
                       std::string_view device, TopicString& out) noexcept;
Status build_broker_host(std::string_view product, std::string_view region,
                         FixedString<128>& out) noexcept;
Status build_uri(std::string_view product, std::string_view region, bool tls,
                 uint16_t port, FixedString<256>& out) noexcept;

enum class UplinkKind : uint8_t {
    Telemetry,
    Event,
    RpcResponse,
    AttrGet,
    AttrDelete,
    NtpRequest,
    OtaQuery,
    OtaVersion,
    OtaProgress,
    Logs,
};

struct UplinkTopic {
    UplinkKind kind = UplinkKind::Telemetry;
    std::string_view product{};
    std::string_view device{};
    std::string_view aux{}; // event id or service method
};

enum class DownlinkTopicKind : uint8_t {
    RpcRequest,
    DesiredGetReply,
    DesiredDeleteReply,
    NtpResponse,
    OtaUpgrade,
};

struct DownlinkTopic {
    DownlinkTopicKind kind = DownlinkTopicKind::RpcRequest;
    std::string_view product{};
    std::string_view device{};
    std::string_view method{}; // RpcRequest only
};

bool parse_uplink_topic(std::string_view topic, UplinkTopic& out) noexcept;
bool parse_downlink_topic(std::string_view topic, DownlinkTopic& out) noexcept;
bool topic_id_valid(std::string_view id) noexcept;

// Converts a Session-facing internal payload into Alink wire form.
// reply_method selects the /thing/service/<method>/_reply suffix for RpcResponse.
Status encode_uplink(Channel ch, std::string_view product, std::string_view device,
                     std::string_view json, std::string_view message_id,
                     TopicString& topic_out,
                     std::span<char> body_out, size_t& body_len,
                     std::string_view reply_method = {}) noexcept;

// Converts an Alink downlink topic/payload into the Session-facing channel + payload.
Status decode_downlink(std::string_view topic, std::string_view payload,
                       Channel& channel_out,
                       std::span<char> json_out, size_t& json_len) noexcept;

struct Config {
    std::string_view host{}; ///< empty: derived from product and region
    uint16_t port = 1883;
    std::string_view product{};
    std::string_view device{};
    std::string_view secret{};
    uint16_t keep_alive_s = 60;

    std::string_view timestamp{};    ///< empty: Alink default timestamp
    std::string_view client_id{};    ///< empty: built from product/device/timestamp
    std::string_view region = kDefaultRegion;
    std::string_view client_model = kDefaultClientModel;
};

struct AlinkOptions {
    using ClockFn = uint32_t (*)() noexcept;

    uint32_t connect_timeout_ms = 5000;
    uint32_t reconnect_min_ms = 2000;
    uint32_t reconnect_max_ms = 60000;
    ClockFn clock = nullptr; ///< Monotonic ms for reconnect backoff; nullptr: hal::now_ms
};

/// Alibaba Cloud IoT (Alink) transport over the generic MQTT client.
class AlinkTransport final : public Transport {
public:
    AlinkTransport(mqtt::Client& client, const Config& cfg,
                   const AlinkOptions& opts = {}) noexcept;

    const char* name() const noexcept override { return "alink"; }
    Status start() override;
    void stop() noexcept override;
    bool connected() const noexcept override;
    Status send(Channel ch, std::string_view json,
                QoS qos = QoS::AtLeastOnce, bool retain = false) override;

    /// Drives receive, keepalive and reconnect. timeout_ms == 0 polls without waiting.
    void poll(uint32_t timeout_ms = 0) noexcept;

private:
    struct PendingRpc {
        FixedString<COGITOR_IOT_ID_MAX> id{};
        FixedString<COGITOR_IOT_RPC_METHOD_MAX> method{};
    };

    Status prepare() noexcept;
    Status connect_once() noexcept;
    void schedule_reconnect(uint32_t now) noexcept;
    void handle_link_lost() noexcept;
    void on_client_publish(const mqtt::PublishView& msg) noexcept;
    void remember_rpc(std::string_view id, std::string_view method) noexcept;
    void forget_rpc(std::string_view id) noexcept;
    std::string_view find_rpc_method(std::string_view id) const noexcept;
    uint32_t now_ms() const noexcept;

    mqtt::Client& client_;
    Config cfg_;
    AlinkOptions opts_;
    AlinkOptions::ClockFn clock_ = nullptr;

    FixedString<128> host_{};
    FixedString<128> username_{};
    FixedString<64> password_{};
    FixedString<256> client_id_{};
    TopicString sub_filters_[5]{};
    TopicString uplink_topic_{};
    char uplink_body_[kBodyMax] = {};
    char downlink_body_[kBodyMax] = {};
    PendingRpc pending_[COGITOR_IOT_MAX_RPC]{};
    uint8_t pending_count_ = 0;
    uint32_t message_seq_ = 0;

    bool started_ = false;
    bool connected_ = false;
    bool prepared_ = false;
    bool reconnect_delay_armed_ = false;
    uint32_t reconnect_delay_ms_ = 2000;
    uint32_t next_reconnect_at_ms_ = 0;
};

using AliCloudTransport = AlinkTransport;

} // namespace cogitor::adapter::alicloud

namespace cogitor::adapter {
namespace alink = alicloud;
} // namespace cogitor::adapter
