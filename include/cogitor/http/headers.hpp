#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/result.hpp"

namespace cogitor::http {

struct Header {
    std::string_view name;
    std::string_view value;
};

/// Fixed-capacity, case-insensitive header table. Header names and values are
/// copied into an inline raw buffer; parsing and serialization never allocate.
class Headers {
public:
    static constexpr size_t max_headers = COGITOR_HTTP_MAX_HEADERS;
    static constexpr size_t max_bytes = COGITOR_HTTP_MAX_HEADER_BYTES;

    static_assert(max_headers <= 255, "COGITOR_HTTP_MAX_HEADERS must fit uint8_t");
    static_assert(max_bytes <= 65535, "COGITOR_HTTP_MAX_HEADER_BYTES must fit uint16_t");

    void clear() noexcept;

    /// Adds a header. Value leading/trailing OWS is trimmed. Returns InvalidArg
    /// for an invalid token/value and Full when capacity is exhausted.
    Status add(std::string_view name, std::string_view value) noexcept;

    /// Replaces all headers with the same name (case-insensitive).
    Status set(std::string_view name, std::string_view value) noexcept;

    /// Removes all headers with the given name; returns how many were removed.
    size_t remove(std::string_view name) noexcept;

    size_t size() const noexcept { return count_; }
    bool empty() const noexcept { return count_ == 0; }
    bool get(std::string_view name, std::string_view& value) const noexcept;
    bool has(std::string_view name) const noexcept;
    size_t count(std::string_view name) const noexcept;
    Header at(size_t index) const noexcept;
    size_t bytes_used() const noexcept { return data_len_; }

private:
    struct Slot {
        uint16_t offset = 0;
        uint16_t name_len = 0;
        uint16_t value_len = 0;
    };

    bool matches(const Slot& slot, std::string_view name) const noexcept;
    void erase_slot(size_t index) noexcept;

    char data_[max_bytes] = {};
    Slot slots_[max_headers] = {};
    uint16_t data_len_ = 0;
    uint8_t count_ = 0;
};

} // namespace cogitor::http
