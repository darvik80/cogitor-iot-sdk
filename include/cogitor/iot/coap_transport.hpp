#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/dtls.hpp"
#include "cogitor/iot/channel.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/transport.hpp"
#include "cogitor/proto/coap/client.hpp"

namespace cogitor::iot {

enum class CoapSecurity : uint8_t {
    DtlsPsk,   ///< CoAPS over DTLS 1.2 with PSK (port 5684 by default)
    PlainUdp,  ///< Plain CoAP with ?token=<access_token> (port 5683 by default)
};

struct CoapTransportOptions {
    using ClockFn = uint32_t (*)() noexcept;
    using EpochFn = cogitor::function_ref<uint64_t()>;

    CoapSecurity security = CoapSecurity::DtlsPsk;
    std::string_view host;       ///< Empty: DeviceConfig::host
    uint16_t port = 0;           ///< 0: 5684 for DTLS-PSK, 5683 for plain UDP
    std::string_view psk_identity; ///< Empty: "<product_id>.<device_id>"
    std::span<const uint8_t> psk;  ///< Empty: SHA-256(access_token) as 64 ASCII hex bytes

    uint16_t heartbeat_s = 60;
    /// RFC 8323 empty-CON period. UDP NAT bindings expire far below the MQTT-style
    /// heartbeat, and a stale binding silently swallows Observe notifications.
    /// 0 disables keepalive.
    uint16_t keepalive_s = 15;
    uint32_t connect_timeout_ms = 5000;
    uint16_t response_timeout_ms = 5000;
    uint16_t separate_response_timeout_ms = 15000;
    uint16_t retransmit_ms = 2000;
    uint8_t max_retransmit = 1;
    uint8_t initial_block_szx = 4;

    uint32_t reconnect_min_ms = 2000;
    uint32_t reconnect_max_ms = 60000;

    ClockFn clock = nullptr;        ///< Monotonic milliseconds; nullptr: hal::now_ms
    EpochFn epoch_clock = {};       ///< Unix epoch milliseconds; empty: omit heartbeat ts
};

/// Cogitor IoT protocol v1 over CoAP (RFC 7252) with Observe and Block1/Block2.
/// Downlink resources are subscribed with Observe; uplinks are POSTs (GET /v1/a
/// for desired attributes). Security is explicit: DTLS-PSK via hal::DtlsDatagram
/// (default) or plain UDP with access-token query auth via hal::Datagram.
class CoapTransport final : public Transport {
public:
    /// Secure constructor: opts.security must be DtlsPsk (the default).
    CoapTransport(hal::DtlsDatagram& link, const DeviceConfig& cfg,
                  const CoapTransportOptions& opts = {}) noexcept;
    /// Plain constructor: opts.security must explicitly be PlainUdp.
    CoapTransport(hal::Datagram& plain_link, const DeviceConfig& cfg,
                  CoapTransportOptions opts = {}) noexcept;
    ~CoapTransport() override;

    CoapTransport(const CoapTransport&) = delete;
    CoapTransport& operator=(const CoapTransport&) = delete;

    const char* name() const noexcept override { return "coap"; }
    Status start() override;
    void stop() noexcept override;
    bool connected() const noexcept override;
    Status send(Channel ch, std::string_view json,
                QoS qos = QoS::AtLeastOnce, bool retain = false) override;

    /// Drives receive, timers, heartbeats and reconnect. timeout_ms == 0 only
    /// polls without waiting.
    void poll(uint32_t timeout_ms = 0) noexcept override;

    /// Maps a CoAP resource path (leading slash optional) to a channel.
    static bool classify(std::string_view resource_path, Channel& out) noexcept;

private:
    void on_event(const proto::coap::Event& ev) noexcept;
    void handle_response_event(const proto::coap::Event& ev) noexcept;
    void handle_notification(const proto::coap::Event& ev) noexcept;
    void handle_link_closed() noexcept;
    Status prepare() noexcept;
    Status connect_once() noexcept;
    void schedule_reconnect(uint32_t now) noexcept;
    void register_observes() noexcept;
    void tick_transport(uint32_t now) noexcept;
    void send_heartbeat() noexcept;
    void close_link() noexcept;
    void clear_observes() noexcept;

    std::string_view host() const noexcept;
    uint16_t port() const noexcept;
    std::string_view query() const noexcept;

    hal::DtlsDatagram* dtls_ = nullptr;
    hal::Datagram* plain_ = nullptr;
    hal::Datagram* link_ = nullptr;
    DeviceConfig cfg_{};
    CoapTransportOptions opts_{};
    proto::coap::Client coap_;
    CoapTransportOptions::ClockFn clock_ = nullptr;

    uint8_t psk_buf_[64] = {};
    uint16_t psk_len_ = 0;
    char identity_buf_[128] = {};
    uint16_t identity_len_ = 0;
    char query_buf_[COGITOR_COAP_QUERY_MAX] = {};
    uint16_t query_len_ = 0;

    uint16_t observe_handles_[3] = {};
    bool observe_retry_pending_ = false;
    uint32_t observe_retry_at_ms_ = 0;

    bool started_ = false;
    bool connected_ = false;
    bool reconnect_delay_armed_ = false;
    uint32_t reconnect_delay_ms_ = 2000;
    uint32_t next_reconnect_at_ms_ = 0;
    uint32_t last_heartbeat_ms_ = 0;
    uint32_t keepalive_at_ms_ = 0;
    uint32_t heartbeat_seq_ = 0;
};

} // namespace cogitor::iot
