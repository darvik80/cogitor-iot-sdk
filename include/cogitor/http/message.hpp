#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/http/connection.hpp"
#include "cogitor/http/headers.hpp"
#include "cogitor/http/types.hpp"

namespace cogitor::http {

struct Request {
    Method method = Method::Get;
    FixedString<COGITOR_HTTP_METHOD_MAX> custom_method{};
    FixedString<COGITOR_HTTP_MAX_TARGET> target{};
    Version version = Version::Http11;
    Headers headers{};
    /// Outgoing body span used by Client; incoming bodies are read via BodyReader.
    std::span<const uint8_t> body{};

    std::string_view method_text() const noexcept;
    Status set_method(std::string_view method) noexcept;
    Status set_target(std::string_view target) noexcept;
    std::string_view path() const noexcept;
    std::string_view query() const noexcept;
};

struct Response {
    Version version = Version::Http11;
    uint16_t status = status::Ok;
    FixedString<COGITOR_HTTP_MAX_REASON> reason{};
    Headers headers{};
};

/// Wire helpers for low-level use and tests. They do not add framing headers.
Status read_request_head(Connection& conn, Request& out, uint32_t timeout_ms) noexcept;
Status read_response_head(Connection& conn, Response& out, uint32_t timeout_ms) noexcept;
Status write_request_head(Connection& conn, const Request& request) noexcept;
Status write_response_head(Connection& conn, const Response& response) noexcept;

/// Parses Content-Length / Transfer-Encoding. Duplicate or conflicting framing
/// is ParseError; unknown transfer codings are Unsupported.
Status parse_body_framing(const Headers& headers, BodyFraming& out) noexcept;

/// True when any Connection header contains the token (case-insensitive).
bool connection_has_token(const Headers& headers, std::string_view token) noexcept;

/// Incremental HTTP/1.x body decoder. Content-Length, chunked (with trailers)
/// and close-delimited response bodies are supported. The buffer is not consumed
/// beyond the current body, so keep-alive reuse stays framed.
class BodyReader {
public:
    BodyReader(Connection& conn, uint32_t timeout_ms) noexcept;

    /// body_permitted=false for HEAD responses and 1xx/204/304. close_delimited
    /// selects "body until EOF" when a response has no CL/TE framing.
    Status init(const Headers& headers, bool body_permitted,
                bool close_delimited = false, uint64_t max_body_bytes = 0) noexcept;

    BodyKind kind() const noexcept { return framing_.kind; }
    uint64_t content_length() const noexcept
    {
        return framing_.kind == BodyKind::ContentLength ? framing_.length : 0;
    }
    bool complete() const noexcept
    {
        return state_ == State::Done && failure_ == Status::Ok;
    }
    Status failure() const noexcept { return failure_; }

    /// Streams the next body bytes. Returns 0 only once complete() is true.
    /// dst must be non-empty while the body is incomplete.
    Result<size_t> read(std::span<uint8_t> dst) noexcept;

    /// Reads and discards the rest of the body.
    Status drain() noexcept;

private:
    enum class State : uint8_t { Done, ContentLength, ChunkSize, ChunkData, ChunkCrlf, CloseDelimited };

    Status fail(Status st) noexcept;
    Status read_chunk_size(uint64_t& size) noexcept;
    Status read_chunk_crlf() noexcept;
    Status read_trailers() noexcept;

    Connection& conn_;
    uint32_t timeout_ms_;
    BodyFraming framing_{};
    State state_ = State::Done;
    uint64_t remaining_ = 0;
    uint64_t total_ = 0;
    uint64_t max_body_ = 0;
    Status failure_ = Status::Ok;
    char chunk_line_[COGITOR_HTTP_MAX_CHUNK_LINE] = {};
};

} // namespace cogitor::http
