#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/sse/types.hpp"

namespace cogitor::sse {

using EventHandler = function_ref<void(const EventView&)>;

/// Incremental text/event-stream parser with fixed buffers. feed() accepts
/// arbitrary byte chunks (a line/event may span calls), strips an initial
/// UTF-8 BOM, handles CR/LF/CRLF endings, multi-line data, comments, id and
/// retry fields. Overflow or malformed field state is a sticky failure.
class Parser {
public:
    Parser() noexcept;

    void reset() noexcept;

    /// Consumes a chunk and calls handler for every event completed by it.
    /// Events containing no data field are not dispatched per the SSE spec.
    Status feed(std::span<const uint8_t> chunk, EventHandler handler = {}) noexcept;
    Status feed(std::string_view chunk, EventHandler handler = {}) noexcept;

    bool has_last_event_id() const noexcept { return !last_event_id_.empty(); }
    std::string_view last_event_id() const noexcept { return last_event_id_.view(); }
    bool retry_received() const noexcept { return has_retry_; }
    uint32_t retry_ms() const noexcept { return retry_ms_; }
    Status failure() const noexcept { return failure_; }

private:
    Status fail(Status status) noexcept;
    bool consume_byte(uint8_t byte, EventHandler handler) noexcept;
    void process_line(EventHandler handler) noexcept;
    void dispatch_event(EventHandler handler) noexcept;

    char line_[COGITOR_SSE_LINE_MAX] = {};
    size_t line_len_ = 0;
    uint8_t bom_state_ = 0;
    bool pending_cr_ = false;
    FixedString<COGITOR_SSE_EVENT_MAX> event_type_{};
    FixedString<COGITOR_SSE_DATA_MAX> data_{};
    bool data_pending_ = false;
    FixedString<COGITOR_SSE_ID_MAX> last_event_id_{};
    uint32_t retry_ms_ = 0;
    bool has_retry_ = false;
    Status failure_ = Status::Ok;
};

} // namespace cogitor::sse
