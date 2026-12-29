#include "cogitor/http/message.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

#include "cogitor/http/detail/http_internal.hpp"

namespace cogitor::http {

namespace detail {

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

bool is_field_value(std::string_view value) noexcept
{
    for (char raw : value) {
        const unsigned char c = static_cast<unsigned char>(raw);
        if (c == '\t') {
            continue;
        }
        if (c < 0x20u || c == 0x7Fu) {
            return false;
        }
    }
    return true;
}

bool is_reason_phrase(std::string_view value) noexcept
{
    return is_field_value(value);
}

bool is_valid_target(std::string_view target) noexcept
{
    if (target.empty()) {
        return false;
    }
    if (target == "*") {
        return true;
    }
    if (target.front() != '/') {
        return false;
    }
    for (char raw : target) {
        const unsigned char c = static_cast<unsigned char>(raw);
        if (c <= 0x20u || c >= 0x7Fu || c == '#' || c == '\\') {
            return false;
        }
    }
    return true;
}

bool is_valid_route_path(std::string_view path) noexcept
{
    return is_valid_target(path) && path != "*" && path.find('?') == std::string_view::npos;
}

Status validate_header_line(std::string_view line, std::string_view& name,
                            std::string_view& value) noexcept
{
    if (line.empty() || line.front() == ' ' || line.front() == '\t') {
        return Status::ParseError;
    }
    const size_t colon = line.find(':');
    if (colon == std::string_view::npos || colon == 0) {
        return Status::ParseError;
    }
    name = line.substr(0, colon);
    if (!is_token(name)) {
        return Status::ParseError;
    }
    value = line.substr(colon + 1);
    size_t begin = 0;
    while (begin < value.size() && (value[begin] == ' ' || value[begin] == '\t')) {
        ++begin;
    }
    size_t end = value.size();
    while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t')) {
        --end;
    }
    value = value.substr(begin, end - begin);
    if (!is_field_value(value)) {
        return Status::ParseError;
    }
    return Status::Ok;
}

Status write_request_line(Connection& conn, std::string_view method,
                          std::string_view target, Version version) noexcept
{
    if (!is_token(method) || !is_valid_target(target)) {
        return Status::InvalidArg;
    }
    Status st = conn.write_text(method);
    if (st != Status::Ok) {
        return st;
    }
    st = conn.write_text(" ");
    if (st != Status::Ok) {
        return st;
    }
    st = conn.write_text(target);
    if (st != Status::Ok) {
        return st;
    }
    st = conn.write_text(" ");
    if (st != Status::Ok) {
        return st;
    }
    st = conn.write_text(version_name(version));
    if (st != Status::Ok) {
        return st;
    }
    return conn.write_text("\r\n");
}

Status write_status_line(Connection& conn, Version version, uint16_t code,
                         std::string_view reason) noexcept
{
    if (code < 100u || code > 599u) {
        return Status::InvalidArg;
    }
    const std::string_view picked = reason.empty() ? std::string_view(reason_phrase(code)) : reason;
    if (!is_reason_phrase(picked)) {
        return Status::InvalidArg;
    }
    char num[4] = {
        static_cast<char>('0' + (code / 100u)),
        static_cast<char>('0' + ((code / 10u) % 10u)),
        static_cast<char>('0' + (code % 10u)),
        '\0',
    };
    Status st = conn.write_text(version_name(version));
    if (st != Status::Ok) {
        return st;
    }
    st = conn.write_text(" ");
    if (st != Status::Ok) {
        return st;
    }
    st = conn.write_text(std::string_view(num, 3));
    if (st != Status::Ok) {
        return st;
    }
    st = conn.write_text(" ");
    if (st != Status::Ok) {
        return st;
    }
    if (!picked.empty()) {
        st = conn.write_text(picked);
        if (st != Status::Ok) {
            return st;
        }
    }
    return conn.write_text("\r\n");
}

Status write_header(Connection& conn, std::string_view name,
                    std::string_view value) noexcept
{
    Status st = conn.write_text(name);
    if (st != Status::Ok) {
        return st;
    }
    st = conn.write_text(": ");
    if (st != Status::Ok) {
        return st;
    }
    st = conn.write_text(value);
    if (st != Status::Ok) {
        return st;
    }
    return conn.write_text("\r\n");
}

void format_u64(uint64_t value, char* out, size_t& len) noexcept
{
    char reversed[21] = {};
    size_t n = 0;
    do {
        reversed[n++] = static_cast<char>('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u);
    len = n;
    for (size_t i = 0; i < n; ++i) {
        out[i] = reversed[n - 1u - i];
    }
}

Status write_content_length(Connection& conn, uint64_t value) noexcept
{
    char digits[21] = {};
    size_t len = 0;
    format_u64(value, digits, len);
    Status st = conn.write_text("Content-Length: ");
    if (st != Status::Ok) {
        return st;
    }
    st = conn.write_text(std::string_view(digits, len));
    if (st != Status::Ok) {
        return st;
    }
    return conn.write_text("\r\n");
}

bool has_header_token(const Headers& headers, std::string_view name,
                      std::string_view token) noexcept
{
    for (size_t i = 0; i < headers.size(); ++i) {
        const Header h = headers.at(i);
        if (!ascii_iequals(h.name, name)) {
            continue;
        }
        size_t begin = 0;
        while (begin <= h.value.size()) {
            const size_t comma = h.value.find(',', begin);
            const size_t end = comma == std::string_view::npos ? h.value.size() : comma;
            std::string_view part = h.value.substr(begin, end - begin);
            while (!part.empty() && (part.front() == ' ' || part.front() == '\t')) {
                part.remove_prefix(1);
            }
            while (!part.empty() && (part.back() == ' ' || part.back() == '\t')) {
                part.remove_suffix(1);
            }
            if (ascii_iequals(part, token)) {
                return true;
            }
            if (comma == std::string_view::npos) {
                break;
            }
            begin = comma + 1u;
        }
    }
    return false;
}

} // namespace detail

const char* reason_phrase(uint16_t code) noexcept
{
    switch (code) {
    case 100: return "Continue";
    case 101: return "Switching Protocols";
    case 200: return "OK";
    case 201: return "Created";
    case 202: return "Accepted";
    case 203: return "Non-Authoritative Information";
    case 204: return "No Content";
    case 205: return "Reset Content";
    case 206: return "Partial Content";
    case 300: return "Multiple Choices";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 303: return "See Other";
    case 304: return "Not Modified";
    case 307: return "Temporary Redirect";
    case 308: return "Permanent Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 402: return "Payment Required";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 406: return "Not Acceptable";
    case 407: return "Proxy Authentication Required";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 410: return "Gone";
    case 411: return "Length Required";
    case 412: return "Precondition Failed";
    case 413: return "Payload Too Large";
    case 414: return "URI Too Long";
    case 415: return "Unsupported Media Type";
    case 416: return "Range Not Satisfiable";
    case 417: return "Expectation Failed";
    case 418: return "I'm a Teapot";
    case 422: return "Unprocessable Content";
    case 426: return "Upgrade Required";
    case 428: return "Precondition Required";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    case 505: return "HTTP Version Not Supported";
    case 511: return "Network Authentication Required";
    default: return "";
    }
}

std::string_view Request::method_text() const noexcept
{
    if (method != Method::Other) {
        return method_name(method);
    }
    return custom_method.view();
}

Status Request::set_method(std::string_view text) noexcept
{
    if (!detail::is_token(text)) {
        return Status::InvalidArg;
    }
    if (text.size() > custom_method.capacity) {
        return Status::Full;
    }
    custom_method.clear();
    if (text == "GET") {
        method = Method::Get;
    } else if (text == "HEAD") {
        method = Method::Head;
    } else if (text == "POST") {
        method = Method::Post;
    } else if (text == "PUT") {
        method = Method::Put;
    } else if (text == "PATCH") {
        method = Method::Patch;
    } else if (text == "DELETE") {
        method = Method::Delete;
    } else if (text == "OPTIONS") {
        method = Method::Options;
    } else {
        custom_method.assign(text);
        method = Method::Other;
    }
    return Status::Ok;
}

Status Request::set_target(std::string_view text) noexcept
{
    if (!detail::is_valid_target(text)) {
        return Status::InvalidArg;
    }
    if (!target.assign(text)) {
        return Status::Full;
    }
    return Status::Ok;
}

std::string_view Request::path() const noexcept
{
    const std::string_view view = target.view();
    const size_t mark = view.find('?');
    return mark == std::string_view::npos ? view : view.substr(0, mark);
}

std::string_view Request::query() const noexcept
{
    const std::string_view view = target.view();
    const size_t mark = view.find('?');
    return mark == std::string_view::npos ? std::string_view{} : view.substr(mark + 1u);
}

Status parse_body_framing(const Headers& headers, BodyFraming& out) noexcept
{
    out = BodyFraming{};
    const size_t te_count = headers.count("transfer-encoding");
    const size_t cl_count = headers.count("content-length");
    if (te_count > 1u || cl_count > 1u) {
        return Status::ParseError;
    }
    if (te_count == 1u) {
        if (cl_count != 0u) {
            return Status::ParseError;
        }
        std::string_view value;
        if (!headers.get("transfer-encoding", value) || value.empty()) {
            return Status::ParseError;
        }
        if (!detail::ascii_iequals(value, "chunked")) {
            return Status::Unsupported;
        }
        out.kind = BodyKind::Chunked;
        return Status::Ok;
    }
    if (cl_count == 1u) {
        std::string_view value;
        if (!headers.get("content-length", value) || value.empty()) {
            return Status::ParseError;
        }
        uint64_t length = 0;
        for (char raw : value) {
            const unsigned char c = static_cast<unsigned char>(raw);
            if (c < '0' || c > '9') {
                return Status::ParseError;
            }
            const uint64_t digit = static_cast<uint64_t>(c - '0');
            if (length > (std::numeric_limits<uint64_t>::max() - digit) / 10u) {
                return Status::ParseError;
            }
            length = length * 10u + digit;
        }
        out.kind = BodyKind::ContentLength;
        out.length = length;
        return Status::Ok;
    }
    out.kind = BodyKind::None;
    return Status::Ok;
}

bool connection_has_token(const Headers& headers, std::string_view token) noexcept
{
    return detail::has_header_token(headers, "connection", token);
}

namespace {

Status read_header_block(Connection& conn, Headers& headers, uint32_t timeout_ms) noexcept
{
    headers.clear();
    char line[COGITOR_HTTP_MAX_LINE] = {};
    size_t header_bytes = 0;
    for (;;) {
        size_t len = 0;
        Status st = conn.read_line(line, len, timeout_ms);
        if (st != Status::Ok) {
            return st;
        }
        if (len == 0u) {
            return Status::Ok;
        }
        if (header_bytes + len + 2u > COGITOR_HTTP_MAX_HEADER_BYTES) {
            return Status::Full;
        }
        if (headers.size() >= COGITOR_HTTP_MAX_HEADERS) {
            return Status::Full;
        }
        std::string_view name;
        std::string_view value;
        st = detail::validate_header_line(std::string_view(line, len), name, value);
        if (st != Status::Ok) {
            return st;
        }
        st = headers.add(name, value);
        if (st != Status::Ok) {
            return st == Status::Full ? Status::Full : Status::ParseError;
        }
        header_bytes += len + 2u;
    }
}

} // namespace

Status read_request_head(Connection& conn, Request& out, uint32_t timeout_ms) noexcept
{
    out = Request{};
    char line[COGITOR_HTTP_MAX_LINE] = {};
    size_t len = 0;
    Status st = conn.read_line(line, len, timeout_ms);
    if (st != Status::Ok) {
        return st;
    }
    const std::string_view start(line, len);
    const size_t sp1 = start.find(' ');
    if (sp1 == std::string_view::npos || sp1 == 0u) {
        return Status::ParseError;
    }
    const size_t sp2 = start.find(' ', sp1 + 1u);
    if (sp2 == std::string_view::npos || sp2 == sp1 + 1u) {
        return Status::ParseError;
    }
    if (start.find(' ', sp2 + 1u) != std::string_view::npos) {
        return Status::ParseError;
    }
    const std::string_view method = start.substr(0, sp1);
    const std::string_view target = start.substr(sp1 + 1u, sp2 - sp1 - 1u);
    const std::string_view version = start.substr(sp2 + 1u);
    st = out.set_method(method);
    if (st != Status::Ok) {
        return st == Status::Full ? Status::Full : Status::ParseError;
    }
    st = out.set_target(target);
    if (st != Status::Ok) {
        return st == Status::Full ? Status::Full : Status::ParseError;
    }
    if (version == "HTTP/1.1") {
        out.version = Version::Http11;
    } else if (version == "HTTP/1.0") {
        out.version = Version::Http10;
    } else {
        return Status::ParseError;
    }
    st = read_header_block(conn, out.headers, timeout_ms);
    if (st != Status::Ok) {
        return st;
    }
    return Status::Ok;
}

Status read_response_head(Connection& conn, Response& out, uint32_t timeout_ms) noexcept
{
    out = Response{};
    char line[COGITOR_HTTP_MAX_LINE] = {};
    size_t len = 0;
    Status st = conn.read_line(line, len, timeout_ms);
    if (st != Status::Ok) {
        return st;
    }
    const std::string_view start(line, len);
    const size_t sp = start.find(' ');
    if (sp == std::string_view::npos) {
        return Status::ParseError;
    }
    const std::string_view version = start.substr(0, sp);
    if (version == "HTTP/1.1") {
        out.version = Version::Http11;
    } else if (version == "HTTP/1.0") {
        out.version = Version::Http10;
    } else {
        return Status::ParseError;
    }
    const std::string_view rest = start.substr(sp + 1u);
    if (rest.size() < 3u || rest[0] < '0' || rest[0] > '9' || rest[1] < '0' ||
        rest[1] > '9' || rest[2] < '0' || rest[2] > '9') {
        return Status::ParseError;
    }
    const uint16_t code = static_cast<uint16_t>((rest[0] - '0') * 100 + (rest[1] - '0') * 10 +
                                                (rest[2] - '0'));
    if (code < 100u || code > 599u) {
        return Status::ParseError;
    }
    if (rest.size() > 3u && rest[3] != ' ') {
        return Status::ParseError;
    }
    const std::string_view reason = rest.size() > 4u ? rest.substr(4u) : std::string_view{};
    if (!detail::is_reason_phrase(reason)) {
        return Status::ParseError;
    }
    if (reason.size() > COGITOR_HTTP_MAX_REASON) {
        return Status::Full;
    }
    out.status = code;
    out.reason.assign(reason);
    st = read_header_block(conn, out.headers, timeout_ms);
    if (st != Status::Ok) {
        return st;
    }
    return Status::Ok;
}

Status write_request_head(Connection& conn, const Request& request) noexcept
{
    const std::string_view method = request.method_text();
    if (!detail::is_token(method)) {
        return Status::InvalidArg;
    }
    if (!detail::is_valid_target(request.target.view())) {
        return Status::InvalidArg;
    }
    Status st = detail::write_request_line(conn, method, request.target.view(), request.version);
    if (st != Status::Ok) {
        return st;
    }
    for (size_t i = 0; i < request.headers.size(); ++i) {
        const Header h = request.headers.at(i);
        st = detail::write_header(conn, h.name, h.value);
        if (st != Status::Ok) {
            return st;
        }
    }
    return conn.write_text("\r\n");
}

Status write_response_head(Connection& conn, const Response& response) noexcept
{
    Status st = detail::write_status_line(conn, response.version, response.status,
                                          response.reason.view());
    if (st != Status::Ok) {
        return st;
    }
    for (size_t i = 0; i < response.headers.size(); ++i) {
        const Header h = response.headers.at(i);
        st = detail::write_header(conn, h.name, h.value);
        if (st != Status::Ok) {
            return st;
        }
    }
    return conn.write_text("\r\n");
}

BodyReader::BodyReader(Connection& conn, uint32_t timeout_ms) noexcept
    : conn_(conn), timeout_ms_(timeout_ms)
{
}

Status BodyReader::fail(Status st) noexcept
{
    if (failure_ == Status::Ok) {
        failure_ = st;
    }
    return failure_;
}

Status BodyReader::init(const Headers& headers, bool body_permitted,
                        bool close_delimited, uint64_t max_body_bytes) noexcept
{
    framing_ = BodyFraming{};
    state_ = State::Done;
    remaining_ = 0;
    total_ = 0;
    max_body_ = max_body_bytes;
    failure_ = Status::Ok;

    BodyFraming framing;
    const Status st = parse_body_framing(headers, framing);
    if (st != Status::Ok) {
        return fail(st);
    }
    framing_ = framing;
    if (!body_permitted) {
        state_ = State::Done;
        return Status::Ok;
    }
    switch (framing.kind) {
    case BodyKind::None:
        if (close_delimited) {
            framing_.kind = BodyKind::CloseDelimited;
            state_ = State::CloseDelimited;
        } else {
            state_ = State::Done;
        }
        break;
    case BodyKind::ContentLength:
        if (max_body_ != 0u && framing.length > max_body_) {
            return fail(Status::Full);
        }
        remaining_ = framing.length;
        state_ = remaining_ == 0u ? State::Done : State::ContentLength;
        break;
    case BodyKind::Chunked:
        state_ = State::ChunkSize;
        break;
    case BodyKind::CloseDelimited:
        state_ = State::CloseDelimited;
        break;
    }
    return Status::Ok;
}

Status BodyReader::read_chunk_crlf() noexcept
{
    uint8_t crlf[2] = {};
    const Status st = conn_.read_exact(std::span<uint8_t>(crlf, sizeof(crlf)), timeout_ms_);
    if (st != Status::Ok) {
        return st;
    }
    return (crlf[0] == '\r' && crlf[1] == '\n') ? Status::Ok : Status::ParseError;
}

Status BodyReader::read_trailers() noexcept
{
    char line[COGITOR_HTTP_MAX_LINE] = {};
    size_t total_bytes = 0;
    size_t count = 0;
    for (;;) {
        size_t len = 0;
        Status st = conn_.read_line(line, len, timeout_ms_);
        if (st != Status::Ok) {
            return st;
        }
        if (len == 0u) {
            return Status::Ok;
        }
        if (total_bytes + len + 2u > COGITOR_HTTP_MAX_HEADER_BYTES) {
            return Status::Full;
        }
        if (count >= COGITOR_HTTP_MAX_HEADERS) {
            return Status::Full;
        }
        std::string_view name;
        std::string_view value;
        st = detail::validate_header_line(std::string_view(line, len), name, value);
        if (st != Status::Ok) {
            return st;
        }
        total_bytes += len + 2u;
        ++count;
    }
}

Status BodyReader::read_chunk_size(uint64_t& size) noexcept
{
    size = 0;
    size_t len = 0;
    Status st = conn_.read_line(std::span<char>(chunk_line_, sizeof(chunk_line_)), len,
                                timeout_ms_);
    if (st == Status::Full) {
        return Status::ParseError;
    }
    if (st != Status::Ok) {
        return st;
    }
    const std::string_view line(chunk_line_, len);
    if (line.empty()) {
        return Status::ParseError;
    }
    size_t i = 0;
    bool any = false;
    uint64_t value = 0;
    while (i < line.size()) {
        const char raw = line[i];
        uint8_t digit = 0;
        if (raw >= '0' && raw <= '9') {
            digit = static_cast<uint8_t>(raw - '0');
        } else if (raw >= 'a' && raw <= 'f') {
            digit = static_cast<uint8_t>(raw - 'a' + 10);
        } else if (raw >= 'A' && raw <= 'F') {
            digit = static_cast<uint8_t>(raw - 'A' + 10);
        } else {
            break;
        }
        any = true;
        if (value > (std::numeric_limits<uint64_t>::max() - digit) / 16u) {
            return Status::ParseError;
        }
        value = value * 16u + digit;
        ++i;
    }
    if (!any) {
        return Status::ParseError;
    }
    if (i < line.size()) {
        if (line[i] != ';') {
            return Status::ParseError;
        }
        ++i;
        for (; i < line.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(line[i]);
            if (c != '\t' && (c < 0x20u || c == 0x7Fu)) {
                return Status::ParseError;
            }
        }
    }
    if (value == 0u) {
        st = read_trailers();
        if (st != Status::Ok) {
            return st;
        }
        state_ = State::Done;
        size = 0;
        return Status::Ok;
    }
    if (max_body_ != 0u && value > max_body_ - total_) {
        return Status::Full;
    }
    size = value;
    return Status::Ok;
}

Result<size_t> BodyReader::read(std::span<uint8_t> dst) noexcept
{
    if (failure_ != Status::Ok) {
        return failure_;
    }
    if (state_ == State::Done) {
        return size_t{0};
    }
    if (dst.empty()) {
        return Status::InvalidArg;
    }

    for (;;) {
        if (state_ == State::ChunkCrlf) {
            const Status st = read_chunk_crlf();
            if (st != Status::Ok) {
                return fail(st);
            }
            state_ = State::ChunkSize;
            continue;
        }
        if (state_ == State::ChunkSize) {
            uint64_t size = 0;
            const Status st = read_chunk_size(size);
            if (st != Status::Ok) {
                return fail(st);
            }
            if (size == 0u) {
                return size_t{0};
            }
            remaining_ = size;
            state_ = State::ChunkData;
            continue;
        }
        break;
    }

    if (state_ == State::ContentLength) {
        const uint64_t want64 = std::min<uint64_t>(remaining_, dst.size());
        const Result<size_t> result = conn_.read_some(dst.first(static_cast<size_t>(want64)),
                                                      timeout_ms_);
        if (!result.ok()) {
            return fail(result.status());
        }
        remaining_ -= result.value();
        if (remaining_ == 0u) {
            state_ = State::Done;
        }
        return result.value();
    }

    if (state_ == State::ChunkData) {
        const uint64_t want64 = std::min<uint64_t>(remaining_, dst.size());
        const Result<size_t> result = conn_.read_some(dst.first(static_cast<size_t>(want64)),
                                                      timeout_ms_);
        if (!result.ok()) {
            return fail(result.status());
        }
        remaining_ -= result.value();
        total_ += result.value();
        if (remaining_ == 0u) {
            state_ = State::ChunkCrlf;
        }
        return result.value();
    }

    if (state_ == State::CloseDelimited) {
        size_t want = dst.size();
        if (max_body_ != 0u) {
            if (total_ >= max_body_) {
                uint8_t extra = 0;
                const Result<size_t> probe =
                    conn_.read_some(std::span<uint8_t>(&extra, 1u), timeout_ms_);
                if (!probe.ok()) {
                    if (probe.status() == Status::Closed) {
                        state_ = State::Done;
                        return size_t{0};
                    }
                    return fail(probe.status());
                }
                return fail(Status::Full);
            }
            const uint64_t left = max_body_ - total_;
            if (left < want) {
                want = static_cast<size_t>(left);
            }
        }
        const Result<size_t> result = conn_.read_some(dst.first(want), timeout_ms_);
        if (!result.ok()) {
            if (result.status() == Status::Closed) {
                state_ = State::Done;
                return size_t{0};
            }
            return fail(result.status());
        }
        total_ += result.value();
        return result.value();
    }

    return size_t{0};
}

Status BodyReader::drain() noexcept
{
    uint8_t scratch[64] = {};
    while (!complete()) {
        const Result<size_t> result = read(std::span<uint8_t>(scratch, sizeof(scratch)));
        if (!result.ok()) {
            return result.status();
        }
        if (result.value() == 0u) {
            break;
        }
    }
    return Status::Ok;
}

} // namespace cogitor::http
