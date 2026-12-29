#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/http/client.hpp"
#include "cogitor/http/headers.hpp"
#include "cogitor/ws/connection.hpp"

namespace cogitor::ws {

struct WebSocketClientOptions {
    uint32_t connect_timeout_ms = 5000;
    uint32_t io_timeout_ms = 5000;
};

/// Blocking RFC 6455 client over a plain or TLS hal::Stream. connect() performs
/// the HTTP/1.1 upgrade and keeps bytes already buffered after the 101 head.
class WebSocketClient {
public:
    explicit WebSocketClient(hal::Stream& stream,
                             const WebSocketClientOptions& opts = {}) noexcept;
    WebSocketClient(const WebSocketClient&) = delete;
    WebSocketClient& operator=(const WebSocketClient&) = delete;

    /// Performs the opening handshake. extra_headers are copied before the
    /// mandatory WebSocket headers and must not contain reserved names.
    /// subprotocol is a single token offered in Sec-WebSocket-Protocol.
    Status connect(std::string_view host, uint16_t port, std::string_view target,
                   const http::Headers* extra_headers = nullptr,
                   std::string_view subprotocol = {}) noexcept;

    Status send_text(std::string_view text) noexcept;
    Status send_binary(std::span<const uint8_t> payload) noexcept;
    Status send_ping(std::span<const uint8_t> payload = {}) noexcept;
    Status send_pong(std::span<const uint8_t> payload = {}) noexcept;
    Status send_close(uint16_t code = close_code::Normal,
                      std::string_view reason = {}) noexcept;
    Status send_close_empty() noexcept;

    Status receive(MessageView& out, uint32_t timeout_ms) noexcept;
    Status receive(MessageView& out) noexcept;

    /// Closes the transport immediately (no close frame is generated).
    void close() noexcept;
    bool connected() const noexcept { return connected_ && ws_.is_open(); }
    bool is_open() const noexcept { return connected_ && ws_.is_open(); }
    bool close_sent() const noexcept { return ws_.close_sent(); }
    bool close_received() const noexcept { return ws_.close_received(); }
    bool failed() const noexcept { return ws_.failed(); }
    Status failure() const noexcept { return ws_.failure(); }
    uint16_t close_code() const noexcept { return ws_.close_code(); }
    std::string_view close_reason() const noexcept { return ws_.close_reason(); }

private:
    hal::Stream& stream_;
    WebSocketClientOptions opts_;
    http::Client http_;
    Connection ws_;
    bool connected_ = false;
};

} // namespace cogitor::ws
