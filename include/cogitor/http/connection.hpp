#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/hal/stream.hpp"

namespace cogitor::http {

/// Buffered reader/writer around hal::Stream. Blocking with bounded timeouts;
/// only the Loop/owner thread calls it.
class Connection {
public:
    explicit Connection(hal::Stream& stream) noexcept;

    hal::Stream& stream() noexcept { return stream_; }
    const hal::Stream& stream() const noexcept { return stream_; }

    /// Returns bytes read (>0), Timeout when the stream has no data within the
    /// timeout, or Closed/IoError when the link is gone.
    Result<size_t> read_some(std::span<uint8_t> dst, uint32_t timeout_ms) noexcept;
    Status read_exact(std::span<uint8_t> dst, uint32_t timeout_ms) noexcept;

    /// Reads one CRLF-terminated line without the terminator. Bare LF, lone CR
    /// or LF after CR not preceded by CR are ParseError; overlong lines are Full.
    Status read_line(std::span<char> dst, size_t& len, uint32_t timeout_ms) noexcept;

    Status write(std::span<const uint8_t> data) noexcept;
    Status write_text(std::string_view text) noexcept;

    uint64_t bytes_consumed() const noexcept { return consumed_; }
    size_t buffered() const noexcept { return len_ - pos_; }
    bool has_buffered() const noexcept { return pos_ < len_; }
    void reset() noexcept;

private:
    Status fill(uint32_t timeout_ms) noexcept;
    Status read_byte(uint8_t& out, uint32_t timeout_ms) noexcept;

    hal::Stream& stream_;
    uint8_t rx_[COGITOR_HTTP_RX_BUF] = {};
    size_t pos_ = 0;
    size_t len_ = 0;
    uint64_t consumed_ = 0;
};

} // namespace cogitor::http
