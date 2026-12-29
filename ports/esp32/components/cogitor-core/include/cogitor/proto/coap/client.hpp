#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/hal/datagram.hpp"
#include "cogitor/proto/coap/types.hpp"

namespace cogitor::proto::coap {

enum class EventKind : uint8_t {
    Response,
    ObserveNotification,
    RequestFailed,
    ObserveFailed,
    LinkClosed,
};

struct Event {
    EventKind kind = EventKind::Response;
    uint16_t handle = 0;
    uint16_t tag = 0;
    uint8_t code = 0;
    bool has_content_format = false;
    uint16_t content_format = 0;
    bool has_observe = false;
    uint32_t observe = 0;
    uint16_t path_len = 0;
    char path[COGITOR_COAP_PATH_MAX] = {};
    uint8_t token[8] = {};
    uint8_t token_len = 0;
    const uint8_t* payload = nullptr;
    uint16_t payload_len = 0;
    Status status = Status::Ok;
};

/// Fixed-capacity CoAP client: CON retransmission, piggybacked/separate
/// responses, RFC 7641 Observe and RFC 7959 Block1/Block2.
class Client {
public:
    using ClockFn = uint32_t (*)() noexcept;

    struct Config {
        uint16_t response_timeout_ms = 5000;
        uint16_t separate_response_timeout_ms = 15000;
        uint16_t retransmit_ms = 2000;
        uint8_t max_retransmit = 1;
        uint8_t initial_block_szx = 4;
    };

    Client() noexcept;
    explicit Client(Config cfg) noexcept;
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    void set_link(hal::Datagram* link) noexcept;
    void set_clock(ClockFn clock) noexcept;
    void set_event_handler(function_ref<void(const Event&)> handler) noexcept;

    /// Queues a request. content_format/accept < 0 omit the option.
    Status request(uint8_t method, std::string_view path, std::string_view query,
                   std::span<const uint8_t> payload, uint16_t tag = 0,
                   bool urgent = false, int content_format = kFormatJson,
                   int accept = -1) noexcept;

    Status observe(std::string_view path, std::string_view query, uint16_t tag,
                   uint16_t* out_handle = nullptr) noexcept;
    void unobserve(uint16_t handle) noexcept;
    bool has_observe(std::string_view path) const noexcept;

    /// RFC 8323 empty CON (CoAP ping). Exercises the transport without a resource;
    /// the peer's RST is discarded.
    Status ping() noexcept;

    void poll(uint32_t timeout_ms) noexcept;
    void tick() noexcept;
    void reset() noexcept;

    uint16_t pending_count() const noexcept;
    uint16_t observe_count() const noexcept;

private:
    struct PendingSlot {
        bool used = false;
        bool urgent = false;
        bool awaiting_ack = false;
        bool blockwise_out = false;
        bool collecting_block2 = false;
        bool block2_req_active = false;
        uint16_t handle = 0;
        uint16_t tag = 0;
        uint8_t method = kPost;
        bool has_content_format = false;
        uint16_t content_format = 0;
        bool has_accept = false;
        uint16_t accept = 0;
        uint16_t mid = 0;
        uint8_t token[8] = {};
        uint8_t token_len = 0;
        uint8_t attempts = 0;
        uint32_t start_ms = 0;
        uint32_t deadline_ms = 0;
        uint32_t next_retransmit_ms = 0;
        uint16_t path_len = 0;
        char path[COGITOR_COAP_PATH_MAX] = {};
        uint16_t query_len = 0;
        char query[COGITOR_COAP_QUERY_MAX] = {};
        uint16_t payload_len = 0;
        uint8_t payload[COGITOR_COAP_PAYLOAD_MAX] = {};
        uint8_t block_szx = 4;
        uint32_t block_num = 0;
        uint8_t block2_req_szx = 0;
        uint32_t block2_req_num = 0;
        uint8_t block2_resp_szx = 0;
        uint32_t next_block2_num = 0;
    };

    struct ObserveSlot {
        bool used = false;
        bool active = false;
        bool awaiting_ack = false;
        uint16_t handle = 0;
        uint16_t tag = 0;
        uint16_t mid = 0;
        uint8_t token[8] = {};
        uint8_t token_len = 0;
        uint8_t attempts = 0;
        uint32_t start_ms = 0;
        uint32_t deadline_ms = 0;
        uint32_t next_retransmit_ms = 0;
        bool has_seq = false;
        uint32_t seq = 0;
        uint16_t path_len = 0;
        char path[COGITOR_COAP_PATH_MAX] = {};
        uint16_t query_len = 0;
        char query[COGITOR_COAP_QUERY_MAX] = {};
    };

    uint32_t now() const noexcept;
    uint16_t next_mid() noexcept;
    void make_token(uint8_t out[8], uint8_t& len) noexcept;
    bool token_in_use(std::span<const uint8_t> token) const noexcept;
    PendingSlot* find_free_pending(bool urgent) noexcept;
    PendingSlot* slot_by_token(std::span<const uint8_t> token) noexcept;
    PendingSlot* slot_by_mid(uint16_t mid) noexcept;
    ObserveSlot* observe_by_token(std::span<const uint8_t> token) noexcept;
    ObserveSlot* observe_by_handle(uint16_t handle) noexcept;
    ObserveSlot* observe_by_mid(uint16_t mid) noexcept;

    Status send_pending_message(PendingSlot& slot, bool reset_timing) noexcept;
    Status send_observe_request(ObserveSlot& slot, uint32_t observe_value,
                                Type type, bool new_mid, bool reset_timing) noexcept;
    void send_empty(Type type, uint16_t mid) noexcept;
    void send_ack(uint16_t mid) noexcept;
    void send_rst(uint16_t mid) noexcept;

    void handle_datagram(std::span<const uint8_t> datagram) noexcept;
    void handle_response(PendingSlot& slot, const Message& msg) noexcept;
    void handle_observe_message(ObserveSlot& slot, const Message& msg) noexcept;
    void handle_empty_ack(uint16_t mid) noexcept;
    void handle_reset(uint16_t mid) noexcept;
    void fail_pending(PendingSlot& slot, Status status) noexcept;
    void fail_observe(ObserveSlot& slot, Status status, uint8_t code = 0) noexcept;
    void release_pending(PendingSlot& slot) noexcept;
    void release_observe(ObserveSlot& slot) noexcept;
    void emit(const Event& event) noexcept;
    void emit_link_closed() noexcept;
    uint32_t next_timer_delay(uint32_t now_ms) const noexcept;
    void clear_assembly(uint16_t owner) noexcept;

    Config cfg_{};
    hal::Datagram* link_ = nullptr;
    ClockFn clock_ = nullptr;
    function_ref<void(const Event&)> handler_{};
    PendingSlot pending_[COGITOR_COAP_MAX_PENDING] = {};
    ObserveSlot observes_[COGITOR_COAP_MAX_OBSERVES] = {};
    uint8_t rx_buf_[COGITOR_COAP_PACKET_MAX] = {};
    uint8_t tx_buf_[COGITOR_COAP_PACKET_MAX] = {};
    uint8_t assemble_[COGITOR_COAP_BLOCKWISE_MAX] = {};
    uint16_t assemble_len_ = 0;
    bool assemble_active_ = false;
    uint16_t assemble_owner_ = 0;
    uint16_t next_handle_ = 0;
    uint16_t mid_ = 0;
    uint32_t token_seq_ = 0;
    uint32_t token_seed_ = 0;
    bool token_seeded_ = false;
    bool link_failed_ = false;
};

} // namespace cogitor::proto::coap
