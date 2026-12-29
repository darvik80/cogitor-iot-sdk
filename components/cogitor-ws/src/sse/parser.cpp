#include "cogitor/sse/parser.hpp"

#include <limits>

namespace cogitor::sse {

namespace {

constexpr std::string_view kDefaultEventType = "message";

bool parse_retry(std::string_view value, uint32_t& out) noexcept
{
    if (value.empty()) {
        return false;
    }
    uint32_t result = 0;
    for (char raw : value) {
        if (raw < '0' || raw > '9') {
            return false;
        }
        const uint32_t digit = static_cast<uint32_t>(raw - '0');
        if (result > (std::numeric_limits<uint32_t>::max() - digit) / 10u) {
            result = std::numeric_limits<uint32_t>::max();
        } else {
            result = result * 10u + digit;
        }
    }
    out = result;
    return true;
}

} // namespace

static_assert(COGITOR_SSE_LINE_MAX > 0, "COGITOR_SSE_LINE_MAX must be positive");
static_assert(COGITOR_SSE_EVENT_MAX > 0, "COGITOR_SSE_EVENT_MAX must be positive");
static_assert(COGITOR_SSE_DATA_MAX > 0, "COGITOR_SSE_DATA_MAX must be positive");
static_assert(COGITOR_SSE_ID_MAX > 0, "COGITOR_SSE_ID_MAX must be positive");

Parser::Parser() noexcept = default;

void Parser::reset() noexcept
{
    line_len_ = 0;
    bom_state_ = 0;
    pending_cr_ = false;
    event_type_.clear();
    data_.clear();
    data_pending_ = false;
    last_event_id_.clear();
    retry_ms_ = 0;
    has_retry_ = false;
    failure_ = Status::Ok;
}

Status Parser::fail(Status status) noexcept
{
    if (failure_ == Status::Ok) {
        failure_ = status;
    }
    return failure_;
}

void Parser::dispatch_event(EventHandler handler) noexcept
{
    if (!data_pending_) {
        event_type_.clear();
        return;
    }
    const EventView event{
        event_type_.empty() ? kDefaultEventType : event_type_.view(),
        data_.view(),
        last_event_id_.view(),
    };
    if (handler) {
        handler(event);
    }
    event_type_.clear();
    data_.clear();
    data_pending_ = false;
}

void Parser::process_line(EventHandler handler) noexcept
{
    if (failure_ != Status::Ok) {
        return;
    }
    if (line_len_ == 0u) {
        dispatch_event(handler);
        return;
    }
    const std::string_view line(line_, line_len_);
    line_len_ = 0;
    if (line.front() == ':') {
        return;
    }
    const size_t colon = line.find(':');
    std::string_view name;
    std::string_view value;
    if (colon == std::string_view::npos) {
        name = line;
    } else {
        name = line.substr(0, colon);
        value = line.substr(colon + 1u);
        if (!value.empty() && value.front() == ' ') {
            value.remove_prefix(1u);
        }
    }

    if (name == "event") {
        if (!event_type_.assign(value)) {
            (void)fail(Status::Full);
        }
    } else if (name == "data") {
        if (data_pending_ && !data_.append("\n")) {
            (void)fail(Status::Full);
            return;
        }
        if (!data_.append(value)) {
            (void)fail(Status::Full);
            return;
        }
        data_pending_ = true;
    } else if (name == "id") {
        if (value.find('\0') != std::string_view::npos) {
            return;
        }
        if (!last_event_id_.assign(value)) {
            (void)fail(Status::Full);
        }
    } else if (name == "retry") {
        uint32_t parsed = 0;
        if (parse_retry(value, parsed)) {
            retry_ms_ = parsed;
            has_retry_ = true;
        }
    }
}

bool Parser::consume_byte(uint8_t byte, EventHandler handler) noexcept
{
    if (pending_cr_) {
        pending_cr_ = false;
        if (byte == '\n') {
            return true;
        }
    }
    if (byte == '\r') {
        process_line(handler);
        pending_cr_ = true;
        return failure_ == Status::Ok;
    }
    if (byte == '\n') {
        process_line(handler);
        return failure_ == Status::Ok;
    }
    if (line_len_ >= COGITOR_SSE_LINE_MAX) {
        (void)fail(Status::Full);
        return false;
    }
    line_[line_len_++] = static_cast<char>(byte);
    return true;
}

Status Parser::feed(std::span<const uint8_t> chunk, EventHandler handler) noexcept
{
    if (failure_ != Status::Ok) {
        return failure_;
    }
    for (uint8_t byte : chunk) {
        if (bom_state_ != 3u) {
            if (bom_state_ == 0u) {
                if (byte == 0xEFu) {
                    bom_state_ = 1u;
                    continue;
                }
                bom_state_ = 3u;
            } else if (bom_state_ == 1u) {
                if (byte == 0xBBu) {
                    bom_state_ = 2u;
                    continue;
                }
                bom_state_ = 3u;
                if (!consume_byte(0xEFu, handler)) {
                    return failure_;
                }
            } else {
                if (byte == 0xBFu) {
                    bom_state_ = 3u;
                    continue;
                }
                bom_state_ = 3u;
                if (!consume_byte(0xEFu, handler) ||
                    !consume_byte(0xBBu, handler)) {
                    return failure_;
                }
            }
        }
        if (!consume_byte(byte, handler)) {
            return failure_;
        }
    }
    return Status::Ok;
}

Status Parser::feed(std::string_view chunk, EventHandler handler) noexcept
{
    return feed(std::span<const uint8_t>(
                    reinterpret_cast<const uint8_t*>(chunk.data()), chunk.size()),
                handler);
}

} // namespace cogitor::sse
