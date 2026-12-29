#include "cogitor/http/server.hpp"

#include "cogitor/http/detail/http_internal.hpp"

namespace cogitor::http {

namespace {

std::span<const uint8_t> as_bytes(std::string_view text) noexcept
{
    return std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()),
                                    text.size());
}

size_t format_hex(uint64_t value, char* out) noexcept
{
    char reversed[16] = {};
    size_t len = 0;
    do {
        const uint8_t digit = static_cast<uint8_t>(value & 0xFu);
        reversed[len++] =
            digit < 10u ? static_cast<char>('0' + digit)
                        : static_cast<char>('a' + digit - 10u);
        value >>= 4u;
    } while (value != 0u);
    for (size_t i = 0; i < len; ++i) {
        out[i] = reversed[len - 1u - i];
    }
    return len;
}

} // namespace

RequestContext::RequestContext(Connection& conn, const Request& req, BodyReader& body,
                               bool keep_alive) noexcept
    : conn_(conn), req_(req), body_(body), keep_alive_(keep_alive)
{
}

bool RequestContext::close_after() const noexcept
{
    return !keep_alive_;
}

Result<size_t> RequestContext::read_body(std::span<uint8_t> dst) noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    return body_.read(dst);
}

Status RequestContext::discard_body() noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    return body_.drain();
}

Status RequestContext::record_error(Status st) noexcept
{
    if (error_ == Status::Ok) {
        error_ = st;
    }
    return error_;
}

Status RequestContext::write_all(std::span<const uint8_t> data) noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    const Status st = conn_.write(data);
    if (st != Status::Ok) {
        return record_error(st);
    }
    return Status::Ok;
}

Status RequestContext::check_reserved_headers(const Headers& headers) const noexcept
{
    if (headers.has("content-length") || headers.has("transfer-encoding") ||
        headers.has("connection")) {
        return Status::InvalidArg;
    }
    return Status::Ok;
}

Status RequestContext::begin_impl(uint16_t code, std::string_view reason,
                                  const Headers* headers, std::string_view content_type,
                                  uint64_t content_length, bool chunked) noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if (started_ || finished_) {
        return Status::Busy;
    }
    if (code < 200u || code > 599u) {
        return Status::InvalidArg;
    }
    if (!detail::is_reason_phrase(reason)) {
        return Status::InvalidArg;
    }
    if (reason.size() > COGITOR_HTTP_MAX_REASON) {
        return Status::Full;
    }
    if (!content_type.empty() && !detail::is_field_value(content_type)) {
        return Status::InvalidArg;
    }
    if (headers != nullptr) {
        const Status hs = check_reserved_headers(*headers);
        if (hs != Status::Ok) {
            return hs;
        }
    }
    const bool bodyless = is_bodyless_status(code);
    if (bodyless && (chunked || content_length != 0u)) {
        return Status::InvalidArg;
    }
    if (body_.failure() != Status::Ok || !body_.complete()) {
        keep_alive_ = false;
    }

    started_ = true;
    code_ = code;
    suppress_body_ = req_.method == Method::Head || bodyless;
    if (chunked) {
        if (req_.version == Version::Http10) {
            mode_ = Mode::CloseDelimited;
            keep_alive_ = false;
            wire_chunked_ = false;
        } else {
            mode_ = Mode::Chunked;
            wire_chunked_ = !suppress_body_;
        }
    } else {
        mode_ = Mode::Fixed;
        content_length_ = content_length;
        wire_chunked_ = false;
    }

    Status st = detail::write_status_line(conn_, req_.version, code, reason);
    if (st != Status::Ok) {
        return record_error(st);
    }
    if (!content_type.empty() && !bodyless) {
        st = detail::write_header(conn_, "Content-Type", content_type);
        if (st != Status::Ok) {
            return record_error(st);
        }
    }
    if (headers != nullptr) {
        for (size_t i = 0; i < headers->size(); ++i) {
            const Header h = headers->at(i);
            st = detail::write_header(conn_, h.name, h.value);
            if (st != Status::Ok) {
                return record_error(st);
            }
        }
    }
    if (!bodyless) {
        if (mode_ == Mode::Fixed) {
            st = detail::write_content_length(conn_, content_length_);
            if (st != Status::Ok) {
                return record_error(st);
            }
        } else if (mode_ == Mode::Chunked) {
            st = detail::write_header(conn_, "Transfer-Encoding", "chunked");
            if (st != Status::Ok) {
                return record_error(st);
            }
        }
    }
    st = detail::write_header(conn_, "Connection", keep_alive_ ? "keep-alive" : "close");
    if (st != Status::Ok) {
        return record_error(st);
    }
    st = conn_.write_text("\r\n");
    if (st != Status::Ok) {
        return record_error(st);
    }
    return Status::Ok;
}

Status RequestContext::send(uint16_t code, std::string_view reason,
                            const Headers& headers,
                            std::span<const uint8_t> body) noexcept
{
    Status st = begin_fixed(code, reason, headers, body.size());
    if (st != Status::Ok) {
        return st;
    }
    st = write(body);
    if (st != Status::Ok) {
        return st;
    }
    return finish();
}

Status RequestContext::send_text(uint16_t code, std::string_view body) noexcept
{
    return send_text(code, std::string_view{}, body);
}

Status RequestContext::send_text(uint16_t code, std::string_view reason,
                                 std::string_view body,
                                 std::string_view content_type) noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if (started_ || finished_) {
        return Status::Busy;
    }
    const Status st = begin_impl(code, reason, nullptr, content_type, body.size(), false);
    if (st != Status::Ok) {
        return st;
    }
    const Status w = write(as_bytes(body));
    if (w != Status::Ok) {
        return w;
    }
    return finish();
}

Status RequestContext::send_upgrade(const Headers& headers) noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if (started_ || finished_) {
        return Status::Busy;
    }
    if (req_.version != Version::Http11) {
        return Status::InvalidArg;
    }
    if (body_.failure() != Status::Ok || !body_.complete()) {
        return Status::InvalidArg;
    }
    if (headers.has("content-length") || headers.has("transfer-encoding")) {
        return Status::InvalidArg;
    }
    std::string_view upgrade_value;
    if (!connection_has_token(headers, "upgrade") ||
        headers.count("upgrade") != 1u ||
        !headers.get("upgrade", upgrade_value) || upgrade_value.empty()) {
        return Status::InvalidArg;
    }

    Status st = detail::write_status_line(conn_, Version::Http11, 101u,
                                          reason_phrase(101u));
    if (st != Status::Ok) {
        return record_error(st);
    }
    for (size_t i = 0; i < headers.size(); ++i) {
        const Header h = headers.at(i);
        st = detail::write_header(conn_, h.name, h.value);
        if (st != Status::Ok) {
            return record_error(st);
        }
    }
    st = conn_.write_text("\r\n");
    if (st != Status::Ok) {
        return record_error(st);
    }
    started_ = true;
    finished_ = true;
    upgraded_ = true;
    keep_alive_ = false;
    code_ = 101u;
    return Status::Ok;
}

Status RequestContext::begin_fixed(uint16_t code, std::string_view reason,
                                   const Headers& headers,
                                   uint64_t content_length) noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if (started_ || finished_) {
        return Status::Busy;
    }
    return begin_impl(code, reason, &headers, {}, content_length, false);
}

Status RequestContext::begin_chunked(uint16_t code, std::string_view reason,
                                     const Headers& headers) noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if (started_ || finished_) {
        return Status::Busy;
    }
    return begin_impl(code, reason, &headers, {}, 0, true);
}

Status RequestContext::write(std::span<const uint8_t> data) noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if (!started_) {
        return Status::InvalidArg;
    }
    if (finished_) {
        return Status::Busy;
    }
    if (data.empty()) {
        return Status::Ok;
    }
    if (mode_ == Mode::Fixed) {
        if (written_ > content_length_ || data.size() > content_length_ - written_) {
            return record_error(Status::Full);
        }
        if (!suppress_body_) {
            const Status st = write_all(data);
            if (st != Status::Ok) {
                return st;
            }
        }
        written_ += data.size();
        return Status::Ok;
    }
    if (mode_ == Mode::Chunked) {
        if (suppress_body_) {
            written_ += data.size();
            return Status::Ok;
        }
        char prefix[24] = {};
        size_t len = format_hex(static_cast<uint64_t>(data.size()), prefix);
        prefix[len++] = '\r';
        prefix[len++] = '\n';
        Status st = write_all(std::span<const uint8_t>(
            reinterpret_cast<const uint8_t*>(prefix), len));
        if (st != Status::Ok) {
            return st;
        }
        st = write_all(data);
        if (st != Status::Ok) {
            return st;
        }
        const char crlf[2] = {'\r', '\n'};
        st = write_all(std::span<const uint8_t>(
            reinterpret_cast<const uint8_t*>(crlf), sizeof(crlf)));
        if (st != Status::Ok) {
            return st;
        }
        written_ += data.size();
        return Status::Ok;
    }
    if (suppress_body_) {
        written_ += data.size();
        return Status::Ok;
    }
    const Status st = write_all(data);
    if (st != Status::Ok) {
        return st;
    }
    written_ += data.size();
    return Status::Ok;
}

Status RequestContext::finish() noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if (!started_) {
        return Status::InvalidArg;
    }
    if (finished_) {
        return Status::Busy;
    }
    if (mode_ == Mode::Fixed) {
        if (written_ != content_length_) {
            return record_error(Status::InvalidArg);
        }
    } else if (mode_ == Mode::Chunked) {
        if (!suppress_body_ && wire_chunked_) {
            const char end_chunk[5] = {'0', '\r', '\n', '\r', '\n'};
            const Status st = write_all(std::span<const uint8_t>(
                reinterpret_cast<const uint8_t*>(end_chunk), sizeof(end_chunk)));
            if (st != Status::Ok) {
                return st;
            }
        }
    } else if (mode_ == Mode::CloseDelimited) {
        keep_alive_ = false;
    }
    finished_ = true;
    return Status::Ok;
}

Status RequestContext::send_plain(uint16_t code, std::string_view allow) noexcept
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if (started_ || finished_) {
        return Status::Busy;
    }
    Headers headers;
    if (!allow.empty()) {
        const Status hst = headers.add("Allow", allow);
        if (hst != Status::Ok) {
            return hst;
        }
    }
    const std::string_view body_text(reason_phrase(code));
    const Status st = begin_impl(code, std::string_view{}, &headers,
                                 "text/plain; charset=utf-8", body_text.size(), false);
    if (st != Status::Ok) {
        return st;
    }
    const Status w = write(as_bytes(body_text));
    if (w != Status::Ok) {
        return w;
    }
    return finish();
}

Server::Server(const ServerOptions& opts) noexcept : opts_(opts) {}

Status Server::add_route(Method method, std::string_view path, Handler handler) noexcept
{
    if (method == Method::Other || !detail::is_valid_route_path(path) || !handler) {
        return Status::InvalidArg;
    }
    if (path.size() > COGITOR_HTTP_MAX_TARGET) {
        return Status::Full;
    }
    size_t free_index = COGITOR_HTTP_MAX_ROUTES;
    for (size_t i = 0; i < COGITOR_HTTP_MAX_ROUTES; ++i) {
        if (routes_[i].used) {
            if (routes_[i].method == method && routes_[i].path.view() == path) {
                return Status::AlreadyExists;
            }
        } else if (free_index == COGITOR_HTTP_MAX_ROUTES) {
            free_index = i;
        }
    }
    if (free_index == COGITOR_HTTP_MAX_ROUTES) {
        return Status::Full;
    }
    Route& route = routes_[free_index];
    route.used = true;
    route.method = method;
    route.path.assign(path);
    route.handler = handler;
    return Status::Ok;
}

void Server::clear_routes() noexcept
{
    for (Route& route : routes_) {
        route = Route{};
    }
}

size_t Server::route_count() const noexcept
{
    size_t count = 0;
    for (const Route& route : routes_) {
        if (route.used) {
            ++count;
        }
    }
    return count;
}

Status Server::dispatch(RequestContext& ctx) noexcept
{
    const Request& req = ctx.request();
    if (req.method == Method::Other) {
        return ctx.send_plain(status::NotImplemented);
    }
    const std::string_view path = req.path();
    Route* chosen = nullptr;
    Route* head_route = nullptr;
    bool path_exists = false;
    for (Route& route : routes_) {
        if (!route.used || route.path.view() != path) {
            continue;
        }
        path_exists = true;
        if (route.method == req.method) {
            chosen = &route;
            break;
        }
        if (req.method == Method::Head && route.method == Method::Get &&
            head_route == nullptr) {
            head_route = &route;
        }
    }
    if (chosen == nullptr) {
        chosen = head_route;
    }
    if (chosen == nullptr) {
        if (!path_exists) {
            return ctx.send_plain(status::NotFound);
        }
        constexpr Method kAllowed[] = {Method::Get,    Method::Head,
                                       Method::Post,   Method::Put,
                                       Method::Patch,  Method::Delete,
                                       Method::Options};
        FixedString<64> allow;
        bool first = true;
        for (Method method : kAllowed) {
            bool supported = false;
            for (const Route& route : routes_) {
                if (!route.used || route.path.view() != path) {
                    continue;
                }
                if (route.method == method ||
                    (method == Method::Head && route.method == Method::Get)) {
                    supported = true;
                    break;
                }
            }
            if (!supported) {
                continue;
            }
            if (!first) {
                allow.append(", ");
            }
            allow.append(method_name(method));
            first = false;
        }
        return ctx.send_plain(status::MethodNotAllowed, allow.view());
    }
    chosen->handler(ctx);
    return Status::Ok;
}

Status Server::send_error(Connection& conn, const Request& req, uint16_t code) noexcept
{
    BodyReader body(conn, opts_.io_timeout_ms);
    RequestContext ctx(conn, req, body, false);
    return ctx.send_plain(code);
}

Status Server::handle_connection(hal::Stream& stream) noexcept
{
    if (!stream.is_open()) {
        return Status::Closed;
    }
    Connection conn(stream);
    uint32_t served = 0;
    for (;;) {
        const uint64_t before = conn.bytes_consumed();
        Request req;
        Status st = read_request_head(conn, req, opts_.io_timeout_ms);
        if (st != Status::Ok) {
            if (st == Status::Timeout && conn.bytes_consumed() == before) {
                stream.close();
                return Status::Ok;
            }
            if (st == Status::Closed || st == Status::IoError) {
                stream.close();
                return Status::Ok;
            }
            uint16_t code = status::BadRequest;
            if (st == Status::Timeout) {
                code = status::RequestTimeout;
            } else if (st == Status::Full) {
                code = status::RequestHeaderFieldsTooLarge;
            }
            (void)send_error(conn, req, code);
            stream.close();
            return Status::Ok;
        }

        const size_t host_count = req.headers.count("host");
        std::string_view host_value;
        bool bad_host = false;
        if (host_count > 1u) {
            bad_host = true;
        } else if (host_count == 1u) {
            if (!req.headers.get("host", host_value) || host_value.empty()) {
                bad_host = true;
            }
        } else if (req.version == Version::Http11) {
            bad_host = true;
        }
        if (bad_host) {
            (void)send_error(conn, req, status::BadRequest);
            stream.close();
            return Status::Ok;
        }

        BodyReader body(conn, opts_.io_timeout_ms);
        st = body.init(req.headers, true, false, opts_.max_body_bytes);
        if (st != Status::Ok) {
            uint16_t code = status::BadRequest;
            if (st == Status::Unsupported) {
                code = status::NotImplemented;
            } else if (st == Status::Full) {
                code = status::PayloadTooLarge;
            }
            (void)send_error(conn, req, code);
            stream.close();
            return Status::Ok;
        }
        if (req.version == Version::Http10 && body.kind() == BodyKind::Chunked) {
            (void)send_error(conn, req, status::BadRequest);
            stream.close();
            return Status::Ok;
        }

        const size_t expect_count = req.headers.count("expect");
        if (expect_count != 0u) {
            std::string_view expect_value;
            const bool ok_expect =
                expect_count == 1u && req.version == Version::Http11 &&
                req.headers.get("expect", expect_value) &&
                detail::ascii_iequals(expect_value, "100-continue");
            if (!ok_expect) {
                (void)send_error(conn, req, status::ExpectationFailed);
                stream.close();
                return Status::Ok;
            }
            st = conn.write_text("HTTP/1.1 100 Continue\r\n\r\n");
            if (st != Status::Ok) {
                stream.close();
                return Status::Ok;
            }
        }

        bool keep_alive = opts_.keep_alive;
        if (req.version == Version::Http11) {
            if (connection_has_token(req.headers, "close")) {
                keep_alive = false;
            }
        } else {
            keep_alive = keep_alive && connection_has_token(req.headers, "keep-alive") &&
                         !connection_has_token(req.headers, "close");
        }
        ++served;
        if (opts_.max_requests_per_connection != 0u &&
            served >= opts_.max_requests_per_connection) {
            keep_alive = false;
        }

        RequestContext ctx(conn, req, body, keep_alive);
        (void)dispatch(ctx);
        if (ctx.upgraded_) {
            stream.close();
            return Status::Ok;
        }
        if (!ctx.started_) {
            uint16_t code = status::InternalServerError;
            const Status failure = body.failure();
            if (failure == Status::Full) {
                code = status::PayloadTooLarge;
            } else if (failure == Status::ParseError) {
                code = status::BadRequest;
            } else if (failure == Status::Timeout) {
                code = status::RequestTimeout;
            } else if (failure == Status::Unsupported) {
                code = status::NotImplemented;
            }
            (void)ctx.send_plain(code);
        }
        if (ctx.error_ != Status::Ok || !ctx.finished_ || !ctx.keep_alive_ ||
            !body.complete() || body.failure() != Status::Ok) {
            stream.close();
            return Status::Ok;
        }
    }
}

} // namespace cogitor::http
