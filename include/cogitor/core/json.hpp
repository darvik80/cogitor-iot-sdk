#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/result.hpp"

namespace cogitor {

/// Streaming JSON writer into a caller-provided buffer. No heap, no DOM.
class JsonWriter {
public:
    static constexpr uint8_t kMaxDepth = COGITOR_JSON_MAX_DEPTH;

    explicit JsonWriter(std::span<char> out) noexcept;

    bool begin_object() noexcept;
    bool end_object() noexcept;
    bool begin_array() noexcept;
    bool end_array() noexcept;
    bool key(std::string_view name) noexcept;
    bool string(std::string_view value) noexcept;
    bool i64(int64_t value) noexcept;
    bool u64(uint64_t value) noexcept;
    bool boolean(bool value) noexcept;
    bool null() noexcept;
    bool raw(std::string_view json_value) noexcept;

    /// Ok + bytes written, InvalidArg if a container is still open, NoMem on overflow.
    Result<size_t> finish() noexcept;

    size_t size() const noexcept { return pos_; }
    bool overflowed() const noexcept { return overflow_; }

private:
    struct Frame {
        bool object = false;
        bool first = true;
        bool after_key = false;
    };

    bool put(char c) noexcept;
    bool put(std::string_view s) noexcept;
    bool put_escaped(std::string_view s) noexcept;
    bool put_u64(uint64_t v) noexcept;
    bool before_value() noexcept;

    std::span<char> out_;
    size_t pos_ = 0;
    uint8_t depth_ = 0;
    bool overflow_ = false;
    Frame stack_[kMaxDepth]{};
};

/// Stateless reader for flat JSON objects: locate a key, get the raw value token.
class JsonReader {
public:
    explicit JsonReader(std::string_view json) noexcept : json_(json) {}

    /// Finds a top-level key. raw_out is the raw JSON value token (quoted, if string).
    bool find(std::string_view key, std::string_view& raw_out) const noexcept;

    /// Decodes a quoted JSON string into scratch; \uXXXX is not supported.
    static bool as_string(std::string_view raw, std::span<char> scratch,
                          std::string_view& out) noexcept;
    static bool as_i64(std::string_view raw, int64_t& out) noexcept;
    static bool as_bool(std::string_view raw, bool& out) noexcept;
    static bool is_null(std::string_view raw) noexcept;

private:
    std::string_view json_;
};

} // namespace cogitor
