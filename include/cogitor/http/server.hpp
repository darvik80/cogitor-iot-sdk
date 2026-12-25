#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/http/connection.hpp"
#include "cogitor/http/message.hpp"

namespace cogitor::http {

struct ServerOptions {
    uint32_t io_timeout_ms = 5000;
    uint32_t max_requests_per_connection = 100; ///< 0 = unlimited
    uint64_t max_body_bytes = 0;                ///< 0 = unlimited
    bool keep_alive = true;
};

class Server;

/// Per-request handler interface. The request head and body reader are valid
/// only during the callback; the same applies to response streaming calls.
class RequestContext {
public:
    RequestContext(const RequestContext&) = delete;
    RequestContext& operator=(const RequestContext&) = delete;

    const Request& request() const noexcept { return req_; }

    /// Read/stream the request body. Returns 0 when the body is complete.
    Result<size_t> read_body(std::span<uint8_t> dst) noexcept;
    Status discard_body() noexcept;
    bool body_complete() const noexcept { return body_.complete(); }

    bool response_started() const noexcept { return started_; }
    bool response_finished() const noexcept { return finished_; }
    bool upgraded() const noexcept { return upgraded_; }
    Connection& connection() noexcept { return conn_; }
    bool keep_alive() const noexcept { return keep_alive_; }
    bool close_after() const noexcept;
    /// Requests Connection: close and closes the connection after this exchange.
    void set_close() noexcept { keep_alive_ = false; }
    Status error() const noexcept { return error_; }

    /// Sends a complete response with a fixed Content-Length body. Framing
    /// headers (Content-Length, Transfer-Encoding, Connection) are supplied by
    /// the server and rejected in headers. For HEAD, body is suppressed but
    /// Content-Length still describes it.
    Status send(uint16_t code, std::string_view reason, const Headers& headers,
                std::span<const uint8_t> body = {}) noexcept;

    /// Sends 101 Switching Protocols for an HTTP/1.1 request with no pending
    /// body. headers must contain Connection: upgrade and Upgrade. The handler
    /// then owns the protocol on connection() until it returns, after which
    /// the server closes the stream.
    Status send_upgrade(const Headers& headers) noexcept;

    /// Convenience text response with the standard reason phrase.
    Status send_text(uint16_t code, std::string_view body) noexcept;
    Status send_text(uint16_t code, std::string_view reason, std::string_view body,
                     std::string_view content_type = "text/plain; charset=utf-8") noexcept;

    /// Starts a fixed-length streaming response; write exactly content_length
    /// bytes via write() and then call finish().
    Status begin_fixed(uint16_t code, std::string_view reason, const Headers& headers,
                       uint64_t content_length) noexcept;

    /// Starts a chunked streaming response. On HTTP/1.0 this falls back to a
    /// close-delimited response and forces Connection: close.
    Status begin_chunked(uint16_t code, std::string_view reason,
                         const Headers& headers) noexcept;

    Status write(std::span<const uint8_t> data) noexcept;
    Status finish() noexcept;

private:
    friend class Server;
    enum class Mode : uint8_t { None, Fixed, Chunked, CloseDelimited };

    RequestContext(Connection& conn, const Request& req, BodyReader& body,
                   bool keep_alive) noexcept;

    Status begin_impl(uint16_t code, std::string_view reason, const Headers* headers,
                      std::string_view content_type, uint64_t content_length,
                      bool chunked) noexcept;
    Status send_plain(uint16_t code, std::string_view allow = {}) noexcept;
    Status check_reserved_headers(const Headers& headers) const noexcept;
    Status record_error(Status st) noexcept;
    Status write_all(std::span<const uint8_t> data) noexcept;

    Connection& conn_;
    const Request& req_;
    BodyReader& body_;
    Mode mode_ = Mode::None;
    uint16_t code_ = 0;
    uint64_t content_length_ = 0;
    uint64_t written_ = 0;
    bool started_ = false;
    bool finished_ = false;
    bool suppress_body_ = false;
    bool wire_chunked_ = false;
    bool keep_alive_ = true;
    bool upgraded_ = false;
    Status error_ = Status::Ok;
};

using Handler = function_ref<void(RequestContext&)>;

/// Native HTTP/1.1 server protocol engine over an already-connected Stream.
/// Accepting sockets belongs to the platform; handle_connection serves one
/// accepted stream until close/timeout/max_requests_per_connection.
class Server {
public:
    explicit Server(const ServerOptions& opts = {}) noexcept;

    /// Registers an exact path route (query ignored for matching). Duplicate
    /// method+path returns AlreadyExists; capacity exhaustion returns Full.
    Status add_route(Method method, std::string_view path, Handler handler) noexcept;
    void clear_routes() noexcept;
    size_t route_count() const noexcept;

    /// Serves one connection. Returns Ok after normal completion or when the
    /// peer closes cleanly; returns an I/O status if the stream was not open.
    Status handle_connection(hal::Stream& stream) noexcept;

private:
    struct Route {
        bool used = false;
        Method method = Method::Get;
        FixedString<COGITOR_HTTP_MAX_TARGET> path{};
        Handler handler{};
    };

    friend class RequestContext;
    Status dispatch(RequestContext& ctx) noexcept;
    Status send_error(Connection& conn, const Request& req, uint16_t code) noexcept;

    ServerOptions opts_;
    Route routes_[COGITOR_HTTP_MAX_ROUTES] = {};
};

} // namespace cogitor::http
