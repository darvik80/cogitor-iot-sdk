#include "cogitor/ws/client.hpp"

#include <cstring>

#include "cogitor/ws/handshake.hpp"
#include "ws_internal.hpp"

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

bool is_token(std::string_view value) noexcept
{
    if (value.empty()) {
        return false;
    }
    for (char raw : value) {
        const unsigned char c = static_cast<unsigned char>(raw);
        const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool digit = c >= '0' && c <= '9';
        bool special = false;
        switch (c) {
        case '!': case '#': case '$': case '%': case '&': case '\'':
        case '*': case '+': case '-': case '.': case '^': case '_':
        case '`': case '|': case '~':
            special = true;
            break;
        default:
            break;
        }
        if (!alpha && !digit && !special) {
            return false;
        }
    }
    return true;
}

bool reserved_for_client(std::string_view name) noexcept
{
    static constexpr std::string_view kReserved[] = {
        "host", "upgrade", "connection", "sec-websocket-key",
        "sec-websocket-version", "sec-websocket-protocol",
        "sec-websocket-extensions", "content-length", "transfer-encoding",
    };
    for (std::string_view item : kReserved) {
        if (ascii_iequals(name, item)) {
            return true;
        }
    }
    return false;
}

} // namespace

WebSocketClient::WebSocketClient(hal::Stream& stream,
                                 const WebSocketClientOptions& opts) noexcept
    : stream_(stream),
      opts_(opts),
      http_(stream, http::ClientOptions{opts.connect_timeout_ms, opts.io_timeout_ms,
                                        0u, false}),
      ws_(http_.connection(), Role::Client, opts.io_timeout_ms)
{
}

Status WebSocketClient::connect(std::string_view host, uint16_t port,
                                std::string_view target,
                                const http::Headers* extra_headers,
                                std::string_view subprotocol) noexcept
{
    if (target.empty() || target.size() > COGITOR_HTTP_MAX_TARGET) {
        return target.empty() ? Status::InvalidArg : Status::Full;
    }
    if (!subprotocol.empty() && !is_token(subprotocol)) {
        return Status::InvalidArg;
    }
    http::Headers headers;
    if (extra_headers != nullptr) {
        for (size_t i = 0; i < extra_headers->size(); ++i) {
            const http::Header h = extra_headers->at(i);
            if (reserved_for_client(h.name)) {
                return Status::InvalidArg;
            }
            const Status st = headers.add(h.name, h.value);
            if (st != Status::Ok) {
                return st;
            }
        }
    }
    char authority[COGITOR_HTTP_HOST_MAX + 8u] = {};
    size_t authority_len = 0;
    Status st = detail::format_authority(host, port,
                                         std::span<char>(authority, sizeof(authority)),
                                         authority_len);
    if (st != Status::Ok) {
        return st;
    }
    if (authority_len > COGITOR_HTTP_HOST_MAX) {
        return Status::Full;
    }
    char key[kClientKeyChars + 1u] = {};
    st = generate_client_key(std::span<char>(key, sizeof(key)));
    if (st != Status::Ok) {
        return st;
    }
    char accept[kAcceptKeyChars + 1u] = {};
    st = compute_accept_key(std::string_view(key, kClientKeyChars),
                            std::span<char>(accept, sizeof(accept)));
    if (st != Status::Ok) {
        return st;
    }

    st = headers.set("Host", std::string_view(authority, authority_len));
    if (st == Status::Ok) {
        st = headers.set("Upgrade", "websocket");
    }
    if (st == Status::Ok) {
        st = headers.set("Connection", "Upgrade");
    }
    if (st == Status::Ok) {
        st = headers.set("Sec-WebSocket-Key", std::string_view(key, kClientKeyChars));
    }
    if (st == Status::Ok) {
        st = headers.set("Sec-WebSocket-Version", "13");
    }
    if (st == Status::Ok && !subprotocol.empty()) {
        st = headers.set("Sec-WebSocket-Protocol", subprotocol);
    }
    if (st != Status::Ok) {
        return st;
    }

    http::Request request;
    request.method = http::Method::Get;
    if (!request.target.assign(target)) {
        return Status::Full;
    }
    request.headers = headers;

    http_.close();
    ws_.reset();
    connected_ = false;

    http::Response response;
    st = http_.upgrade(host, port, request, response);
    if (st != Status::Ok) {
        return st;
    }
    if (response.status != 101u) {
        http_.close();
        return Status::Unsupported;
    }

    std::string_view value;
    bool valid = response.version == http::Version::Http11 &&
                 response.headers.count("upgrade") == 1u &&
                 response.headers.get("upgrade", value) &&
                 ascii_iequals(value, "websocket") &&
                 http::connection_has_token(response.headers, "upgrade") &&
                 response.headers.count("sec-websocket-accept") == 1u &&
                 response.headers.get("sec-websocket-accept", value) &&
                 value == std::string_view(accept, kAcceptKeyChars) &&
                 response.headers.count("sec-websocket-extensions") == 0u;
    if (valid) {
        const size_t protocol_count = response.headers.count("sec-websocket-protocol");
        if (protocol_count > 1u) {
            valid = false;
        } else if (protocol_count == 1u) {
            valid = !subprotocol.empty() &&
                    response.headers.get("sec-websocket-protocol", value) &&
                    value == subprotocol;
        }
    }
    if (!valid) {
        http_.close();
        return Status::ParseError;
    }
    connected_ = true;
    return Status::Ok;
}

Status WebSocketClient::send_text(std::string_view text) noexcept
{
    return connected_ ? ws_.send_text(text) : Status::Closed;
}

Status WebSocketClient::send_binary(std::span<const uint8_t> payload) noexcept
{
    return connected_ ? ws_.send_binary(payload) : Status::Closed;
}

Status WebSocketClient::send_ping(std::span<const uint8_t> payload) noexcept
{
    return connected_ ? ws_.send_ping(payload) : Status::Closed;
}

Status WebSocketClient::send_pong(std::span<const uint8_t> payload) noexcept
{
    return connected_ ? ws_.send_pong(payload) : Status::Closed;
}

Status WebSocketClient::send_close(uint16_t code, std::string_view reason) noexcept
{
    return connected_ ? ws_.send_close(code, reason) : Status::Closed;
}

Status WebSocketClient::send_close_empty() noexcept
{
    return connected_ ? ws_.send_close_empty() : Status::Closed;
}

Status WebSocketClient::receive(MessageView& out, uint32_t timeout_ms) noexcept
{
    if (!connected_) {
        return Status::Closed;
    }
    const Status st = ws_.receive(out, timeout_ms);
    if (st != Status::Ok && st != Status::Timeout) {
        connected_ = false;
    }
    return st;
}

Status WebSocketClient::receive(MessageView& out) noexcept
{
    return receive(out, opts_.io_timeout_ms);
}

void WebSocketClient::close() noexcept
{
    http_.close();
    connected_ = false;
}

} // namespace cogitor::ws
