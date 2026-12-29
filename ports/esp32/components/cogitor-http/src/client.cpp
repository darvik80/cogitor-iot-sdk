#include "cogitor/http/client.hpp"

#include "cogitor/http/detail/http_internal.hpp"

namespace cogitor::http {

Client::Client(hal::Stream& stream, const ClientOptions& opts) noexcept
    : stream_(stream), opts_(opts), conn_(stream)
{
}

void Client::close() noexcept
{
    stream_.close();
    conn_.reset();
    host_.clear();
    port_ = 0;
    reusable_ = false;
    upgraded_ = false;
}

Status Client::open_if_needed(std::string_view host, uint16_t port) noexcept
{
    if (reusable_ && stream_.is_open() && port_ == port && host_.view() == host) {
        return Status::Ok;
    }
    if (stream_.is_open()) {
        stream_.close();
    }
    conn_.reset();
    reusable_ = false;
    if (host.empty() || port == 0u) {
        host_.clear();
        port_ = 0;
        return Status::InvalidArg;
    }
    if (!host_.assign(host)) {
        port_ = 0;
        return Status::Full;
    }
    port_ = port;
    const Status st = stream_.open(host, port, opts_.connect_timeout_ms);
    if (st != Status::Ok) {
        host_.clear();
        port_ = 0;
        return st;
    }
    return Status::Ok;
}

Status Client::send_request(const Request& request, bool add_connection_close,
                            bool add_connection_keep_alive,
                            bool add_content_length) noexcept
{
    Status st = detail::write_request_line(conn_, request.method_text(),
                                           request.target.view(), request.version);
    if (st != Status::Ok) {
        return st;
    }
    for (size_t i = 0; i < request.headers.size(); ++i) {
        const Header h = request.headers.at(i);
        st = detail::write_header(conn_, h.name, h.value);
        if (st != Status::Ok) {
            return st;
        }
    }
    if (add_connection_close) {
        st = conn_.write_text("Connection: close\r\n");
        if (st != Status::Ok) {
            return st;
        }
    }
    if (add_connection_keep_alive) {
        st = conn_.write_text("Connection: keep-alive\r\n");
        if (st != Status::Ok) {
            return st;
        }
    }
    if (add_content_length) {
        st = detail::write_content_length(conn_, request.body.size());
        if (st != Status::Ok) {
            return st;
        }
    }
    st = conn_.write_text("\r\n");
    if (st != Status::Ok) {
        return st;
    }
    if (!request.body.empty()) {
        st = conn_.write(request.body);
        if (st != Status::Ok) {
            return st;
        }
    }
    return Status::Ok;
}

Status Client::request(std::string_view host, uint16_t port, const Request& request,
                       Response& resp, BodySink sink) noexcept
{
    if (upgraded_) {
        return Status::Busy;
    }
    if (host.empty() || port == 0u) {
        return Status::InvalidArg;
    }
    if (host.size() > host_.capacity) {
        return Status::Full;
    }
    const std::string_view method = request.method_text();
    if (!detail::is_token(method)) {
        return Status::InvalidArg;
    }
    if (!detail::is_valid_target(request.target.view())) {
        return Status::InvalidArg;
    }
    const size_t host_count = request.headers.count("host");
    std::string_view host_value;
    if (host_count > 1u) {
        return Status::InvalidArg;
    }
    if (host_count == 0u) {
        if (request.version == Version::Http11) {
            return Status::InvalidArg;
        }
    } else {
        if (!request.headers.get("host", host_value) || host_value.empty()) {
            return Status::InvalidArg;
        }
    }
    if (request.headers.count("content-length") != 0u ||
        request.headers.count("transfer-encoding") != 0u) {
        return Status::InvalidArg;
    }

    const bool has_connection = request.headers.has("connection");
    const bool header_close = connection_has_token(request.headers, "close");
    const bool header_keep_alive = connection_has_token(request.headers, "keep-alive");
    bool add_close = false;
    bool add_keep_alive = false;
    if (!has_connection) {
        if (!opts_.keep_alive) {
            add_close = true;
        } else if (request.version == Version::Http10) {
            add_keep_alive = true;
        }
    }
    bool request_keep_alive = opts_.keep_alive && !header_close;
    if (request.version == Version::Http10) {
        request_keep_alive =
            request_keep_alive && (header_keep_alive || add_keep_alive);
    }
    const bool body_method = request.method == Method::Post || request.method == Method::Put ||
                             request.method == Method::Patch;
    const bool add_content_length = !request.body.empty() || body_method;

    Status st = open_if_needed(host, port);
    if (st != Status::Ok) {
        return st;
    }
    st = send_request(request, add_close, add_keep_alive, add_content_length);
    if (st != Status::Ok) {
        close();
        return st;
    }

    int interim = 0;
    for (;;) {
        st = read_response_head(conn_, resp, opts_.io_timeout_ms);
        if (st != Status::Ok) {
            close();
            return st;
        }
        if (resp.status >= 100u && resp.status < 200u) {
            if (resp.status == 101u) {
                close();
                return Status::Unsupported;
            }
            if (++interim > 4) {
                close();
                return Status::ParseError;
            }
            continue;
        }
        break;
    }

    const bool body_permitted =
        request.method != Method::Head && !is_bodyless_status(resp.status);
    BodyReader body(conn_, opts_.io_timeout_ms);
    st = body.init(resp.headers, body_permitted, body_permitted, opts_.max_body_bytes);
    if (st != Status::Ok) {
        close();
        return st;
    }
    if (sink) {
        uint8_t buffer[128] = {};
        while (!body.complete()) {
            const Result<size_t> result = body.read(buffer);
            if (!result.ok()) {
                close();
                return result.status();
            }
            if (result.value() == 0u) {
                break;
            }
            const Status sink_st =
                sink(std::span<const uint8_t>(buffer, result.value()));
            if (sink_st != Status::Ok) {
                close();
                return sink_st;
            }
        }
    } else {
        st = body.drain();
        if (st != Status::Ok) {
            close();
            return st;
        }
    }

    const bool response_close = connection_has_token(resp.headers, "close");
    bool response_keep_alive = false;
    if (resp.version == Version::Http11) {
        response_keep_alive = !response_close;
    } else {
        response_keep_alive =
            !response_close && connection_has_token(resp.headers, "keep-alive");
    }
    bool keep = opts_.keep_alive && request_keep_alive && response_keep_alive;
    if (body.kind() == BodyKind::CloseDelimited) {
        keep = false;
    }
    if (!keep) {
        close();
    } else {
        reusable_ = true;
    }
    return Status::Ok;
}

Status Client::upgrade(std::string_view host, uint16_t port, const Request& request,
                       Response& resp) noexcept
{
    if (upgraded_) {
        return Status::Busy;
    }
    if (host.empty() || port == 0u || host.size() > host_.capacity) {
        return host.size() > host_.capacity ? Status::Full : Status::InvalidArg;
    }
    if (request.version != Version::Http11) {
        return Status::InvalidArg;
    }
    const std::string_view method = request.method_text();
    if (!detail::is_token(method) || !detail::is_valid_target(request.target.view())) {
        return Status::InvalidArg;
    }
    if (!request.body.empty()) {
        return Status::InvalidArg;
    }
    const size_t host_count = request.headers.count("host");
    std::string_view host_value;
    if (host_count > 1u ||
        (host_count == 1u && (!request.headers.get("host", host_value) || host_value.empty()))) {
        return Status::InvalidArg;
    }
    if (host_count == 0u) {
        return Status::InvalidArg;
    }
    if (request.headers.count("content-length") != 0u ||
        request.headers.count("transfer-encoding") != 0u) {
        return Status::InvalidArg;
    }
    std::string_view upgrade_value;
    if (request.headers.count("upgrade") != 1u ||
        !request.headers.get("upgrade", upgrade_value) || upgrade_value.empty() ||
        !connection_has_token(request.headers, "upgrade")) {
        return Status::InvalidArg;
    }

    Status st = open_if_needed(host, port);
    if (st != Status::Ok) {
        return st;
    }
    st = send_request(request, false, false, false);
    if (st != Status::Ok) {
        close();
        return st;
    }

    int interim = 0;
    for (;;) {
        st = read_response_head(conn_, resp, opts_.io_timeout_ms);
        if (st != Status::Ok) {
            close();
            return st;
        }
        if (resp.status >= 100u && resp.status < 200u && resp.status != 101u) {
            if (++interim > 4) {
                close();
                return Status::ParseError;
            }
            continue;
        }
        break;
    }
    if (resp.status != 101u) {
        close();
        return Status::Ok;
    }
    if (resp.version != Version::Http11) {
        close();
        return Status::ParseError;
    }
    BodyFraming framing;
    st = parse_body_framing(resp.headers, framing);
    if (st != Status::Ok) {
        close();
        return st;
    }
    if (framing.kind != BodyKind::None) {
        close();
        return Status::ParseError;
    }
    reusable_ = false;
    upgraded_ = true;
    return Status::Ok;
}

} // namespace cogitor::http
