#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/json.hpp"
#include "cogitor/core/result.hpp"

namespace cogitor::adapter::scan {

inline bool is_ws(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline std::string_view trim_ws(std::string_view s) noexcept
{
    size_t a = 0;
    while (a < s.size() && is_ws(s[a])) {
        ++a;
    }
    size_t b = s.size();
    while (b > a && is_ws(s[b - 1])) {
        --b;
    }
    return s.substr(a, b - a);
}

inline size_t skip_ws(std::string_view s, size_t pos) noexcept
{
    while (pos < s.size() && is_ws(s[pos])) {
        ++pos;
    }
    return pos;
}

// pos points at '"'; returns index just past the closing quote, or npos.
inline size_t string_end(std::string_view s, size_t pos) noexcept
{
    constexpr size_t kNpos = static_cast<size_t>(-1);
    if (pos >= s.size() || s[pos] != '"') {
        return kNpos;
    }
    ++pos;
    while (pos < s.size()) {
        const char c = s[pos++];
        if (c == '"') {
            return pos;
        }
        if (c == '\\') {
            if (pos >= s.size()) {
                return kNpos;
            }
            ++pos;
        }
    }
    return kNpos;
}

// Loose scanner: returns the raw token range of one JSON value starting at pos.
inline bool skip_value(std::string_view s, size_t pos, size_t& end) noexcept
{
    constexpr size_t kNpos = static_cast<size_t>(-1);
    if (pos >= s.size()) {
        return false;
    }
    const char c = s[pos];
    if (c == '"') {
        end = string_end(s, pos);
        return end != kNpos;
    }
    if (c == '{' || c == '[') {
        int depth = 0;
        size_t i = pos;
        while (i < s.size()) {
            const char ch = s[i];
            if (ch == '"') {
                i = string_end(s, i);
                if (i == kNpos) {
                    return false;
                }
                continue;
            }
            if (ch == '{' || ch == '[') {
                ++depth;
            } else if (ch == '}' || ch == ']') {
                --depth;
                if (depth == 0) {
                    end = i + 1u;
                    return true;
                }
                if (depth < 0) {
                    return false;
                }
            }
            ++i;
        }
        return false;
    }
    size_t i = pos;
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && !is_ws(s[i])) {
        ++i;
    }
    if (i == pos) {
        return false;
    }
    end = i;
    return true;
}

inline bool validate_string(std::string_view s, size_t& pos) noexcept
{
    constexpr size_t kNpos = static_cast<size_t>(-1);
    if (pos >= s.size() || s[pos] != '"') {
        return false;
    }
    ++pos;
    while (pos < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[pos++]);
        if (c == '"') {
            return true;
        }
        if (c < 0x20u) {
            return false;
        }
        if (c == '\\') {
            if (pos >= s.size()) {
                return false;
            }
            const char esc = s[pos++];
            switch (esc) {
            case '"': case '\\': case '/': case 'b':
            case 'f': case 'n': case 'r': case 't':
                break;
            case 'u': {
                for (int i = 0; i < 4; ++i) {
                    if (pos >= s.size()) {
                        return false;
                    }
                    const char h = s[pos++];
                    if (!((h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') ||
                          (h >= 'A' && h <= 'F'))) {
                        return false;
                    }
                }
                break;
            }
            default:
                return false;
            }
        }
    }
    (void)kNpos;
    return false;
}

inline bool validate_number(std::string_view s, size_t& pos) noexcept
{
    const size_t start = pos;
    if (pos < s.size() && s[pos] == '-') {
        ++pos;
    }
    if (pos >= s.size()) {
        return false;
    }
    if (s[pos] == '0') {
        ++pos;
    } else if (s[pos] >= '1' && s[pos] <= '9') {
        ++pos;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            ++pos;
        }
    } else {
        return false;
    }
    if (pos < s.size() && s[pos] == '.') {
        ++pos;
        if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') {
            return false;
        }
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            ++pos;
        }
    }
    if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E')) {
        ++pos;
        if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) {
            ++pos;
        }
        if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') {
            return false;
        }
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            ++pos;
        }
    }
    return pos > start;
}

inline bool validate_value_rec(std::string_view s, size_t& pos, uint8_t depth) noexcept
{
    if (depth > COGITOR_JSON_MAX_DEPTH) {
        return false;
    }
    pos = skip_ws(s, pos);
    if (pos >= s.size()) {
        return false;
    }
    const char c = s[pos];
    if (c == '"') {
        return validate_string(s, pos);
    }
    if (c == '{') {
        ++pos;
        pos = skip_ws(s, pos);
        if (pos < s.size() && s[pos] == '}') {
            ++pos;
            return true;
        }
        for (;;) {
            pos = skip_ws(s, pos);
            if (!validate_string(s, pos)) {
                return false;
            }
            pos = skip_ws(s, pos);
            if (pos >= s.size() || s[pos] != ':') {
                return false;
            }
            ++pos;
            if (!validate_value_rec(s, pos, static_cast<uint8_t>(depth + 1u))) {
                return false;
            }
            pos = skip_ws(s, pos);
            if (pos >= s.size()) {
                return false;
            }
            if (s[pos] == ',') {
                ++pos;
                continue;
            }
            if (s[pos] == '}') {
                ++pos;
                return true;
            }
            return false;
        }
    }
    if (c == '[') {
        ++pos;
        pos = skip_ws(s, pos);
        if (pos < s.size() && s[pos] == ']') {
            ++pos;
            return true;
        }
        for (;;) {
            if (!validate_value_rec(s, pos, static_cast<uint8_t>(depth + 1u))) {
                return false;
            }
            pos = skip_ws(s, pos);
            if (pos >= s.size()) {
                return false;
            }
            if (s[pos] == ',') {
                ++pos;
                continue;
            }
            if (s[pos] == ']') {
                ++pos;
                return true;
            }
            return false;
        }
    }
    if (c == 't' && s.substr(pos, 4) == "true") {
        pos += 4;
        return true;
    }
    if (c == 'f' && s.substr(pos, 5) == "false") {
        pos += 5;
        return true;
    }
    if (c == 'n' && s.substr(pos, 4) == "null") {
        pos += 4;
        return true;
    }
    return validate_number(s, pos);
}

inline bool valid_json_text(std::string_view text) noexcept
{
    size_t pos = 0;
    if (!validate_value_rec(text, pos, 0)) {
        return false;
    }
    pos = skip_ws(text, pos);
    return pos == text.size();
}

inline bool is_json_number_text(std::string_view text) noexcept
{
    size_t pos = 0;
    if (!validate_number(text, pos)) {
        return false;
    }
    return pos == text.size();
}

inline bool decode_string(std::string_view raw, std::span<char> scratch,
                          std::string_view& out) noexcept
{
    return JsonReader::as_string(raw, scratch, out);
}

class ObjectScanner {
public:
    explicit ObjectScanner(std::string_view json) noexcept
    {
        const std::string_view s = trim_ws(json);
        if (s.size() < 2 || s.front() != '{' || s.back() != '}') {
            return;
        }
        body_ = s.substr(1, s.size() - 2);
        valid_ = true;
    }

    bool valid() const noexcept { return valid_; }

    // raw_key includes quotes; raw_value is the raw JSON token.
    bool next(std::string_view& raw_key, std::string_view& raw_value) noexcept
    {
        if (!valid_ || done_) {
            return false;
        }
        size_t pos = skip_ws(body_, pos_);
        if (pos >= body_.size()) {
            done_ = true;
            return false;
        }
        if (body_[pos] == ',') {
            ++pos;
            pos = skip_ws(body_, pos);
        }
        const size_t key_end = string_end(body_, pos);
        if (key_end == kNoPos) {
            valid_ = false;
            return false;
        }
        raw_key = body_.substr(pos, key_end - pos);
        pos = skip_ws(body_, key_end);
        if (pos >= body_.size() || body_[pos] != ':') {
            valid_ = false;
            return false;
        }
        pos = skip_ws(body_, pos + 1u);
        size_t val_end = 0;
        if (!skip_value(body_, pos, val_end)) {
            valid_ = false;
            return false;
        }
        raw_value = body_.substr(pos, val_end - pos);
        pos_ = val_end;
        return true;
    }

    bool ok() const noexcept { return valid_; }

private:
    static constexpr size_t kNoPos = static_cast<size_t>(-1);
    std::string_view body_{};
    size_t pos_ = 0;
    bool valid_ = false;
    bool done_ = false;
};

class ArrayScanner {
public:
    explicit ArrayScanner(std::string_view json) noexcept
    {
        const std::string_view s = trim_ws(json);
        if (s.size() < 2 || s.front() != '[' || s.back() != ']') {
            return;
        }
        body_ = s.substr(1, s.size() - 2);
        valid_ = true;
    }

    bool valid() const noexcept { return valid_; }

    bool next(std::string_view& raw_value) noexcept
    {
        if (!valid_ || done_) {
            return false;
        }
        size_t pos = skip_ws(body_, pos_);
        if (pos >= body_.size()) {
            done_ = true;
            return false;
        }
        if (body_[pos] == ',') {
            ++pos;
            pos = skip_ws(body_, pos);
        }
        size_t val_end = 0;
        if (!skip_value(body_, pos, val_end)) {
            valid_ = false;
            return false;
        }
        raw_value = body_.substr(pos, val_end - pos);
        pos_ = val_end;
        return true;
    }

    bool ok() const noexcept { return valid_; }

private:
    std::string_view body_{};
    size_t pos_ = 0;
    bool valid_ = false;
    bool done_ = false;
};

// Scalar (string or number) to text. Returns false for non-scalars.
inline bool scalar_text(std::string_view raw, std::span<char> scratch,
                        std::string_view& out) noexcept
{
    raw = trim_ws(raw);
    if (raw.empty()) {
        return false;
    }
    if (raw.front() == '"') {
        return decode_string(raw, scratch, out);
    }
    if (raw.front() == '{' || raw.front() == '[' || raw == "null") {
        return false;
    }
    out = raw;
    return true;
}

inline void write_raw_or_empty(JsonWriter& w, std::string_view raw) noexcept
{
    if (raw.empty() || raw == "null") {
        (void)w.null();
    } else {
        (void)w.raw(raw);
    }
}

} // namespace cogitor::adapter::scan
