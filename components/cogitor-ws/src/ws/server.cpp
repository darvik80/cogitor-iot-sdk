#include "cogitor/ws/server.hpp"

#include "cogitor/ws/handshake.hpp"

namespace cogitor::ws {

namespace {

bool ascii_iequals(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') {
            ca = static_cast<unsigned char>(ca + ('a' - 'A'));
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = static_cast<unsigned char>(cb + ('a' - 'A'));
        }
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

} // namespace

WebSocketServer::WebSocketServer(WebSocketHandler handler,
                                 const WebSocketServerOptions& opts) noexcept
    : handler_(handler), opts_(opts)
{
}

Status WebSocketServer::reject(http::RequestContext& ctx, uint16_t code,
                               const http::Headers* extra) noexcept
{
    if (extra == nullptr) {
        return ctx.send_text(code, http::reason_phrase(code));
    }
    return ctx.send(code, http::reason_phrase(code), *extra, {});
}

void WebSocketServer::on_request(http::RequestContext& ctx) noexcept
{
    (void)handle(ctx);
}

Status WebSocketServer::handle(http::RequestContext& ctx) noexcept
{
    if (!handler_) {
        return reject(ctx, http::status::InternalServerError);
    }
    const http::Request& req = ctx.request();
    if (req.method != http::Method::Get) {
        http::Headers extra;
        const Status hs = extra.add("Allow", "GET");
        if (hs != Status::Ok) {
            return hs;
        }
        return reject(ctx, http::status::MethodNotAllowed, &extra);
    }
    if (req.version != http::Version::Http11) {
        return reject(ctx, http::status::BadRequest);
    }
    if (req.headers.count("host") != 1u || !ctx.body_complete()) {
        return reject(ctx, http::status::BadRequest);
    }
    std::string_view upgrade_value;
    if (!http::connection_has_token(req.headers, "upgrade") ||
        req.headers.count("upgrade") != 1u ||
        !req.headers.get("upgrade", upgrade_value) ||
        !ascii_iequals(upgrade_value, "websocket")) {
        return reject(ctx, http::status::BadRequest);
    }
    const size_t version_count = req.headers.count("sec-websocket-version");
    if (version_count != 0u) {
        std::string_view version_value;
        if (version_count != 1u ||
            !req.headers.get("sec-websocket-version", version_value)) {
            return reject(ctx, http::status::BadRequest);
        }
        if (version_value != "13") {
            http::Headers extra;
            const Status hs = extra.add("Sec-WebSocket-Version", "13");
            if (hs != Status::Ok) {
                return hs;
            }
            return reject(ctx, 426u, &extra);
        }
    } else {
        http::Headers extra;
        const Status hs = extra.add("Sec-WebSocket-Version", "13");
        if (hs != Status::Ok) {
            return hs;
        }
        return reject(ctx, 426u, &extra);
    }
    std::string_view key;
    if (req.headers.count("sec-websocket-key") != 1u ||
        !req.headers.get("sec-websocket-key", key) || !is_valid_client_key(key)) {
        return reject(ctx, http::status::BadRequest);
    }
    char accept[kAcceptKeyChars + 1u] = {};
    const Status st = compute_accept_key(
        key, std::span<char>(accept, sizeof(accept)));
    if (st != Status::Ok) {
        return reject(ctx, http::status::BadRequest);
    }
    http::Headers response_headers;
    Status hs = response_headers.add("Upgrade", "websocket");
    if (hs == Status::Ok) {
        hs = response_headers.add("Connection", "Upgrade");
    }
    if (hs == Status::Ok) {
        hs = response_headers.add("Sec-WebSocket-Accept",
                                  std::string_view(accept, kAcceptKeyChars));
    }
    if (hs != Status::Ok) {
        return hs;
    }
    const Status us = ctx.send_upgrade(response_headers);
    if (us != Status::Ok) {
        return us;
    }

    Connection connection(ctx.connection(), Role::Server, opts_.io_timeout_ms);
    handler_(connection, req);
    if (connection.is_open() && !connection.close_sent()) {
        (void)connection.send_close(close_code::Normal);
    }
    return Status::Ok;
}

} // namespace cogitor::ws
