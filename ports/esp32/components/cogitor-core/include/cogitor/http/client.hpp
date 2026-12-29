#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/http/connection.hpp"
#include "cogitor/http/message.hpp"

namespace cogitor::http {

struct ClientOptions {
    uint32_t connect_timeout_ms = 5000;
    uint32_t io_timeout_ms = 5000;
    uint64_t max_body_bytes = 0; ///< 0 = unlimited
    bool keep_alive = true;
};

/// Streaming response body callback. Returning a non-Ok status aborts the
/// request and closes the connection.
using BodySink = function_ref<Status(std::span<const uint8_t>)>;

/// Native HTTP/1.1 client over hal::Stream (plain TCP or TlsStream). It owns
/// HTTP framing: callers provide Host and application headers, while Host is
/// required for HTTP/1.1 and Content-Length/Transfer-Encoding are generated or
/// rejected, never passed through. One request at a time on the owner thread.
class Client {
public:
    explicit Client(hal::Stream& stream, const ClientOptions& opts = {}) noexcept;
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    /// Opens/reuses the stream, sends request, parses the final response head
    /// into resp and streams the body into sink (or drains it when sink is empty).
    /// Interim 1xx responses are skipped; 101 Switching Protocols is Unsupported.
    Status request(std::string_view host, uint16_t port, const Request& request,
                   Response& resp, BodySink sink = {}) noexcept;

    /// Sends a protocol-upgrade request (HTTP/1.1 only, no body). On a 101
    /// response the stream stays open, Connection keeps any bytes buffered
    /// after the response head, and request()/upgrade() return Busy until
    /// close(). On any non-101 response the head is parsed, resp is populated
    /// and the stream is closed.
    Status upgrade(std::string_view host, uint16_t port, const Request& request,
                   Response& resp) noexcept;

    void close() noexcept;
    bool reusable() const noexcept { return reusable_; }
    bool upgraded() const noexcept { return upgraded_; }
    Connection& connection() noexcept { return conn_; }
    hal::Stream& stream() noexcept { return stream_; }

private:
    Status open_if_needed(std::string_view host, uint16_t port) noexcept;
    Status send_request(const Request& request, bool add_connection_close,
                        bool add_connection_keep_alive,
                        bool add_content_length) noexcept;

    hal::Stream& stream_;
    ClientOptions opts_;
    Connection conn_;
    FixedString<COGITOR_HTTP_HOST_MAX> host_{};
    uint16_t port_ = 0;
    bool reusable_ = false;
    bool upgraded_ = false;
};

} // namespace cogitor::http
