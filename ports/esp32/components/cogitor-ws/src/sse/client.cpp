#include "cogitor/sse/client.hpp"

#include <algorithm>
#include <limits>

#include "cogitor/http/message.hpp"

#include "cogitor/http/detail/http_internal.hpp"
#include "../ws/ws_internal.hpp"

namespace cogitor::sse {

namespace {

std::string_view trim_ows(std::string_view value) noexcept
{
    size_t begin = 0;
    while (begin < value.size() &&
           (value[begin] == ' ' || value[begin] == '\t')) {
        ++begin;
    }
    size_t end = value.size();
    while (end > begin &&
           (value[end - 1u] == ' ' || value[end - 1u] == '\t')) {
        --end;
    }
    return value.substr(begin, end - begin);
}

bool reserved_for_client(std::string_view name) noexcept
{
    static constexpr std::string_view kReserved[] = {
        "host", "accept", "cache-control", "last-event-id",
        "content-length", "transfer-encoding", "connection",
    };
    for (std::string_view item : kReserved) {
        if (http::detail::ascii_iequals(name, item)) {
            return true;
        }
    }
    return false;
}

} // namespace

Client::Client(hal::Stream& stream, const ClientOptions& opts) noexcept
    : stream_(stream), opts_(opts), conn_(stream)
{
}

void Client::close() noexcept
{
    stream_.close();
    connected_ = false;
    pending_pos_ = 0;
    pending_len_ = 0;
    event_ready_ = false;
}

void Client::on_event(const EventView& event) noexcept
{
    if (!event_type_.assign(event.type) || !event_data_.assign(event.data) ||
        !event_id_.assign(event.id)) {
        return;
    }
    event_.type = event_type_.view();
    event_.data = event_data_.view();
    event_.id = event_id_.view();
    event_ready_ = true;
}

Status Client::fail(Status status) noexcept
{
    if (failure_ == Status::Ok) {
        failure_ = status;
    }
    connected_ = false;
    stream_.close();
    return status;
}

Status Client::open(std::string_view host, uint16_t port,
                    std::string_view target,
                    const http::Headers* extra_headers,
                    std::string_view last_event_id) noexcept
{
    if (target.empty()) {
        return Status::InvalidArg;
    }
    if (target.size() > COGITOR_HTTP_MAX_TARGET) {
        return Status::Full;
    }
    if (!http::detail::is_valid_target(target)) {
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
    Status st = ws::detail::format_authority(
        host, port, std::span<char>(authority, sizeof(authority)), authority_len);
    if (st != Status::Ok) {
        return st;
    }
    if (authority_len > COGITOR_HTTP_HOST_MAX) {
        return Status::Full;
    }
    st = headers.add("Host", std::string_view(authority, authority_len));
    if (st == Status::Ok) {
        st = headers.add("Accept", "text/event-stream");
    }
    if (st == Status::Ok) {
        st = headers.add("Cache-Control", "no-cache");
    }
    if (st == Status::Ok && !last_event_id.empty()) {
        st = headers.add("Last-Event-ID", last_event_id);
    }
    if (st != Status::Ok) {
        return st;
    }

    http::Request request;
    request.method = http::Method::Get;
    request.target.assign(target);
    request.headers = headers;

    close();
    conn_.reset();
    parser_.reset();
    failure_ = Status::Ok;
    finished_ = false;
    body_done_ = false;
    mode_ = BodyMode::None;
    chunk_state_ = ChunkState::SizeLine;
    remaining_ = 0;
    line_len_ = 0;
    line_saw_cr_ = false;
    crlf_read_ = 0;
    trailer_bytes_ = 0;
    trailer_count_ = 0;
    event_ = EventView{};

    st = stream_.open(host, port, opts_.connect_timeout_ms);
    if (st != Status::Ok) {
        return fail(st);
    }
    st = http::write_request_head(conn_, request);
    if (st != Status::Ok) {
        return fail(st);
    }

    http::Response response;
    int interim = 0;
    for (;;) {
        st = http::read_response_head(conn_, response, opts_.io_timeout_ms);
        if (st != Status::Ok) {
            return fail(st);
        }
        if (response.status >= 100u && response.status < 200u &&
            response.status != 101u) {
            if (++interim > 4) {
                return fail(Status::ParseError);
            }
            continue;
        }
        break;
    }
    if (response.status != http::status::Ok) {
        return fail(Status::Unsupported);
    }

    std::string_view content_type;
    if (response.headers.count("content-type") != 1u ||
        !response.headers.get("content-type", content_type)) {
        return fail(Status::ParseError);
    }
    const size_t semicolon = content_type.find(';');
    const std::string_view media_type = trim_ows(
        semicolon == std::string_view::npos ? content_type
                                            : content_type.substr(0, semicolon));
    if (!http::detail::ascii_iequals(media_type, "text/event-stream")) {
        return fail(Status::ParseError);
    }

    http::BodyFraming framing;
    st = http::parse_body_framing(response.headers, framing);
    if (st != Status::Ok) {
        return fail(st);
    }
    switch (framing.kind) {
    case http::BodyKind::ContentLength:
        mode_ = BodyMode::ContentLength;
        remaining_ = framing.length;
        body_done_ = remaining_ == 0u;
        break;
    case http::BodyKind::Chunked:
        mode_ = BodyMode::Chunked;
        chunk_state_ = ChunkState::SizeLine;
        break;
    case http::BodyKind::CloseDelimited:
    case http::BodyKind::None:
        mode_ = BodyMode::CloseDelimited;
        break;
    }
    connected_ = true;
    return Status::Ok;
}

Status Client::read_line_incremental(size_t max_len, bool& done,
                                     uint32_t timeout_ms) noexcept
{
    done = false;
    for (;;) {
        uint8_t byte = 0;
        const Result<size_t> result =
            conn_.read_some(std::span<uint8_t>(&byte, 1u), timeout_ms);
        if (!result.ok()) {
            return result.status();
        }
        if (line_saw_cr_) {
            if (byte != '\n') {
                return Status::ParseError;
            }
            line_saw_cr_ = false;
            done = true;
            return Status::Ok;
        }
        if (byte == '\r') {
            line_saw_cr_ = true;
            continue;
        }
        if (byte == '\n') {
            return Status::ParseError;
        }
        if (line_len_ >= max_len) {
            return Status::Full;
        }
        line_[line_len_++] = static_cast<char>(byte);
    }
}

Status Client::parse_chunk_size(size_t len) noexcept
{
    if (len == 0u) {
        return Status::ParseError;
    }
    size_t i = 0;
    bool any = false;
    uint64_t value = 0;
    while (i < len) {
        const char raw = line_[i];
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
    if (i < len) {
        if (line_[i] != ';') {
            return Status::ParseError;
        }
        ++i;
        for (; i < len; ++i) {
            const unsigned char c = static_cast<unsigned char>(line_[i]);
            if (c != '\t' && (c < 0x20u || c == 0x7Fu)) {
                return Status::ParseError;
            }
        }
    }
    if (value == 0u) {
        chunk_state_ = ChunkState::Trailers;
        trailer_bytes_ = 0;
        trailer_count_ = 0;
    } else {
        remaining_ = value;
        chunk_state_ = ChunkState::Data;
    }
    return Status::Ok;
}

Status Client::read_body(std::span<uint8_t> dst, size_t& produced,
                         uint32_t timeout_ms) noexcept
{
    produced = 0;
    if (mode_ == BodyMode::None || body_done_) {
        body_done_ = true;
        return Status::Ok;
    }
    if (mode_ == BodyMode::ContentLength) {
        if (remaining_ == 0u) {
            body_done_ = true;
            return Status::Ok;
        }
        const size_t want = static_cast<size_t>(
            std::min<uint64_t>(remaining_, dst.size()));
        const Result<size_t> result = conn_.read_some(dst.first(want), timeout_ms);
        if (!result.ok()) {
            if (result.status() == Status::Timeout) {
                return Status::Timeout;
            }
            return fail(result.status());
        }
        produced = result.value();
        remaining_ -= produced;
        if (remaining_ == 0u) {
            body_done_ = true;
        }
        return Status::Ok;
    }
    if (mode_ == BodyMode::CloseDelimited) {
        const Result<size_t> result = conn_.read_some(dst, timeout_ms);
        if (!result.ok()) {
            if (result.status() == Status::Timeout) {
                return Status::Timeout;
            }
            if (result.status() == Status::Closed) {
                body_done_ = true;
                return Status::Ok;
            }
            return fail(result.status());
        }
        produced = result.value();
        return Status::Ok;
    }

    for (;;) {
        if (chunk_state_ == ChunkState::Done) {
            body_done_ = true;
            return Status::Ok;
        }
        if (chunk_state_ == ChunkState::SizeLine) {
            bool done = false;
            Status st = read_line_incremental(COGITOR_HTTP_MAX_CHUNK_LINE, done,
                                              timeout_ms);
            if (st != Status::Ok) {
                if (st == Status::Timeout) {
                    return Status::Timeout;
                }
                return fail(st == Status::Full ? Status::ParseError : st);
            }
            st = parse_chunk_size(line_len_);
            line_len_ = 0;
            line_saw_cr_ = false;
            if (st != Status::Ok) {
                return fail(st);
            }
            continue;
        }
        if (chunk_state_ == ChunkState::Data) {
            if (remaining_ == 0u) {
                chunk_state_ = ChunkState::DataCrlf;
                crlf_read_ = 0;
                continue;
            }
            const size_t want = static_cast<size_t>(
                std::min<uint64_t>(remaining_, dst.size()));
            const Result<size_t> result =
                conn_.read_some(dst.first(want), timeout_ms);
            if (!result.ok()) {
                if (result.status() == Status::Timeout) {
                    return Status::Timeout;
                }
                return fail(result.status());
            }
            produced = result.value();
            remaining_ -= produced;
            if (remaining_ == 0u) {
                chunk_state_ = ChunkState::DataCrlf;
                crlf_read_ = 0;
            }
            return Status::Ok;
        }
        if (chunk_state_ == ChunkState::DataCrlf) {
            while (crlf_read_ < 2u) {
                const Result<size_t> result = conn_.read_some(
                    std::span<uint8_t>(
                        reinterpret_cast<uint8_t*>(&crlf_[crlf_read_]), 1u),
                    timeout_ms);
                if (!result.ok()) {
                    if (result.status() == Status::Timeout) {
                        return Status::Timeout;
                    }
                    return fail(result.status());
                }
                const char expected = crlf_read_ == 0u ? '\r' : '\n';
                if (crlf_[crlf_read_] != expected) {
                    return fail(Status::ParseError);
                }
                ++crlf_read_;
            }
            crlf_read_ = 0;
            chunk_state_ = ChunkState::SizeLine;
            line_len_ = 0;
            line_saw_cr_ = false;
            continue;
        }
        bool done = false;
        Status st = read_line_incremental(COGITOR_HTTP_MAX_LINE, done, timeout_ms);
        if (st != Status::Ok) {
            if (st == Status::Timeout) {
                return Status::Timeout;
            }
            return fail(st);
        }
        const size_t len = line_len_;
        if (len == 0u) {
            chunk_state_ = ChunkState::Done;
            body_done_ = true;
            return Status::Ok;
        }
        if (trailer_bytes_ + len + 2u > COGITOR_HTTP_MAX_HEADER_BYTES ||
            trailer_count_ >= COGITOR_HTTP_MAX_HEADERS) {
            return fail(Status::Full);
        }
        std::string_view name;
        std::string_view value;
        st = http::detail::validate_header_line(std::string_view(line_, len),
                                                name, value);
        if (st != Status::Ok) {
            return fail(Status::ParseError);
        }
        trailer_bytes_ += len + 2u;
        ++trailer_count_;
        line_len_ = 0;
        line_saw_cr_ = false;
    }
}

Status Client::receive(EventView& out) noexcept
{
    return receive(out, opts_.io_timeout_ms);
}

Status Client::receive(EventView& out, uint32_t timeout_ms) noexcept
{
    out = EventView{};
    if (failure_ != Status::Ok) {
        return failure_;
    }
    if (finished_ || !connected_) {
        return Status::Closed;
    }
    for (;;) {
        if (pending_pos_ < pending_len_) {
            const uint8_t byte = pending_[pending_pos_++];
            event_ready_ = false;
            event_ = EventView{};
            const Status st = parser_.feed(
                std::span<const uint8_t>(&byte, 1u),
                cogitor::bind<&Client::on_event>(this));
            if (st != Status::Ok) {
                return fail(st);
            }
            if (event_ready_) {
                out = event_;
                event_ready_ = false;
                return Status::Ok;
            }
            continue;
        }
        size_t produced = 0;
        const Status st = read_body(
            std::span<uint8_t>(pending_, sizeof(pending_)), produced, timeout_ms);
        if (st != Status::Ok) {
            return st;
        }
        if (produced == 0u) {
            finished_ = true;
            connected_ = false;
            stream_.close();
            return Status::Closed;
        }
        pending_pos_ = 0;
        pending_len_ = produced;
    }
}

} // namespace cogitor::sse
