#pragma once

#include <cstdint>

#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/http/message.hpp"
#include "cogitor/http/server.hpp"
#include "cogitor/ws/connection.hpp"

namespace cogitor::ws {

struct WebSocketServerOptions {
    uint32_t io_timeout_ms = 5000;
};

using WebSocketHandler = function_ref<void(Connection&, const http::Request&)>;

/// HTTP upgrade endpoint for RFC 6455 servers. Register on_request() as a GET
/// route on an http::Server; the handler owns the connection until it returns.
/// The server closes the underlying stream after the request callback ends.
class WebSocketServer {
public:
    explicit WebSocketServer(WebSocketHandler handler,
                             const WebSocketServerOptions& opts = {}) noexcept;
    WebSocketServer(const WebSocketServer&) = delete;
    WebSocketServer& operator=(const WebSocketServer&) = delete;

    void on_request(http::RequestContext& ctx) noexcept;
    Status handle(http::RequestContext& ctx) noexcept;

private:
    Status reject(http::RequestContext& ctx, uint16_t code,
                  const http::Headers* extra = nullptr) noexcept;

    WebSocketHandler handler_;
    WebSocketServerOptions opts_;
};

} // namespace cogitor::ws
