#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/http/connection.hpp"

namespace cogitor::sse {

/// Serializes SSE fields over an http::Connection or a custom byte sink (for
/// example http::RequestContext::write bound with cogitor::bind). Field methods
/// emit single field lines; write_event() writes fields plus the blank line
/// that dispatches the event.
class Writer {
public:
    using Sink = function_ref<Status(std::span<const uint8_t>)>;

    explicit Writer(http::Connection& conn) noexcept;
    explicit Writer(Sink sink) noexcept;

    Status write_comment(std::string_view text) noexcept;
    Status write_retry(uint32_t retry_ms) noexcept;
    Status write_id(std::string_view id) noexcept;
    Status write_event(std::string_view data, std::string_view event = {},
                       std::string_view id = {}, bool has_retry = false,
                       uint32_t retry_ms = 0) noexcept;

private:
    Status write_bytes(std::span<const uint8_t> data) noexcept;
    Status write_text(std::string_view text) noexcept;

    http::Connection* conn_ = nullptr;
    Sink sink_{};
};

} // namespace cogitor::sse
