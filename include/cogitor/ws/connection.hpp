#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/http/connection.hpp"
#include "cogitor/ws/types.hpp"

namespace cogitor::ws {

inline constexpr size_t kMaxCloseReason = 123;
static_assert(COGITOR_WS_MAX_MESSAGE > 0, "COGITOR_WS_MAX_MESSAGE must be positive");
static_assert(COGITOR_WS_CLOSE_REASON_MAX <= kMaxCloseReason,
              "COGITOR_WS_CLOSE_REASON_MAX must fit RFC 6455 close frame");

/// RFC 6455 framing engine over an already-upgraded http::Connection. Clients
/// mask outgoing frames and reject masked incoming frames; servers do the
/// opposite. Incoming messages are reassembled into a fixed buffer; control
/// frames (ping/pong/close) may appear between fragments.
class Connection {
public:
    Connection(http::Connection& connection, Role role,
               uint32_t io_timeout_ms = 5000) noexcept;
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    /// Clears framing/close state without touching the underlying buffer.
    void reset() noexcept;

    Status send_text(std::string_view text) noexcept;
    Status send_binary(std::span<const uint8_t> payload) noexcept;
    Status send_ping(std::span<const uint8_t> payload = {}) noexcept;
    Status send_pong(std::span<const uint8_t> payload = {}) noexcept;
    Status send_close(uint16_t code = close_code::Normal,
                      std::string_view reason = {}) noexcept;
    Status send_close_empty() noexcept;

    /// Reads until a complete Text/Binary message, answering pings and closing
    /// the handshake automatically. Returns Timeout only on an idle stream;
    /// a timeout mid-frame is fatal. On peer Close the echo is sent, the
    /// stream is closed and Status::Closed is returned with close_code().
    Status receive(MessageView& out, uint32_t timeout_ms) noexcept;
    Status receive(MessageView& out) noexcept;

    Role role() const noexcept { return role_; }
    bool is_open() const noexcept { return !failed_ && !close_received_; }
    bool close_sent() const noexcept { return close_sent_; }
    bool close_received() const noexcept { return close_received_; }
    bool failed() const noexcept { return failed_; }
    Status failure() const noexcept { return failure_; }
    uint16_t close_code() const noexcept { return close_code_; }
    std::string_view close_reason() const noexcept { return close_reason_.view(); }
    http::Connection& http_connection() noexcept { return conn_; }

private:
    struct Header {
        Opcode opcode = Opcode::Text;
        bool fin = true;
        bool masked = false;
        uint8_t mask[4] = {};
        uint64_t length = 0;
    };

    Status read_header(Header& header, uint32_t timeout_ms) noexcept;
    Status read_payload(Header& header, std::span<uint8_t> dst,
                        uint32_t timeout_ms) noexcept;
    Status write_frame(Opcode opcode, bool fin,
                       std::span<const uint8_t> payload) noexcept;
    Status write_close_raw(bool include_code, uint16_t code,
                           std::string_view reason) noexcept;
    Status handle_close_control(std::span<const uint8_t> payload) noexcept;
    Status finish_message(Opcode opcode, MessageView& out) noexcept;
    Status protocol_error(uint16_t code, Status result) noexcept;
    Status transport_fail(Status status) noexcept;

    http::Connection& conn_;
    Role role_;
    uint32_t io_timeout_ms_;
    uint8_t message_[COGITOR_WS_MAX_MESSAGE] = {};
    size_t message_size_ = 0;
    Opcode fragment_opcode_ = Opcode::Text;
    bool fragment_active_ = false;
    bool close_sent_ = false;
    bool close_received_ = false;
    bool failed_ = false;
    uint16_t close_code_ = close_code::NoStatus;
    FixedString<COGITOR_WS_CLOSE_REASON_MAX> close_reason_{};
    Status failure_ = Status::Ok;
};

} // namespace cogitor::ws
