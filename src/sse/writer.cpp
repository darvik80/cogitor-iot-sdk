#include "cogitor/sse/writer.hpp"

namespace cogitor::sse {

namespace {

bool has_line_break_or_nul(std::string_view value, bool allow_lf) noexcept
{
    for (char raw : value) {
        if (raw == '\0' || raw == '\r') {
            return true;
        }
        if (!allow_lf && raw == '\n') {
            return true;
        }
    }
    return false;
}

} // namespace

Writer::Writer(http::Connection& conn) noexcept : conn_(&conn) {}

Writer::Writer(Sink sink) noexcept : sink_(sink) {}

Status Writer::write_bytes(std::span<const uint8_t> data) noexcept
{
    if (conn_ != nullptr) {
        return conn_->write(data);
    }
    if (sink_) {
        return sink_(data);
    }
    return Status::InvalidArg;
}

Status Writer::write_text(std::string_view text) noexcept
{
    return write_bytes(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

Status Writer::write_comment(std::string_view text) noexcept
{
    if (has_line_break_or_nul(text, false)) {
        return Status::InvalidArg;
    }
    Status st = write_text(":");
    if (st != Status::Ok) {
        return st;
    }
    if (!text.empty()) {
        st = write_text(" ");
        if (st != Status::Ok) {
            return st;
        }
        st = write_text(text);
        if (st != Status::Ok) {
            return st;
        }
    }
    return write_text("\n");
}

Status Writer::write_retry(uint32_t retry_ms) noexcept
{
    char digits[10] = {};
    size_t count = 0;
    uint32_t value = retry_ms;
    do {
        digits[count++] = static_cast<char>('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u);
    char ordered[10] = {};
    for (size_t i = 0; i < count; ++i) {
        ordered[i] = digits[count - 1u - i];
    }
    Status st = write_text("retry: ");
    if (st != Status::Ok) {
        return st;
    }
    st = write_text(std::string_view(ordered, count));
    if (st != Status::Ok) {
        return st;
    }
    return write_text("\n");
}

Status Writer::write_id(std::string_view id) noexcept
{
    if (has_line_break_or_nul(id, false)) {
        return Status::InvalidArg;
    }
    Status st = write_text("id: ");
    if (st != Status::Ok) {
        return st;
    }
    st = write_text(id);
    if (st != Status::Ok) {
        return st;
    }
    return write_text("\n");
}

Status Writer::write_event(std::string_view data, std::string_view event,
                           std::string_view id, bool has_retry,
                           uint32_t retry_ms) noexcept
{
    if (has_line_break_or_nul(data, true) ||
        has_line_break_or_nul(event, false) ||
        has_line_break_or_nul(id, false)) {
        return Status::InvalidArg;
    }
    if (!id.empty()) {
        Status st = write_id(id);
        if (st != Status::Ok) {
            return st;
        }
    }
    if (!event.empty()) {
        Status st = write_text("event: ");
        if (st != Status::Ok) {
            return st;
        }
        st = write_text(event);
        if (st != Status::Ok) {
            return st;
        }
        st = write_text("\n");
        if (st != Status::Ok) {
            return st;
        }
    }
    if (has_retry) {
        const Status st = write_retry(retry_ms);
        if (st != Status::Ok) {
            return st;
        }
    }
    size_t pos = 0;
    for (;;) {
        const size_t newline = data.find('\n', pos);
        const std::string_view segment =
            newline == std::string_view::npos ? data.substr(pos)
                                              : data.substr(pos, newline - pos);
        Status st = write_text("data: ");
        if (st != Status::Ok) {
            return st;
        }
        st = write_text(segment);
        if (st != Status::Ok) {
            return st;
        }
        st = write_text("\n");
        if (st != Status::Ok) {
            return st;
        }
        if (newline == std::string_view::npos) {
            break;
        }
        pos = newline + 1u;
    }
    return write_text("\n");
}

} // namespace cogitor::sse
