#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/http/connection.hpp"
#include "cogitor/http/headers.hpp"
#include "cogitor/sse/parser.hpp"
#include "cogitor/sse/types.hpp"

namespace cogitor::sse {

struct ClientOptions {
    uint32_t connect_timeout_ms = 5000;
    uint32_t io_timeout_ms = 5000;
};

/// Blocking text/event-stream client over a plain or TLS hal::Stream. open()
/// sends a GET request with Accept: text/event-stream and streaming body
/// framing (chunked, Content-Length or close-delimited) is decoded
/// incrementally. receive() returns one dispatched event at a time; an idle
/// stream timeout leaves the connection usable.
class Client {
public:
    explicit Client(hal::Stream& stream,
                    const ClientOptions& opts = {}) noexcept;
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    /// Starts an SSE request. extra_headers must not contain reserved names.
    /// last_event_id, when non-empty, is sent as Last-Event-ID.
    Status open(std::string_view host, uint16_t port, std::string_view target,
                const http::Headers* extra_headers = nullptr,
                std::string_view last_event_id = {}) noexcept;

    Status receive(EventView& out) noexcept;
    Status receive(EventView& out, uint32_t timeout_ms) noexcept;

    /// Closes the transport immediately. Parser state (last event id, retry)
    /// remains readable until the next open().
    void close() noexcept;

    bool connected() const noexcept { return connected_; }
    bool finished() const noexcept { return finished_; }
    bool failed() const noexcept { return failure_ != Status::Ok; }
    Status failure() const noexcept { return failure_; }
    bool has_last_event_id() const noexcept { return parser_.has_last_event_id(); }
    std::string_view last_event_id() const noexcept { return parser_.last_event_id(); }
    bool retry_received() const noexcept { return parser_.retry_received(); }
    uint32_t retry_ms() const noexcept { return parser_.retry_ms(); }

private:
    enum class BodyMode : uint8_t { None, ContentLength, Chunked, CloseDelimited };
    enum class ChunkState : uint8_t { SizeLine, Data, DataCrlf, Trailers, Done };

    static constexpr size_t kWireLineMax =
        COGITOR_HTTP_MAX_LINE > COGITOR_HTTP_MAX_CHUNK_LINE ? COGITOR_HTTP_MAX_LINE
                                                            : COGITOR_HTTP_MAX_CHUNK_LINE;

    void on_event(const EventView& event) noexcept;
    Status fail(Status status) noexcept;
    Status read_body(std::span<uint8_t> dst, size_t& produced,
                     uint32_t timeout_ms) noexcept;
    Status read_line_incremental(size_t max_len, bool& done,
                                 uint32_t timeout_ms) noexcept;
    Status parse_chunk_size(size_t len) noexcept;

    hal::Stream& stream_;
    ClientOptions opts_;
    http::Connection conn_;
    Parser parser_;
    BodyMode mode_ = BodyMode::None;
    ChunkState chunk_state_ = ChunkState::SizeLine;
    uint64_t remaining_ = 0;
    bool connected_ = false;
    bool finished_ = false;
    bool body_done_ = false;
    Status failure_ = Status::Ok;

    char line_[kWireLineMax] = {};
    size_t line_len_ = 0;
    bool line_saw_cr_ = false;
    uint8_t crlf_read_ = 0;
    char crlf_[2] = {};
    size_t trailer_bytes_ = 0;
    size_t trailer_count_ = 0;

    uint8_t pending_[COGITOR_HTTP_RX_BUF] = {};
    size_t pending_pos_ = 0;
    size_t pending_len_ = 0;

    FixedString<COGITOR_SSE_EVENT_MAX> event_type_{};
    FixedString<COGITOR_SSE_DATA_MAX> event_data_{};
    FixedString<COGITOR_SSE_ID_MAX> event_id_{};
    EventView event_{};
    bool event_ready_ = false;
};

} // namespace cogitor::sse
