#include "cogitor/core/json.hpp"

#include <cstring>

namespace cogitor {

// ---- JsonWriter ---------------------------------------------------------

JsonWriter::JsonWriter(std::span<char> out) noexcept : out_(out) {}

bool JsonWriter::put(char c) noexcept
{
    if (overflow_) {
        return false;
    }
    if (pos_ >= out_.size()) {
        overflow_ = true;
        return false;
    }
    out_[pos_++] = c;
    return true;
}

bool JsonWriter::put(std::string_view s) noexcept
{
    if (overflow_) {
        return false;
    }
    if (s.size() > out_.size() - pos_) {
        overflow_ = true;
        return false;
    }
    if (!s.empty()) {
        std::memcpy(out_.data() + pos_, s.data(), s.size());
    }
    pos_ += s.size();
    return true;
}

bool JsonWriter::put_escaped(std::string_view s) noexcept
{
    static constexpr char kHex[] = "0123456789abcdef";
    if (!put('"')) {
        return false;
    }
    for (char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"':  if (!put("\\\"")) return false; break;
        case '\\': if (!put("\\\\")) return false; break;
        case '\b': if (!put("\\b")) return false; break;
        case '\f': if (!put("\\f")) return false; break;
        case '\n': if (!put("\\n")) return false; break;
        case '\r': if (!put("\\r")) return false; break;
        case '\t': if (!put("\\t")) return false; break;
        default:
            if (c < 0x20) {
                const char esc[6] = {'\\', 'u', '0', '0',
                                     kHex[(c >> 4) & 0x0F], kHex[c & 0x0F]};
                if (!put(std::string_view(esc, sizeof(esc)))) return false;
            } else if (!put(ch)) {
                return false;
            }
            break;
        }
    }
    return put('"');
}

bool JsonWriter::put_u64(uint64_t v) noexcept
{
    char tmp[20];
    int n = 0;
    do {
        tmp[n++] = static_cast<char>('0' + static_cast<int>(v % 10u));
        v /= 10u;
    } while (v != 0);
    for (int i = n - 1; i >= 0; --i) {
        if (!put(tmp[i])) {
            return false;
        }
    }
    return true;
}

bool JsonWriter::before_value() noexcept
{
    if (overflow_) {
        return false;
    }
    if (depth_ == 0) {
        return true;
    }
    Frame& f = stack_[depth_ - 1];
    if (f.object) {
        if (!f.after_key) {
            return false;
        }
        f.after_key = false;
        return true;
    }
    if (!f.first) {
        if (!put(',')) {
            return false;
        }
    }
    f.first = false;
    return true;
}

bool JsonWriter::key(std::string_view name) noexcept
{
    if (overflow_ || depth_ == 0) {
        return false;
    }
    Frame& f = stack_[depth_ - 1];
    if (!f.object || f.after_key) {
        return false;
    }
    if (!f.first) {
        if (!put(',')) {
            return false;
        }
    }
    f.first = false;
    if (!put_escaped(name)) {
        return false;
    }
    if (!put(':')) {
        return false;
    }
    f.after_key = true;
    return true;
}

bool JsonWriter::begin_object() noexcept
{
    if (!before_value()) {
        return false;
    }
    if (depth_ >= kMaxDepth) {
        return false;
    }
    if (!put('{')) {
        return false;
    }
    stack_[depth_++] = Frame{true, true, false};
    return true;
}

bool JsonWriter::end_object() noexcept
{
    if (overflow_ || depth_ == 0) {
        return false;
    }
    const Frame f = stack_[depth_ - 1];
    if (!f.object || f.after_key) {
        return false;
    }
    --depth_;
    return put('}');
}

bool JsonWriter::begin_array() noexcept
{
    if (!before_value()) {
        return false;
    }
    if (depth_ >= kMaxDepth) {
        return false;
    }
    if (!put('[')) {
        return false;
    }
    stack_[depth_++] = Frame{false, true, false};
    return true;
}

bool JsonWriter::end_array() noexcept
{
    if (overflow_ || depth_ == 0) {
        return false;
    }
    const Frame f = stack_[depth_ - 1];
    if (f.object) {
        return false;
    }
    --depth_;
    return put(']');
}

bool JsonWriter::string(std::string_view value) noexcept
{
    if (!before_value()) {
        return false;
    }
    return put_escaped(value);
}

bool JsonWriter::i64(int64_t value) noexcept
{
    if (!before_value()) {
        return false;
    }
    if (value < 0) {
        if (!put('-')) {
            return false;
        }
        const uint64_t magnitude =
            static_cast<uint64_t>(-(value + 1)) + static_cast<uint64_t>(1);
        return put_u64(magnitude);
    }
    return put_u64(static_cast<uint64_t>(value));
}

bool JsonWriter::u64(uint64_t value) noexcept
{
    if (!before_value()) {
        return false;
    }
    return put_u64(value);
}

bool JsonWriter::boolean(bool value) noexcept
{
    if (!before_value()) {
        return false;
    }
    return put(value ? "true" : "false");
}

bool JsonWriter::null() noexcept
{
    if (!before_value()) {
        return false;
    }
    return put("null");
}

bool JsonWriter::raw(std::string_view json_value) noexcept
{
    if (json_value.empty() || !before_value()) {
        return false;
    }
    return put(json_value);
}

Result<size_t> JsonWriter::finish() noexcept
{
    if (overflow_) {
        return Status::NoMem;
    }
    if (depth_ != 0) {
        return Status::InvalidArg;
    }
    return pos_;
}

// ---- JsonReader ---------------------------------------------------------

namespace {

constexpr size_t kNpos = static_cast<size_t>(-1);

bool is_ws(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

size_t skip_ws(std::string_view s, size_t pos) noexcept
{
    while (pos < s.size() && is_ws(s[pos])) {
        ++pos;
    }
    return pos;
}

// pos points at '"'; returns index just past the closing quote, or kNpos.
size_t string_end(std::string_view s, size_t pos) noexcept
{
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

bool skip_value(std::string_view s, size_t pos, size_t& end) noexcept
{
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
                    end = i + 1;
                    return true;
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
    if (i == pos || i == s.size()) {
        return false;
    }
    end = i;
    return true;
}

std::string_view trim_ws(std::string_view s) noexcept
{
    size_t a = skip_ws(s, 0);
    size_t b = s.size();
    while (b > a && is_ws(s[b - 1])) {
        --b;
    }
    return s.substr(a, b - a);
}

} // namespace

bool JsonReader::find(std::string_view key, std::string_view& raw_out) const noexcept
{
    const std::string_view s = json_;
    size_t i = skip_ws(s, 0);
    if (i >= s.size() || s[i] != '{') {
        return false;
    }
    ++i;
    for (;;) {
        i = skip_ws(s, i);
        if (i >= s.size() || s[i] == '}') {
            return false;
        }
        const size_t key_end = string_end(s, i);
        if (key_end == kNpos) {
            return false;
        }
        const std::string_view raw_key = s.substr(i + 1, key_end - i - 2);
        i = skip_ws(s, key_end);
        if (i >= s.size() || s[i] != ':') {
            return false;
        }
        i = skip_ws(s, i + 1);
        size_t value_end = 0;
        if (!skip_value(s, i, value_end)) {
            return false;
        }
        if (raw_key == key) {
            raw_out = s.substr(i, value_end - i);
            return true;
        }
        i = skip_ws(s, value_end);
        if (i < s.size() && s[i] == ',') {
            ++i;
            continue;
        }
        return false;
    }
}

bool JsonReader::as_string(std::string_view raw, std::span<char> scratch,
                           std::string_view& out) noexcept
{
    raw = trim_ws(raw);
    if (raw.size() < 2 || raw.front() != '"' || raw.back() != '"') {
        return false;
    }
    size_t n = 0;
    for (size_t i = 1; i + 1 < raw.size(); ++i) {
        char c = raw[i];
        if (c == '\\') {
            ++i;
            if (i >= raw.size() - 1) {
                return false;
            }
            const char esc = raw[i];
            switch (esc) {
            case '"':  c = '"';  break;
            case '\\': c = '\\'; break;
            case '/':  c = '/';  break;
            case 'b':  c = '\b'; break;
            case 'f':  c = '\f'; break;
            case 'n':  c = '\n'; break;
            case 'r':  c = '\r'; break;
            case 't':  c = '\t'; break;
            default:   return false;
            }
        }
        if (n >= scratch.size()) {
            return false;
        }
        scratch[n++] = c;
    }
    out = std::string_view(scratch.data(), n);
    return true;
}

bool JsonReader::as_i64(std::string_view raw, int64_t& out) noexcept
{
    raw = trim_ws(raw);
    if (raw.empty()) {
        return false;
    }
    size_t i = 0;
    bool negative = false;
    if (raw[i] == '-') {
        negative = true;
        ++i;
    }
    if (i >= raw.size()) {
        return false;
    }
    uint64_t acc = 0;
    const uint64_t limit = negative ? (uint64_t{1} << 63) : ((uint64_t{1} << 63) - 1);
    for (; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c < '0' || c > '9') {
            return false;
        }
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (acc > (limit - digit) / 10u) {
            return false;
        }
        acc = acc * 10u + digit;
    }
    if (negative) {
        out = acc == (uint64_t{1} << 63) ? INT64_MIN
                                         : -static_cast<int64_t>(acc);
    } else {
        out = static_cast<int64_t>(acc);
    }
    return true;
}

bool JsonReader::as_bool(std::string_view raw, bool& out) noexcept
{
    raw = trim_ws(raw);
    if (raw == "true") {
        out = true;
        return true;
    }
    if (raw == "false") {
        out = false;
        return true;
    }
    return false;
}

bool JsonReader::is_null(std::string_view raw) noexcept
{
    return trim_ws(raw) == "null";
}

} // namespace cogitor
