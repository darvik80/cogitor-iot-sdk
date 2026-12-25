#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/proto/mqtt/types.hpp"

namespace cogitor::mqtt {

/// MQTT 5.0 client over a Stream. Not thread-safe: the Loop owner drives it.
/// Callbacks fire from poll(), publish(), subscribe() and unsubscribe().
class Client {
public:
    using ClockFn = uint32_t (*)() noexcept;

    explicit Client(hal::Stream& stream) noexcept;

    void on_publish(function_ref<void(const PublishView&)> cb) noexcept;

    /// Monotonic clock in milliseconds. nullptr restores hal::now_ms.
    void set_clock(ClockFn clock) noexcept { clock_ = clock; }

    /// How long publish/subscribe/unsubscribe wait for their ACK, and how long
    /// an outstanding PINGREQ may stay unanswered.
    void set_ack_timeout(uint32_t timeout_ms) noexcept { ack_timeout_ms_ = timeout_ms; }

    /// Connects on an already-open stream. Only QoS 0/1 are supported.
    Status connect(const ConnectConfig& cfg, uint32_t timeout_ms);

    /// Opens the TCP stream to host:port and performs the MQTT CONNECT handshake.
    Status connect(std::string_view host, uint16_t port, const ConnectConfig& cfg,
                   uint32_t timeout_ms);

    Status publish(const Publish& msg);
    Status subscribe(std::span<const Subscription> subs);
    Status unsubscribe(std::span<const std::string_view> filters);
    Status poll(uint32_t timeout_ms);
    Status disconnect() noexcept;

    bool connected() const noexcept;

private:
    enum class FrameState : uint8_t { Complete, NeedMore, Bad };

    struct FrameInfo {
        size_t header_len = 0;
        size_t total = 0;
    };

    FrameState inspect_frame(const uint8_t* buf, size_t len, FrameInfo& out) const noexcept;
    Status next_frame(uint32_t deadline, FrameInfo& out) noexcept;
    Status wait_connack(uint32_t timeout_ms) noexcept;
    Status wait_for_ack(uint16_t packet_id, uint8_t expected_type,
                        size_t expected_count) noexcept;
    Status handle_publish(const uint8_t* buf, size_t total, size_t header_len) noexcept;
    Status process_inbound(const uint8_t* buf, size_t total, size_t header_len) noexcept;
    Status fail_protocol() noexcept;
    Status tick_keepalive(uint32_t now) noexcept;
    bool write_packet(std::span<const uint8_t> head,
                      std::span<const uint8_t> tail = {}) noexcept;
    void consume(size_t count) noexcept;
    void mark_lost() noexcept;
    uint16_t next_packet_id() noexcept;
    uint32_t now_ms() const noexcept;

    hal::Stream& stream_;
    function_ref<void(const PublishView&)> on_publish_{};
    ClockFn clock_ = nullptr;

    uint8_t rx_buf_[COGITOR_MQTT_RX_BUF] = {};
    size_t rx_len_ = 0;
    uint8_t tx_buf_[COGITOR_MQTT_TX_BUF] = {};

    uint16_t packet_id_ = 0;
    uint16_t keep_alive_s_ = 0;
    uint32_t ack_timeout_ms_ = 5000;
    uint32_t last_tx_ms_ = 0;
    uint32_t ping_sent_ms_ = 0;
    bool ping_outstanding_ = false;
    bool connected_ = false;
    bool in_callback_ = false;
};

} // namespace cogitor::mqtt
