#include "cogitor/garland/config.hpp"

#include <cmath>
#include <cstring>

#include "cogitor/core/json.hpp"

namespace cogitor::garland {

namespace {

constexpr size_t kNpos = static_cast<size_t>(-1);
constexpr int kMaxJsonDepth = 64;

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

std::string_view trim_ws(std::string_view s) noexcept
{
    const size_t a = skip_ws(s, 0);
    size_t b = s.size();
    while (b > a && is_ws(s[b - 1])) {
        --b;
    }
    return s.substr(a, b - a);
}

bool is_hex(char c) noexcept
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

uint8_t hex_val(char c) noexcept
{
    if (c >= '0' && c <= '9') {
        return static_cast<uint8_t>(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return static_cast<uint8_t>(c - 'a' + 10);
    }
    return static_cast<uint8_t>(c - 'A' + 10);
}

size_t string_end(std::string_view s, size_t pos) noexcept
{
    if (pos >= s.size() || s[pos] != '"') {
        return kNpos;
    }
    ++pos;
    while (pos < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[pos]);
        if (c == '"') {
            return pos + 1;
        }
        if (c < 0x20) {
            return kNpos;
        }
        if (c == '\\') {
            if (++pos >= s.size()) {
                return kNpos;
            }
            const char esc = s[pos];
            if (esc == 'u') {
                if (pos + 4 >= s.size()) {
                    return kNpos;
                }
                for (size_t k = 1; k <= 4; ++k) {
                    if (!is_hex(s[pos + k])) {
                        return kNpos;
                    }
                }
                pos += 4;
            } else if (esc != '"' && esc != '\\' && esc != '/' && esc != 'b' &&
                       esc != 'f' && esc != 'n' && esc != 'r' && esc != 't') {
                return kNpos;
            }
            ++pos;
            continue;
        }
        ++pos;
    }
    return kNpos;
}

size_t number_end(std::string_view s, size_t pos) noexcept
{
    size_t i = pos;
    if (i < s.size() && s[i] == '-') {
        ++i;
    }
    if (i >= s.size()) {
        return kNpos;
    }
    if (s[i] == '0') {
        ++i;
    } else if (s[i] >= '1' && s[i] <= '9') {
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            ++i;
        }
    } else {
        return kNpos;
    }
    if (i < s.size() && s[i] == '.') {
        ++i;
        if (i >= s.size() || s[i] < '0' || s[i] > '9') {
            return kNpos;
        }
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            ++i;
        }
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
            ++i;
        }
        if (i >= s.size() || s[i] < '0' || s[i] > '9') {
            return kNpos;
        }
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            ++i;
        }
    }
    return i;
}

bool parse_value(std::string_view s, size_t pos, int depth, size_t& end) noexcept
{
    if (depth > kMaxJsonDepth) {
        return false;
    }
    pos = skip_ws(s, pos);
    if (pos >= s.size()) {
        return false;
    }
    const char c = s[pos];
    if (c == '"') {
        end = string_end(s, pos);
        return end != kNpos;
    }
    if (c == '{') {
        ++pos;
        pos = skip_ws(s, pos);
        if (pos < s.size() && s[pos] == '}') {
            end = pos + 1;
            return true;
        }
        for (;;) {
            pos = skip_ws(s, pos);
            const size_t key_end = string_end(s, pos);
            if (key_end == kNpos) {
                return false;
            }
            pos = skip_ws(s, key_end);
            if (pos >= s.size() || s[pos] != ':') {
                return false;
            }
            size_t value_end = 0;
            if (!parse_value(s, pos + 1, depth + 1, value_end)) {
                return false;
            }
            pos = skip_ws(s, value_end);
            if (pos >= s.size()) {
                return false;
            }
            if (s[pos] == ',') {
                ++pos;
                continue;
            }
            if (s[pos] == '}') {
                end = pos + 1;
                return true;
            }
            return false;
        }
    }
    if (c == '[') {
        ++pos;
        pos = skip_ws(s, pos);
        if (pos < s.size() && s[pos] == ']') {
            end = pos + 1;
            return true;
        }
        for (;;) {
            size_t value_end = 0;
            if (!parse_value(s, pos, depth + 1, value_end)) {
                return false;
            }
            pos = skip_ws(s, value_end);
            if (pos >= s.size()) {
                return false;
            }
            if (s[pos] == ',') {
                ++pos;
                pos = skip_ws(s, pos);
                continue;
            }
            if (s[pos] == ']') {
                end = pos + 1;
                return true;
            }
            return false;
        }
    }
    if (c == 't' && s.substr(pos, 4) == "true") {
        end = pos + 4;
        return true;
    }
    if (c == 'f' && s.substr(pos, 5) == "false") {
        end = pos + 5;
        return true;
    }
    if (c == 'n' && s.substr(pos, 4) == "null") {
        end = pos + 4;
        return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        end = number_end(s, pos);
        return end != kNpos;
    }
    return false;
}

bool validate_json(std::string_view s, size_t& end) noexcept
{
    const size_t start = skip_ws(s, 0);
    if (start >= s.size() || s[start] != '{') {
        return false;
    }
    size_t value_end = 0;
    if (!parse_value(s, start, 0, value_end)) {
        return false;
    }
    end = skip_ws(s, value_end);
    return end == s.size();
}

void append_utf8(char* dst, size_t cap, size_t& len, uint32_t cp) noexcept
{
    auto put_byte = [&](uint8_t byte) noexcept {
        if (dst != nullptr && len + 1 < cap) {
            dst[len] = static_cast<char>(byte);
        }
        ++len;
    };
    if (cp <= 0x7Fu) {
        put_byte(static_cast<uint8_t>(cp));
    } else if (cp <= 0x7FFu) {
        put_byte(static_cast<uint8_t>(0xC0u | (cp >> 6)));
        put_byte(static_cast<uint8_t>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        put_byte(static_cast<uint8_t>(0xE0u | (cp >> 12)));
        put_byte(static_cast<uint8_t>(0x80u | ((cp >> 6) & 0x3Fu)));
        put_byte(static_cast<uint8_t>(0x80u | (cp & 0x3Fu)));
    } else {
        put_byte(static_cast<uint8_t>(0xF0u | (cp >> 18)));
        put_byte(static_cast<uint8_t>(0x80u | ((cp >> 12) & 0x3Fu)));
        put_byte(static_cast<uint8_t>(0x80u | ((cp >> 6) & 0x3Fu)));
        put_byte(static_cast<uint8_t>(0x80u | (cp & 0x3Fu)));
    }
}

/// Decodes a validated JSON string token into dst (truncated, always NUL-terminated).
/// Returns false when token is not a string or escapes are malformed.
bool decode_string(std::string_view token, char* dst, size_t cap,
                   size_t* total_len = nullptr) noexcept
{
    token = trim_ws(token);
    if (token.size() < 2 || token.front() != '"' || token.back() != '"') {
        return false;
    }
    if (cap == 0) {
        return false;
    }
    const std::string_view body = token.substr(1, token.size() - 2);
    size_t len = 0;
    size_t i = 0;
    while (i < body.size()) {
        const unsigned char c = static_cast<unsigned char>(body[i++]);
        if (c != '\\') {
            if (dst != nullptr && len + 1 < cap) {
                dst[len] = static_cast<char>(c);
            }
            ++len;
            continue;
        }
        if (i >= body.size()) {
            return false;
        }
        char esc = body[i++];
        switch (esc) {
        case '"': esc = '"'; break;
        case '\\': esc = '\\'; break;
        case '/': esc = '/'; break;
        case 'b': esc = '\b'; break;
        case 'f': esc = '\f'; break;
        case 'n': esc = '\n'; break;
        case 'r': esc = '\r'; break;
        case 't': esc = '\t'; break;
        case 'u': {
            if (i + 4 > body.size()) {
                return false;
            }
            uint32_t cp = 0;
            for (int k = 0; k < 4; ++k) {
                cp = (cp << 4) | hex_val(body[i + static_cast<size_t>(k)]);
            }
            i += 4;
            if (cp >= 0xD800u && cp <= 0xDBFFu) {
                if (i + 6 <= body.size() && body[i] == '\\' && body[i + 1] == 'u') {
                    uint32_t lo = 0;
                    for (int k = 0; k < 4; ++k) {
                        if (!is_hex(body[i + 2 + static_cast<size_t>(k)])) {
                            return false;
                        }
                        lo = (lo << 4) | hex_val(body[i + 2 + static_cast<size_t>(k)]);
                    }
                    if (lo >= 0xDC00u && lo <= 0xDFFFu) {
                        cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                        i += 6;
                    }
                }
            }
            append_utf8(dst, cap, len, cp);
            continue;
        }
        default:
            return false;
        }
        if (dst != nullptr && len + 1 < cap) {
            dst[len] = esc;
        }
        ++len;
    }
    if (dst != nullptr) {
        dst[len < cap ? len : cap - 1] = '\0';
    }
    if (total_len != nullptr) {
        *total_len = len;
    }
    return true;
}

char value_kind(std::string_view s, std::string_view& trimmed) noexcept
{
    trimmed = trim_ws(s);
    if (trimmed.empty()) {
        return 0;
    }
    const char c = trimmed.front();
    if (c == '{' || c == '[' || c == '"') {
        return c;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        return 'n';
    }
    if (trimmed == "true" || trimmed == "false") {
        return 'b';
    }
    if (trimmed == "null") {
        return 'z';
    }
    return 0;
}

bool find_field(std::string_view obj, std::string_view key, std::string_view& raw) noexcept
{
    obj = trim_ws(obj);
    if (obj.empty() || obj.front() != '{') {
        return false;
    }
    size_t i = 1;
    for (;;) {
        i = skip_ws(obj, i);
        if (i >= obj.size() || obj[i] == '}') {
            return false;
        }
        const size_t key_end = string_end(obj, i);
        if (key_end == kNpos) {
            return false;
        }
        char key_buf[48];
        size_t key_len = 0;
        if (!decode_string(obj.substr(i, key_end - i), key_buf, sizeof(key_buf),
                           &key_len)) {
            return false;
        }
        i = skip_ws(obj, key_end);
        if (i >= obj.size() || obj[i] != ':') {
            return false;
        }
        const size_t vstart = skip_ws(obj, i + 1);
        size_t vend = 0;
        if (!parse_value(obj, vstart, 0, vend)) {
            return false;
        }
        if (key_len == key.size() && std::memcmp(key_buf, key.data(), key.size()) == 0) {
            raw = obj.substr(vstart, vend - vstart);
            return true;
        }
        i = skip_ws(obj, vend);
        if (i < obj.size() && obj[i] == ',') {
            ++i;
            continue;
        }
        return false;
    }
}

bool parse_number_double(std::string_view token, double& out) noexcept
{
    token = trim_ws(token);
    size_t i = 0;
    bool neg = false;
    if (i < token.size() && token[i] == '-') {
        neg = true;
        ++i;
    }
    double mantissa = 0.0;
    while (i < token.size() && token[i] >= '0' && token[i] <= '9') {
        mantissa = mantissa * 10.0 + static_cast<double>(token[i] - '0');
        ++i;
    }
    if (i < token.size() && token[i] == '.') {
        ++i;
        double scale = 0.1;
        while (i < token.size() && token[i] >= '0' && token[i] <= '9') {
            mantissa += static_cast<double>(token[i] - '0') * scale;
            scale *= 0.1;
            ++i;
        }
    }
    int exp = 0;
    if (i < token.size() && (token[i] == 'e' || token[i] == 'E')) {
        ++i;
        bool exp_neg = false;
        if (i < token.size() && (token[i] == '+' || token[i] == '-')) {
            exp_neg = token[i] == '-';
            ++i;
        }
        int digits = 0;
        while (i < token.size() && token[i] >= '0' && token[i] <= '9') {
            if (exp < 100000) {
                exp = exp * 10 + static_cast<int>(token[i] - '0');
            }
            ++digits;
            ++i;
        }
        if (digits == 0) {
            return false;
        }
        if (exp_neg) {
            exp = -exp;
        }
    }
    double value = mantissa;
    if (exp > 0) {
        for (int k = 0; k < exp && k < 400; ++k) {
            value *= 10.0;
        }
    } else if (exp < 0) {
        for (int k = 0; k < -exp && k < 400; ++k) {
            value *= 0.1;
        }
    }
    out = neg ? -value : value;
    return true;
}

/// Mirrors cJSON number -> valueint conversion (truncation toward zero with int saturation).
bool parse_number_int(std::string_view token, int& out) noexcept
{
    std::string_view trimmed;
    if (value_kind(token, trimmed) != 'n') {
        return false;
    }
    double v = 0.0;
    if (!parse_number_double(trimmed, v)) {
        return false;
    }
    if (v >= 2147483647.0) {
        out = 2147483647;
    } else if (v <= -2147483648.0) {
        out = static_cast<int>(-2147483647 - 1);
    } else {
        out = static_cast<int>(v);
    }
    return true;
}

void copy_str(char* dst, size_t cap, std::string_view src) noexcept
{
    if (dst == nullptr || cap == 0) {
        return;
    }
    const size_t n = src.size() < cap - 1 ? src.size() : cap - 1;
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

bool parse_sscanf_int(std::string_view s, size_t& pos, int& out) noexcept
{
    while (pos < s.size() && is_ws(s[pos])) {
        ++pos;
    }
    bool neg = false;
    if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) {
        neg = s[pos] == '-';
        ++pos;
    }
    if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') {
        return false;
    }
    long long value = 0;
    while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
        if (value < 1000000000LL) {
            value = value * 10 + (s[pos] - '0');
        }
        ++pos;
    }
    out = static_cast<int>(neg ? -value : value);
    return true;
}

void parse_window(std::string_view raw, WindowConfig& w, const char* def_effect) noexcept
{
    std::string_view obj;
    if (value_kind(raw, obj) != '{') {
        return;
    }
    std::string_view field;
    if (find_field(obj, "enabled", field)) {
        bool enabled = false;
        if (JsonReader::as_bool(field, enabled)) {
            w.enabled = enabled;
        }
    }
    if (find_field(obj, "from", field)) {
        std::string_view trimmed;
        if (value_kind(field, trimmed) == '"') {
            char buf[64];
            if (decode_string(field, buf, sizeof(buf))) {
                int mins = 0;
                if (parse_hhmm(buf, mins)) {
                    format_hhmm(mins, w.from);
                } else {
                    w.enabled = false;
                }
            } else {
                w.enabled = false;
            }
        }
    }
    if (find_field(obj, "to", field)) {
        std::string_view trimmed;
        if (value_kind(field, trimmed) == '"') {
            char buf[64];
            if (decode_string(field, buf, sizeof(buf))) {
                int mins = 0;
                if (parse_hhmm(buf, mins)) {
                    format_hhmm(mins, w.to);
                } else {
                    w.enabled = false;
                }
            } else {
                w.enabled = false;
            }
        }
    }
    if (find_field(obj, "effect", field)) {
        std::string_view trimmed;
        if (value_kind(field, trimmed) == '"') {
            char buf[64];
            if (decode_string(field, buf, sizeof(buf))) {
                copy_str(w.effect, sizeof(w.effect), normalize_effect(buf));
            }
        }
    } else if (def_effect != nullptr && w.effect[0] == '\0') {
        copy_str(w.effect, sizeof(w.effect), def_effect);
    }
}

void write_window(JsonWriter& w, const WindowConfig& win) noexcept
{
    w.begin_object();
    w.key("enabled");
    w.boolean(win.enabled);
    w.key("from");
    w.string(std::string_view(win.from));
    w.key("to");
    w.string(std::string_view(win.to));
    if (win.effect[0] != '\0') {
        w.key("effect");
        w.string(std::string_view(win.effect));
    }
    w.end_object();
}

} // namespace

Config default_config() noexcept
{
    Config cfg{};
    cfg.strips[0] = Strip{16, 8};
    cfg.strip_count = 1;
    if constexpr (kMaxConfigStrips >= 2) {
        cfg.strips[1] = Strip{17, 8};
        cfg.strip_count = 2;
    }
    copy_str(cfg.mode, sizeof(cfg.mode), "effect");
    copy_str(cfg.effect, sizeof(cfg.effect), "off");
    cfg.interval_ms = 200;
    cfg.auto_ms = 8000;
    cfg.brightness = 32;
    cfg.tz[0] = '\0';
    cfg.quiet = WindowConfig{};
    copy_str(cfg.quiet.from, sizeof(cfg.quiet.from), "23:00");
    copy_str(cfg.quiet.to, sizeof(cfg.quiet.to), "07:00");
    copy_str(cfg.quiet.effect, sizeof(cfg.quiet.effect), "off");
    cfg.active = WindowConfig{};
    copy_str(cfg.active.from, sizeof(cfg.active.from), "18:00");
    copy_str(cfg.active.to, sizeof(cfg.active.to), "23:00");
    cfg.active.effect[0] = '\0';
    return cfg;
}

bool parse_hhmm(std::string_view s, int& minutes) noexcept
{
    if (s.size() < 4) {
        return false;
    }
    size_t pos = 0;
    int h = 0;
    int m = 0;
    if (!parse_sscanf_int(s, pos, h)) {
        return false;
    }
    if (pos >= s.size() || s[pos] != ':') {
        return false;
    }
    ++pos;
    if (!parse_sscanf_int(s, pos, m)) {
        return false;
    }
    if (h < 0 || h > 23 || m < 0 || m > 59) {
        return false;
    }
    minutes = h * 60 + m;
    return true;
}

void format_hhmm(int minutes, char (&out)[6]) noexcept
{
    if (minutes < 0) {
        minutes = 0;
    }
    minutes %= 24 * 60;
    out[0] = static_cast<char>('0' + minutes / 600);
    out[1] = static_cast<char>('0' + (minutes / 60) % 10);
    out[2] = ':';
    out[3] = static_cast<char>('0' + (minutes % 60) / 10);
    out[4] = static_cast<char>('0' + minutes % 10);
    out[5] = '\0';
}

bool in_time_window(int now_minutes, int from_minutes, int to_minutes) noexcept
{
    if (from_minutes == to_minutes) {
        return true;
    }
    if (from_minutes < to_minutes) {
        return now_minutes >= from_minutes && now_minutes < to_minutes;
    }
    return now_minutes >= from_minutes || now_minutes < to_minutes;
}

Result<size_t> write_config(const Config& cfg, std::span<char> out) noexcept
{
    JsonWriter w(out);
    w.begin_object();
    w.key("strips");
    w.begin_array();
    for (uint8_t i = 0; i < cfg.strip_count && i < kMaxConfigStrips; ++i) {
        w.begin_object();
        w.key("gpio");
        w.i64(cfg.strips[i].gpio);
        w.key("length");
        w.i64(cfg.strips[i].length);
        w.end_object();
    }
    w.end_array();
    w.key("mode");
    w.string(std::string_view(cfg.mode));
    w.key("effect");
    w.string(std::string_view(cfg.effect));
    w.key("interval_ms");
    w.i64(cfg.interval_ms);
    w.key("auto_ms");
    w.i64(cfg.auto_ms);
    w.key("brightness");
    w.i64(cfg.brightness);
    w.key("tz");
    w.string(std::string_view(cfg.tz));
    w.key("quiet");
    write_window(w, cfg.quiet);
    w.key("active");
    write_window(w, cfg.active);
    w.end_object();
    return w.finish();
}

Status parse_config(std::string_view json, Config& cfg) noexcept
{
    if (json.empty()) {
        return Status::InvalidArg;
    }
    size_t end = 0;
    if (!validate_json(json, end)) {
        return Status::InvalidArg;
    }

    Config next = cfg;
    std::string_view raw;
    if (find_field(json, "strips", raw)) {
        std::string_view arr;
        if (value_kind(raw, arr) == '[') {
            next.strip_count = 0;
            size_t i = 1;
            for (;;) {
                i = skip_ws(arr, i);
                if (i >= arr.size() || arr[i] == ']') {
                    break;
                }
                size_t item_end = 0;
                if (!parse_value(arr, i, 0, item_end)) {
                    break;
                }
                const std::string_view item = arr.substr(i, item_end - i);
                i = skip_ws(arr, item_end);
                bool has_next = false;
                if (i < arr.size() && arr[i] == ',') {
                    has_next = true;
                    ++i;
                } else if (i < arr.size() && arr[i] == ']') {
                    has_next = false;
                } else {
                    break;
                }
                std::string_view item_obj;
                if (next.strip_count < kMaxConfigStrips &&
                    value_kind(item, item_obj) == '{') {
                    std::string_view gpio_raw;
                    std::string_view length_raw;
                    int gpio = 0;
                    int length = 0;
                    if (find_field(item_obj, "gpio", gpio_raw) &&
                        find_field(item_obj, "length", length_raw) &&
                        parse_number_int(gpio_raw, gpio) &&
                        parse_number_int(length_raw, length)) {
                        if (length < 1) {
                            length = 1;
                        }
                        if (length > kMaxStripLength) {
                            length = kMaxStripLength;
                        }
                        next.strips[next.strip_count].gpio = gpio;
                        next.strips[next.strip_count].length = length;
                        ++next.strip_count;
                    }
                }
                if (!has_next) {
                    break;
                }
            }
        }
    }

    if (find_field(json, "mode", raw)) {
        std::string_view trimmed;
        if (value_kind(raw, trimmed) == '"') {
            char buf[64];
            size_t len = 0;
            if (decode_string(raw, buf, sizeof(buf), &len)) {
                copy_str(next.mode, sizeof(next.mode),
                         len == 4 && std::memcmp(buf, "auto", 4) == 0 ? "auto"
                                                                       : "effect");
            }
        }
    }
    if (find_field(json, "effect", raw)) {
        std::string_view trimmed;
        if (value_kind(raw, trimmed) == '"') {
            char buf[64];
            size_t len = 0;
            if (decode_string(raw, buf, sizeof(buf), &len)) {
                copy_str(next.effect, sizeof(next.effect),
                         len < sizeof(buf) ? normalize_effect(buf) : "off");
            }
        }
    }
    if (find_field(json, "interval_ms", raw)) {
        int v = 0;
        if (parse_number_int(raw, v)) {
            if (v < 80) {
                v = 80;
            }
            if (v > 5000) {
                v = 5000;
            }
            next.interval_ms = v;
        }
    }
    if (find_field(json, "auto_ms", raw)) {
        int v = 0;
        if (parse_number_int(raw, v)) {
            if (v < 1000) {
                v = 8000;
            }
            next.auto_ms = v;
        }
    }
    if (find_field(json, "brightness", raw)) {
        int v = 0;
        if (parse_number_int(raw, v)) {
            if (v < 1) {
                v = 32;
            }
            if (v > 255) {
                v = 255;
            }
            next.brightness = v;
        }
    }
    if (find_field(json, "tz", raw)) {
        std::string_view trimmed;
        if (value_kind(raw, trimmed) == '"') {
            decode_string(raw, next.tz, sizeof(next.tz));
        }
    }
    if (find_field(json, "quiet", raw)) {
        parse_window(raw, next.quiet, "off");
    }
    if (find_field(json, "active", raw)) {
        parse_window(raw, next.active, "");
    }

    cfg = next;
    return Status::Ok;
}

} // namespace cogitor::garland
