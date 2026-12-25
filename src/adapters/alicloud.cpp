#include "cogitor/adapters/alicloud.hpp"

#include <charconv>
#include <cstring>

#include "cogitor/core/hex.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/sha256.hpp"
#include "cogitor/hal/system.hpp"
#include "json_scan.hpp"

namespace cogitor::adapter::alicloud {

using namespace cogitor::iot;

namespace {

using scan::ArrayScanner;
using scan::ObjectScanner;
using scan::trim_ws;

bool is_space(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::string_view strip_leading_slash(std::string_view topic) noexcept
{
    topic = trim_ws(topic);
    if (!topic.empty() && topic.front() == '/') {
        topic.remove_prefix(1);
    }
    return topic;
}

bool valid_id(std::string_view s) noexcept
{
    return !s.empty() && s.find('+') == std::string_view::npos &&
           s.find('#') == std::string_view::npos;
}

bool cut_affix(std::string_view s, std::string_view prefix, std::string_view suffix,
               std::string_view& out) noexcept
{
    if (s.size() < prefix.size() + suffix.size() || s.substr(0, prefix.size()) != prefix ||
        s.substr(s.size() - suffix.size()) != suffix) {
        return false;
    }
    out = s.substr(prefix.size(), s.size() - prefix.size() - suffix.size());
    return true;
}

bool split_sys(std::string_view t, std::string_view& product, std::string_view& device,
               std::string_view& tail) noexcept
{
    if (t.substr(0, 4) != "sys/") {
        return false;
    }
    t.remove_prefix(4);
    const size_t p = t.find('/');
    if (p == std::string_view::npos || !valid_id(t.substr(0, p))) {
        return false;
    }
    product = t.substr(0, p);
    t.remove_prefix(p + 1u);
    const size_t d = t.find('/');
    if (d == std::string_view::npos || !valid_id(t.substr(0, d))) {
        return false;
    }
    device = t.substr(0, d);
    tail = t.substr(d + 1u);
    return !tail.empty();
}

bool split_ntp(std::string_view t, std::string_view& product, std::string_view& device,
               std::string_view& suffix) noexcept
{
    if (t.substr(0, 8) != "ext/ntp/") {
        return false;
    }
    t.remove_prefix(8);
    const size_t p = t.find('/');
    if (p == std::string_view::npos || !valid_id(t.substr(0, p))) {
        return false;
    }
    product = t.substr(0, p);
    t.remove_prefix(p + 1u);
    const size_t d = t.find('/');
    if (d == std::string_view::npos || !valid_id(t.substr(0, d))) {
        return false;
    }
    device = t.substr(0, d);
    suffix = t.substr(d + 1u);
    return !suffix.empty() && suffix.find('/') == std::string_view::npos;
}

bool split_ota(std::string_view t, std::string_view& suffix, std::string_view& product,
               std::string_view& device) noexcept
{
    if (t.substr(0, 11) != "ota/device/") {
        return false;
    }
    t.remove_prefix(11);
    const size_t s = t.find('/');
    if (s == std::string_view::npos || !valid_id(t.substr(0, s))) {
        return false;
    }
    suffix = t.substr(0, s);
    t.remove_prefix(s + 1u);
    const size_t p = t.find('/');
    if (p == std::string_view::npos || !valid_id(t.substr(0, p))) {
        return false;
    }
    product = t.substr(0, p);
    device = t.substr(p + 1u);
    return valid_id(device) && device.find('/') == std::string_view::npos;
}

bool parse_i64_flexible(std::string_view raw, int64_t& out) noexcept
{
    raw = trim_ws(raw);
    if (raw.empty()) {
        return false;
    }
    if (raw.front() == '"') {
        char scratch[32];
        std::string_view decoded;
        if (!JsonReader::as_string(raw, std::span<char>(scratch, sizeof(scratch)), decoded)) {
            return false;
        }
        return JsonReader::as_i64(decoded, out);
    }
    return JsonReader::as_i64(raw, out);
}

bool format_i64(int64_t value, char* dst, size_t cap, size_t& len) noexcept
{
    char tmp[24];
    auto [ptr, ec] = std::to_chars(tmp, tmp + sizeof(tmp), value);
    if (ec != std::errc{}) {
        return false;
    }
    len = static_cast<size_t>(ptr - tmp);
    if (len > cap) {
        return false;
    }
    std::memcpy(dst, tmp, len);
    return true;
}

bool format_u32(uint32_t value, char* dst, size_t cap, size_t& len) noexcept
{
    return format_i64(static_cast<int64_t>(value), dst, cap, len);
}

bool id_text(const JsonReader& rd, std::string_view fallback, std::span<char> scratch,
             std::string_view& out, bool required) noexcept
{
    std::string_view raw;
    if (rd.find("id", raw) && !JsonReader::is_null(raw)) {
        if (!scan::scalar_text(raw, scratch, out) || out.empty()) {
            return false;
        }
        return true;
    }
    if (!fallback.empty()) {
        out = fallback;
        return true;
    }
    if (required) {
        return false;
    }
    out = {};
    return true;
}

bool string_field(const JsonReader& rd, std::string_view key, std::span<char> scratch,
                  std::string_view& out, bool& found) noexcept
{
    found = false;
    std::string_view raw;
    if (!rd.find(key, raw)) {
        return true;
    }
    found = true;
    if (JsonReader::is_null(raw)) {
        out = {};
        return true;
    }
    if (raw.front() == '"') {
        return scan::decode_string(raw, scratch, out);
    }
    if (raw.front() == '{' || raw.front() == '[') {
        return false;
    }
    out = raw;
    return true;
}

void write_json_string_or_raw(JsonWriter& w, std::string_view raw,
                              std::span<char> scratch) noexcept
{
    if (scan::decode_string(raw, scratch, raw)) {
        (void)w.string(raw);
    } else {
        (void)w.raw(raw);
    }
}

bool validate_object(std::string_view json) noexcept
{
    if (!scan::valid_json_text(json)) {
        return false;
    }
    std::string_view trimmed = trim_ws(json);
    return !trimmed.empty() && trimmed.front() == '{';
}

bool validate_array(std::string_view json) noexcept
{
    if (!scan::valid_json_text(json)) {
        return false;
    }
    std::string_view trimmed = trim_ws(json);
    return !trimmed.empty() && trimmed.front() == '[';
}

void emit_i64_wrapper_or_raw(JsonWriter& w, std::string_view raw, int64_t ts) noexcept
{
    if (ts > 0) {
        (void)(w.begin_object() && w.key("value") && w.raw(raw) && w.key("time") &&
               w.i64(ts) && w.end_object());
    } else {
        (void)w.raw(raw);
    }
}

bool write_telemetry_params(JsonWriter& w, std::string_view json) noexcept
{
    const std::string_view t = trim_ws(json);
    if (t.empty()) {
        return false;
    }
    if (t.front() == '[') {
        if (!validate_array(t)) {
            return false;
        }
        ArrayScanner arr(t);
        if (!arr.valid() || !w.begin_object()) {
            return false;
        }
        std::string_view sample;
        char key_scratch[256];
        while (arr.next(sample)) {
            if (!validate_object(sample)) {
                return false;
            }
            JsonReader rd(sample);
            std::string_view values;
            if (!rd.find("values", values) || !validate_object(values)) {
                return false;
            }
            int64_t ts = 0;
            std::string_view raw_ts;
            if (rd.find("ts", raw_ts)) {
                (void)parse_i64_flexible(raw_ts, ts);
            }
            ObjectScanner vals(values);
            if (!vals.valid()) {
                return false;
            }
            std::string_view raw_key;
            std::string_view raw_val;
            while (vals.next(raw_key, raw_val)) {
                std::string_view key;
                if (!scan::decode_string(raw_key, std::span<char>(key_scratch, sizeof(key_scratch)), key)) {
                    return false;
                }
                if (!w.key(key)) {
                    return false;
                }
                emit_i64_wrapper_or_raw(w, raw_val, ts);
            }
            if (!vals.ok()) {
                return false;
            }
        }
        return arr.ok() && w.end_object();
    }
    if (t.front() != '{' || !validate_object(t)) {
        return false;
    }
    JsonReader rd(t);
    std::string_view values_raw;
    if (rd.find("values", values_raw) && validate_object(values_raw)) {
        int64_t ts = 0;
        std::string_view raw_ts;
        if (rd.find("ts", raw_ts)) {
            (void)parse_i64_flexible(raw_ts, ts);
        }
        if (!w.begin_object()) {
            return false;
        }
        ObjectScanner vals(values_raw);
        if (!vals.valid()) {
            return false;
        }
        char key_scratch[256];
        std::string_view raw_key;
        std::string_view raw_val;
        while (vals.next(raw_key, raw_val)) {
            std::string_view key;
            if (!scan::decode_string(raw_key, std::span<char>(key_scratch, sizeof(key_scratch)), key)) {
                return false;
            }
            if (!w.key(key)) {
                return false;
            }
            emit_i64_wrapper_or_raw(w, raw_val, ts);
        }
        return vals.ok() && w.end_object();
    }
    ObjectScanner obj(t);
    if (!obj.valid() || !w.begin_object()) {
        return false;
    }
    char key_scratch[256];
    std::string_view raw_key;
    std::string_view raw_val;
    while (obj.next(raw_key, raw_val)) {
        std::string_view key;
        if (!scan::decode_string(raw_key, std::span<char>(key_scratch, sizeof(key_scratch)), key)) {
            return false;
        }
        if (!w.key(key) || !w.raw(raw_val)) {
            return false;
        }
    }
    return obj.ok() && w.end_object();
}

Status finish_body(JsonWriter& w, std::span<char> body_out, size_t& body_len) noexcept
{
    const Result<size_t> fin = w.finish();
    if (!fin) {
        return fin.status();
    }
    body_len = fin.value();
    (void)body_out;
    return Status::Ok;
}

Status make_sys_topic(std::string_view product, std::string_view device,
                      std::string_view tail, TopicString& out) noexcept
{
    return build_sys_topic(product, device, tail, out);
}

Status make_ota_topic(std::string_view suffix, std::string_view product,
                      std::string_view device, TopicString& out) noexcept
{
    return build_ota_topic(suffix, product, device, out);
}

Status encode_property_post(TopicString& topic_out, std::span<char> body_out,
                            size_t& body_len, std::string_view product,
                            std::string_view device, std::string_view json,
                            std::string_view id) noexcept
{
    const Status ts = make_sys_topic(product, device, "thing/event/property/post", topic_out);
    if (ts != Status::Ok) {
        return ts;
    }
    JsonWriter w(body_out);
    bool ok = w.begin_object() && w.key("id") && w.string(id) &&
              w.key("version") && w.string("1.0") &&
              w.key("method") && w.string("thing.event.property.post") &&
              w.key("params");
    if (!ok || !write_telemetry_params(w, json) || !w.end_object()) {
        return w.overflowed() ? Status::NoMem : Status::ParseError;
    }
    return finish_body(w, body_out, body_len);
}

bool emit_log_entry(JsonWriter& w, std::string_view item_raw) noexcept
{
    if (!validate_object(item_raw)) {
        return false;
    }
    JsonReader rd(item_raw);
    char scratch[256];

    if (!w.begin_object()) {
        return false;
    }
    // utcTime
    std::string_view raw;
    if (rd.find("utcTime", raw) && !JsonReader::is_null(raw)) {
        if (!w.key("utcTime") || !w.raw(raw)) {
            return false;
        }
    } else if (rd.find("ts", raw) && !JsonReader::is_null(raw)) {
        if (!w.key("utcTime") || !w.raw(raw)) {
            return false;
        }
    }
    // logLevel
    std::string_view level_raw;
    bool has_level = rd.find("logLevel", level_raw);
    if (!has_level) {
        has_level = rd.find("level", level_raw);
    }
    if (!w.key("logLevel")) {
        return false;
    }
    if (!has_level || JsonReader::is_null(level_raw)) {
        (void)w.string("");
    } else if (level_raw.front() == '"') {
        write_json_string_or_raw(w, level_raw, std::span<char>(scratch, sizeof(scratch)));
    } else {
        std::string_view text;
        if (!scan::scalar_text(level_raw, std::span<char>(scratch, sizeof(scratch)), text) ||
            !w.string(text)) {
            return false;
        }
    }
    // module
    std::string_view module_raw;
    const bool has_module = rd.find("module", module_raw) && !JsonReader::is_null(module_raw);
    if (!w.key("module")) {
        return false;
    }
    if (!has_module) {
        (void)w.string("");
    } else if (module_raw.front() == '"') {
        write_json_string_or_raw(w, module_raw, std::span<char>(scratch, sizeof(scratch)));
    } else {
        std::string_view text;
        if (!scan::scalar_text(module_raw, std::span<char>(scratch, sizeof(scratch)), text) ||
            !w.string(text)) {
            return false;
        }
    }
    // code
    std::string_view code_raw;
    const bool has_code = rd.find("code", code_raw) && !JsonReader::is_null(code_raw);
    if (!w.key("code")) {
        return false;
    }
    if (!has_code) {
        (void)w.string("");
    } else if (code_raw.front() == '"') {
        write_json_string_or_raw(w, code_raw, std::span<char>(scratch, sizeof(scratch)));
    } else {
        std::string_view text;
        if (!scan::scalar_text(code_raw, std::span<char>(scratch, sizeof(scratch)), text) ||
            !w.string(text)) {
            return false;
        }
    }
    // logContent
    std::string_view content_raw;
    bool has_content = rd.find("logContent", content_raw);
    if (!has_content) {
        has_content = rd.find("message", content_raw);
    }
    if (!w.key("logContent")) {
        return false;
    }
    if (!has_content || JsonReader::is_null(content_raw)) {
        (void)w.string("");
    } else if (content_raw.front() == '"') {
        write_json_string_or_raw(w, content_raw, std::span<char>(scratch, sizeof(scratch)));
    } else {
        std::string_view text;
        if (!scan::scalar_text(content_raw, std::span<char>(scratch, sizeof(scratch)), text) ||
            !w.string(text)) {
            return false;
        }
    }
    // traceContext
    std::string_view trace_raw;
    bool has_trace = rd.find("traceContext", trace_raw) && !JsonReader::is_null(trace_raw);
    if (!has_trace) {
        std::string_view ctx_raw;
        if (rd.find("context", ctx_raw) && validate_object(ctx_raw)) {
            JsonReader ctx(ctx_raw);
            has_trace = ctx.find("traceContext", trace_raw) && !JsonReader::is_null(trace_raw);
        }
    }
    if (has_trace) {
        std::string_view trace;
        if (trace_raw.front() == '"') {
            if (!scan::decode_string(trace_raw, std::span<char>(scratch, sizeof(scratch)), trace)) {
                return false;
            }
        } else if (!scan::scalar_text(trace_raw, std::span<char>(scratch, sizeof(scratch)), trace)) {
            return false;
        }
        if (!trace.empty()) {
            if (!w.key("traceContext") || !w.string(trace)) {
                return false;
            }
        }
    }
    return w.end_object();
}

bool emit_stringified_param(JsonWriter& w, std::string_view raw) noexcept
{
    if (raw.empty()) {
        return false;
    }
    if (raw.front() != '"') {
        return w.raw(raw);
    }
    char scratch[512];
    std::string_view text;
    if (!scan::decode_string(raw, std::span<char>(scratch, sizeof(scratch)), text)) {
        // Too long for the scratch buffer: keep the original JSON string.
        return w.raw(raw);
    }
    if (text.empty() || scan::is_ws(text.front()) || scan::is_ws(text.back())) {
        return w.raw(raw);
    }
    if (text == "true" || text == "false" || text == "null") {
        return w.raw(text);
    }
    if (scan::is_json_number_text(text)) {
        return w.raw(text);
    }
    if ((text.front() == '{' || text.front() == '[') && scan::valid_json_text(text)) {
        return w.raw(text);
    }
    return w.raw(raw);
}

Status decode_property_set(std::string_view payload, std::span<char> json_out,
                           size_t& json_len) noexcept
{
    if (!validate_object(payload)) {
        return Status::ParseError;
    }
    JsonReader rd(payload);
    std::string_view params;
    const bool has_params = rd.find("params", params);
    JsonWriter w(json_out);
    if (!w.begin_object()) {
        return Status::NoMem;
    }
    if (has_params && !JsonReader::is_null(params)) {
        if (!validate_object(params)) {
            return Status::ParseError;
        }
        ObjectScanner obj(params);
        if (!obj.valid()) {
            return Status::ParseError;
        }
        char key_scratch[256];
        std::string_view raw_key;
        std::string_view raw_val;
        while (obj.next(raw_key, raw_val)) {
            std::string_view key;
            if (!scan::decode_string(raw_key, std::span<char>(key_scratch, sizeof(key_scratch)), key)) {
                return Status::ParseError;
            }
            if (!w.key(key) || !emit_stringified_param(w, raw_val)) {
                return w.overflowed() ? Status::NoMem : Status::ParseError;
            }
        }
        if (!obj.ok()) {
            return Status::ParseError;
        }
    }
    if (!w.end_object()) {
        return Status::ParseError;
    }
    return finish_body(w, json_out, json_len);
}

Status decode_rpc_request(const DownlinkTopic& dt, std::string_view payload,
                          std::span<char> json_out, size_t& json_len) noexcept
{
    if (!validate_object(payload)) {
        return Status::ParseError;
    }
    JsonReader rd(payload);
    std::string_view raw_id;
    if (!rd.find("id", raw_id)) {
        return Status::ParseError;
    }
    char id_scratch[COGITOR_IOT_ID_MAX];
    std::string_view id;
    if (!scan::scalar_text(raw_id, std::span<char>(id_scratch, sizeof(id_scratch)), id) ||
        id.empty()) {
        return Status::ParseError;
    }
    std::string_view params;
    const bool has_params = rd.find("params", params) && !JsonReader::is_null(params);

    JsonWriter w(json_out);
    bool ok = w.begin_object() && w.key("id") && w.string(id) &&
              w.key("method") && w.string(dt.method) && w.key("params");
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::ParseError;
    }
    if (has_params) {
        if (!w.raw(params)) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
    } else if (!w.raw("{}")) {
        return Status::ParseError;
    }
    if (!w.end_object()) {
        return Status::ParseError;
    }
    return finish_body(w, json_out, json_len);
}

Status decode_desired_reply(bool with_data, std::string_view payload,
                            std::span<char> json_out, size_t& json_len) noexcept
{
    if (!validate_object(payload)) {
        return Status::ParseError;
    }
    JsonReader rd(payload);
    std::string_view raw_id;
    if (!rd.find("id", raw_id)) {
        return Status::ParseError;
    }
    char id_scratch[COGITOR_IOT_ID_MAX];
    std::string_view id;
    if (!scan::scalar_text(raw_id, std::span<char>(id_scratch, sizeof(id_scratch)), id) ||
        id.empty()) {
        return Status::ParseError;
    }
    JsonWriter w(json_out);
    if (!(w.begin_object() && w.key("id") && w.string(id))) {
        return w.overflowed() ? Status::NoMem : Status::ParseError;
    }
    if (with_data) {
        std::string_view data;
        if (rd.find("data", data) && !JsonReader::is_null(data)) {
            if (!w.key("desired") || !w.raw(data)) {
                return w.overflowed() ? Status::NoMem : Status::ParseError;
            }
        }
    }
    if (!w.end_object()) {
        return Status::ParseError;
    }
    return finish_body(w, json_out, json_len);
}

Status copy_trimmed(std::string_view src, std::span<char> dst, size_t& len) noexcept
{
    src = trim_ws(src);
    if (src.size() > dst.size()) {
        return Status::NoMem;
    }
    if (!src.empty()) {
        std::memcpy(dst.data(), src.data(), src.size());
    }
    len = src.size();
    return Status::Ok;
}

} // namespace

// ---- Credentials --------------------------------------------------------

std::string_view default_timestamp() noexcept
{
    return kDefaultTimestamp;
}

std::string_view timestamp_from_client_id(std::string_view client_id) noexcept
{
    constexpr std::string_view marker = "timestamp=";
    const size_t i = client_id.find(marker);
    if (i == std::string_view::npos) {
        return kDefaultTimestamp;
    }
    std::string_view rest = client_id.substr(i + marker.size());
    size_t j = 0;
    while (j < rest.size() && rest[j] >= '0' && rest[j] <= '9') {
        ++j;
    }
    if (j == 0) {
        return kDefaultTimestamp;
    }
    return rest.substr(0, j);
}

Status build_username(std::string_view product, std::string_view device,
                      FixedString<128>& out) noexcept
{
    if (product.empty() || product.size() > kProductKeyMaxLen ||
        device.empty() || device.size() > kDeviceNameMaxLen) {
        return Status::InvalidArg;
    }
    out.clear();
    if (!out.append(device) || !out.append("&") || !out.append(product) ||
        out.size() > kUsernameMaxLen) {
        return Status::InvalidArg;
    }
    return Status::Ok;
}

Status build_sign(std::string_view secret, std::string_view product,
                  std::string_view device, std::string_view timestamp,
                  FixedString<64>& out) noexcept
{
    if (secret.empty()) {
        return Status::InvalidArg;
    }
    if (timestamp.empty()) {
        timestamp = kDefaultTimestamp;
    }
    FixedString<128> username;
    const Status us = build_username(product, device, username);
    if (us != Status::Ok) {
        return us;
    }
    FixedString<512> data;
    if (!data.append("clientId") || !data.append(username.view()) ||
        !data.append("deviceName") || !data.append(device) ||
        !data.append("productKey") || !data.append(product) ||
        !data.append("timestamp") || !data.append(timestamp)) {
        return Status::InvalidArg;
    }
    const core::Sha256Digest mac = core::hmac_sha256(secret, data.view());
    char hex[64];
    const size_t n = core::hex_encode_upper(std::span<const uint8_t>(mac.bytes, sizeof(mac.bytes)),
                                            std::span<char>(hex, sizeof(hex)));
    if (n != sizeof(hex) || !out.assign(std::string_view(hex, n))) {
        return Status::NoMem;
    }
    return Status::Ok;
}

bool verify_auth(std::string_view password, std::string_view secret,
                 std::string_view product, std::string_view device,
                 std::string_view client_id) noexcept
{
    if (secret.empty() || password.empty()) {
        return false;
    }
    while (!password.empty() && is_space(password.front())) {
        password.remove_prefix(1);
    }
    while (!password.empty() && is_space(password.back())) {
        password.remove_suffix(1);
    }
    if (password.size() != 64) {
        return false;
    }
    char expected_hex[64];
    char got_hex[64];
    for (size_t i = 0; i < 64; ++i) {
        char c = password[i];
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
        got_hex[i] = c;
    }
    FixedString<64> expected;
    if (build_sign(secret, product, device, timestamp_from_client_id(client_id),
                   expected) != Status::Ok) {
        return false;
    }
    const std::string_view exp = expected.view();
    if (exp.size() != 64) {
        return false;
    }
    std::memcpy(expected_hex, exp.data(), 64);
    uint8_t diff = 0;
    for (size_t i = 0; i < 64; ++i) {
        diff = static_cast<uint8_t>(diff | (static_cast<uint8_t>(expected_hex[i]) ^
                                            static_cast<uint8_t>(got_hex[i])));
    }
    return diff == 0;
}

Status build_client_id(std::string_view product, std::string_view device,
                       std::string_view timestamp, FixedString<256>& out,
                       std::string_view model) noexcept
{
    FixedString<128> username;
    const Status us = build_username(product, device, username);
    if (us != Status::Ok) {
        return us;
    }
    if (timestamp.empty()) {
        timestamp = kDefaultTimestamp;
    }
    if (model.empty()) {
        model = kDefaultClientModel;
    }
    out.clear();
    const bool ok = out.append(username.view()) &&
                    out.append("|timestamp=") && out.append(timestamp) &&
                    out.append(",ext=3,_ss=2,_v=1.0.0,_m=") && out.append(model) &&
                    out.append(",securemode=3,signmethod=hmacsha256,lan=cpp|");
    if (!ok || out.size() > kClientIdMaxLen) {
        out.clear();
        return Status::InvalidArg;
    }
    return Status::Ok;
}

Status build_credentials(std::string_view product, std::string_view device,
                         std::string_view secret, std::string_view timestamp,
                         AlinkCredentials& out,
                         std::string_view model) noexcept
{
    if (product.empty() || product.size() > kProductKeyMaxLen ||
        device.empty() || device.size() > kDeviceNameMaxLen || secret.empty()) {
        return Status::InvalidArg;
    }
    const Status us = build_username(product, device, out.username);
    if (us != Status::Ok) {
        return us;
    }
    const Status ss = build_sign(secret, product, device, timestamp, out.password);
    if (ss != Status::Ok) {
        return ss;
    }
    return build_client_id(product, device, timestamp, out.client_id, model);
}

// ---- Topics -------------------------------------------------------------

Status build_sys_topic(std::string_view product, std::string_view device,
                       std::string_view tail, TopicString& out) noexcept
{
    out.clear();
    if (!valid_id(product) || !valid_id(device) || tail.empty()) {
        return Status::InvalidArg;
    }
    if (!out.append("/sys/") || !out.append(product) || !out.append("/") ||
        !out.append(device) || !out.append("/") || !out.append(tail)) {
        out.clear();
        return Status::NoMem;
    }
    return Status::Ok;
}

Status build_ntp_topic(std::string_view product, std::string_view device,
                       std::string_view suffix, TopicString& out) noexcept
{
    out.clear();
    if (!valid_id(product) || !valid_id(device) || !valid_id(suffix)) {
        return Status::InvalidArg;
    }
    if (!out.append("/ext/ntp/") || !out.append(product) || !out.append("/") ||
        !out.append(device) || !out.append("/") || !out.append(suffix)) {
        out.clear();
        return Status::NoMem;
    }
    return Status::Ok;
}

Status build_ota_topic(std::string_view suffix, std::string_view product,
                       std::string_view device, TopicString& out) noexcept
{
    out.clear();
    if (!valid_id(suffix) || !valid_id(product) || !valid_id(device)) {
        return Status::InvalidArg;
    }
    if (!out.append("/ota/device/") || !out.append(suffix) || !out.append("/") ||
        !out.append(product) || !out.append("/") || !out.append(device)) {
        out.clear();
        return Status::NoMem;
    }
    return Status::Ok;
}

Status build_broker_host(std::string_view product, std::string_view region,
                         FixedString<128>& out) noexcept
{
    out.clear();
    if (product.empty() || product.size() > kProductKeyMaxLen || region.empty()) {
        return Status::InvalidArg;
    }
    const bool ok = out.append(product) && out.append(".iot-as-mqtt.") &&
                    out.append(region) && out.append(".aliyuncs.com");
    if (!ok) {
        out.clear();
        return Status::NoMem;
    }
    return Status::Ok;
}

Status build_uri(std::string_view product, std::string_view region, bool tls,
                 uint16_t port, FixedString<256>& out) noexcept
{
    FixedString<128> host;
    const Status hs = build_broker_host(product, region, host);
    if (hs != Status::Ok) {
        return hs;
    }
    if (port == 0) {
        port = tls ? 8883 : 1883;
    }
    char port_buf[8];
    size_t port_len = 0;
    if (!format_u32(port, port_buf, sizeof(port_buf), port_len)) {
        return Status::InvalidArg;
    }
    out.clear();
    const bool ok = out.append(tls ? "wss://" : "ws://") && out.append(host.view()) &&
                    out.append(":") && out.append(std::string_view(port_buf, port_len));
    if (!ok) {
        out.clear();
        return Status::NoMem;
    }
    return Status::Ok;
}

bool topic_id_valid(std::string_view id) noexcept
{
    return valid_id(id);
}

bool parse_uplink_topic(std::string_view topic, UplinkTopic& out) noexcept
{
    const std::string_view t = strip_leading_slash(topic);
    UplinkTopic parsed{};
    std::string_view product;
    std::string_view device;
    std::string_view tail;
    if (split_sys(t, product, device, tail)) {
        parsed.product = product;
        parsed.device = device;
        if (tail == "thing/event/property/post") {
            parsed.kind = UplinkKind::Telemetry;
            out = parsed;
            return true;
        }
        if (tail == "thing/property/desired/get") {
            parsed.kind = UplinkKind::AttrGet;
            out = parsed;
            return true;
        }
        if (tail == "thing/property/desired/delete") {
            parsed.kind = UplinkKind::AttrDelete;
            out = parsed;
            return true;
        }
        if (tail == "thing/ota/firmware/get") {
            parsed.kind = UplinkKind::OtaQuery;
            out = parsed;
            return true;
        }
        if (tail == "thing/log/post") {
            parsed.kind = UplinkKind::Logs;
            out = parsed;
            return true;
        }
        if (tail == "thing/service/property/set_reply") {
            parsed.kind = UplinkKind::RpcResponse;
            parsed.aux = "property/set";
            out = parsed;
            return true;
        }
        std::string_view aux;
        if (cut_affix(tail, "thing/event/", "/post", aux) && !aux.empty()) {
            parsed.kind = UplinkKind::Event;
            parsed.aux = aux;
            out = parsed;
            return true;
        }
        if (cut_affix(tail, "thing/service/", "/_reply", aux) && !aux.empty()) {
            parsed.kind = UplinkKind::RpcResponse;
            parsed.aux = aux;
            out = parsed;
            return true;
        }
        return false;
    }
    std::string_view suffix;
    if (split_ntp(t, product, device, suffix)) {
        if (suffix != "request") {
            return false;
        }
        parsed.kind = UplinkKind::NtpRequest;
        parsed.product = product;
        parsed.device = device;
        out = parsed;
        return true;
    }
    if (split_ota(t, suffix, product, device)) {
        if (suffix == "inform") {
            parsed.kind = UplinkKind::OtaVersion;
        } else if (suffix == "progress") {
            parsed.kind = UplinkKind::OtaProgress;
        } else {
            return false;
        }
        parsed.product = product;
        parsed.device = device;
        out = parsed;
        return true;
    }
    return false;
}

bool parse_downlink_topic(std::string_view topic, DownlinkTopic& out) noexcept
{
    const std::string_view t = strip_leading_slash(topic);
    DownlinkTopic parsed{};
    std::string_view product;
    std::string_view device;
    std::string_view tail;
    if (split_sys(t, product, device, tail)) {
        parsed.product = product;
        parsed.device = device;
        if (tail.substr(0, 14) == "thing/service/") {
            const std::string_view method = tail.substr(14);
            if (!method.empty() && method.find('+') == std::string_view::npos &&
                method.find('#') == std::string_view::npos) {
                parsed.kind = DownlinkTopicKind::RpcRequest;
                parsed.method = method;
                out = parsed;
                return true;
            }
            return false;
        }
        if (tail == "thing/property/desired/get_reply") {
            parsed.kind = DownlinkTopicKind::DesiredGetReply;
            out = parsed;
            return true;
        }
        if (tail == "thing/property/desired/delete_reply") {
            parsed.kind = DownlinkTopicKind::DesiredDeleteReply;
            out = parsed;
            return true;
        }
        return false;
    }
    std::string_view suffix;
    if (split_ntp(t, product, device, suffix)) {
        if (suffix != "response") {
            return false;
        }
        parsed.kind = DownlinkTopicKind::NtpResponse;
        parsed.product = product;
        parsed.device = device;
        out = parsed;
        return true;
    }
    if (split_ota(t, suffix, product, device)) {
        if (suffix != "upgrade") {
            return false;
        }
        parsed.kind = DownlinkTopicKind::OtaUpgrade;
        parsed.product = product;
        parsed.device = device;
        out = parsed;
        return true;
    }
    return false;
}

// ---- Uplink conversion --------------------------------------------------

Status encode_uplink(Channel ch, std::string_view product, std::string_view device,
                     std::string_view json, std::string_view message_id,
                     TopicString& topic_out, std::span<char> body_out, size_t& body_len,
                     std::string_view reply_method) noexcept
{
    body_len = 0;
    topic_out.clear();
    if (is_downlink(ch)) {
        return Status::InvalidArg;
    }
    if (json.empty() || !valid_id(product) || !valid_id(device)) {
        return Status::InvalidArg;
    }
    if (!scan::valid_json_text(json)) {
        return Status::ParseError;
    }
    const std::string_view trimmed = trim_ws(json);
    if (trimmed.empty()) {
        return Status::ParseError;
    }
    JsonReader rd(trimmed);
    char id_scratch[COGITOR_IOT_ID_MAX];
    char scratch[256];

    switch (ch) {
    case Channel::Telemetry:
    case Channel::AttrReport: {
        std::string_view id;
        if (!id_text(rd, message_id, std::span<char>(id_scratch, sizeof(id_scratch)), id, false)) {
            return Status::ParseError;
        }
        return encode_property_post(topic_out, body_out, body_len, product, device, trimmed, id);
    }
    case Channel::Events: {
        const std::string_view t = trimmed;
        if (t.front() != '{' || !validate_object(t)) {
            return Status::ParseError;
        }
        std::string_view event_type;
        bool found = false;
        if (!string_field(rd, "type", std::span<char>(scratch, sizeof(scratch)), event_type, found) ||
            !found || !valid_id(event_type)) {
            return Status::ParseError;
        }
        std::string_view id;
        if (!id_text(rd, message_id, std::span<char>(id_scratch, sizeof(id_scratch)), id, false)) {
            return Status::ParseError;
        }
        std::string_view data_raw;
        const bool has_data = rd.find("data", data_raw) && !JsonReader::is_null(data_raw);
        int64_t ts = 0;
        std::string_view ts_raw;
        if (rd.find("ts", ts_raw)) {
            (void)parse_i64_flexible(ts_raw, ts);
        }
        FixedString<256> topic_tmp;
        if (!topic_tmp.append("thing/event/") || !topic_tmp.append(event_type) ||
            !topic_tmp.append("/post")) {
            return Status::NoMem;
        }
        const Status ts_status = build_sys_topic(product, device, topic_tmp.view(), topic_out);
        if (ts_status != Status::Ok) {
            return ts_status;
        }
        JsonWriter w(body_out);
        bool ok = w.begin_object() && w.key("id") && w.string(id) &&
                  w.key("version") && w.string("1.0") &&
                  w.key("method");
        if (ok) {
            FixedString<256> method_tmp;
            ok = method_tmp.append("thing.event.") && method_tmp.append(event_type) &&
                 method_tmp.append(".post") && w.string(method_tmp.view());
        }
        ok = ok && w.key("params") && w.begin_object();
        if (ok && has_data) {
            ok = w.key("value") && w.raw(data_raw);
        }
        if (ok && ts > 0) {
            ok = w.key("time") && w.i64(ts);
        }
        ok = ok && w.end_object() && w.end_object();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        return finish_body(w, body_out, body_len);
    }
    case Channel::AttrRequest: {
        if (trimmed.front() != '{' || !validate_object(trimmed)) {
            return Status::ParseError;
        }
        std::string_view id;
        if (!id_text(rd, message_id, std::span<char>(id_scratch, sizeof(id_scratch)), id, true)) {
            return Status::InvalidArg;
        }
        std::string_view keys;
        bool has_keys = false;
        std::string_view desired_raw;
        if (rd.find("desired", desired_raw) && !JsonReader::is_null(desired_raw)) {
            if (!validate_array(desired_raw)) {
                return Status::ParseError;
            }
            keys = desired_raw;
            has_keys = true;
        } else {
            std::string_view reported_raw;
            if (rd.find("reported", reported_raw) && !JsonReader::is_null(reported_raw)) {
                if (!validate_array(reported_raw)) {
                    return Status::ParseError;
                }
                keys = reported_raw;
                has_keys = true;
            }
        }
        const Status ts = make_sys_topic(product, device, "thing/property/desired/get", topic_out);
        if (ts != Status::Ok) {
            return ts;
        }
        JsonWriter w(body_out);
        bool ok = w.begin_object() && w.key("id") && w.string(id) &&
                  w.key("version") && w.string("1.0") &&
                  w.key("method") && w.string("thing.property.desired.get") &&
                  w.key("params");
        if (ok) {
            ok = has_keys ? w.raw(keys) : (w.begin_array() && w.end_array());
        }
        ok = ok && w.end_object();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        return finish_body(w, body_out, body_len);
    }
    case Channel::RpcResponse: {
        if (trimmed.front() != '{' || !validate_object(trimmed)) {
            return Status::ParseError;
        }
        std::string_view id;
        if (!id_text(rd, {}, std::span<char>(id_scratch, sizeof(id_scratch)), id, true)) {
            return Status::InvalidArg;
        }
        int64_t code = 0;
        std::string_view code_raw;
        if (rd.find("code", code_raw) && !parse_i64_flexible(code_raw, code)) {
            return Status::ParseError;
        }
        const int wire_code = code == 0 ? 200 : static_cast<int>(code);
        std::string_view message;
        bool found = false;
        if (!string_field(rd, "message", std::span<char>(scratch, sizeof(scratch)), message, found)) {
            return Status::ParseError;
        }
        std::string_view data_raw;
        const bool has_data = rd.find("data", data_raw);

        char scratch2[256];
        std::string_view method = reply_method;
        if (method.empty()) {
            std::string_view internal_method;
            bool mfound = false;
            if (string_field(rd, "method", std::span<char>(scratch2, sizeof(scratch2)),
                             internal_method, mfound) && mfound) {
                method = internal_method;
            }
        }
        FixedString<256> tail_tmp;
        if (!method.empty() && valid_id(method)) {
            if (method == "property/set") {
                if (!tail_tmp.append("thing/service/property/set_reply")) {
                    return Status::NoMem;
                }
            } else {
                if (!tail_tmp.append("thing/service/") || !tail_tmp.append(method) ||
                    !tail_tmp.append("/_reply")) {
                    return Status::NoMem;
                }
            }
        } else {
            if (!tail_tmp.append("thing/service/property/set_reply")) {
                return Status::NoMem;
            }
        }
        const Status ts = build_sys_topic(product, device, tail_tmp.view(), topic_out);
        if (ts != Status::Ok) {
            return ts;
        }
        JsonWriter w(body_out);
        bool ok = w.begin_object() && w.key("id") && w.string(id) &&
                  w.key("code") && w.i64(wire_code) &&
                  w.key("message") && w.string(message);
        if (ok && has_data) {
            ok = w.key("data") && w.raw(data_raw);
        }
        ok = ok && w.end_object();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        return finish_body(w, body_out, body_len);
    }
    case Channel::NtpRequest: {
        if (trimmed.front() != '{' || !validate_object(trimmed)) {
            return Status::ParseError;
        }
        std::string_view id;
        if (!id_text(rd, message_id, std::span<char>(id_scratch, sizeof(id_scratch)), id, false)) {
            return Status::ParseError;
        }
        int64_t device_send = 0;
        std::string_view raw_send;
        if (!rd.find("deviceSendTime", raw_send) ||
            !parse_i64_flexible(raw_send, device_send)) {
            return Status::ParseError;
        }
        char num[24];
        size_t num_len = 0;
        if (!format_i64(device_send, num, sizeof(num), num_len)) {
            return Status::InvalidArg;
        }
        const Status ts = build_ntp_topic(product, device, "request", topic_out);
        if (ts != Status::Ok) {
            return ts;
        }
        JsonWriter w(body_out);
        const bool ok = w.begin_object() && w.key("id") && w.string(id) &&
                        w.key("version") && w.string("1.0") &&
                        w.key("deviceSendTime") && w.string(std::string_view(num, num_len)) &&
                        w.end_object();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        return finish_body(w, body_out, body_len);
    }
    case Channel::OtaVersion: {
        if (trimmed.front() != '{' || !validate_object(trimmed)) {
            return Status::ParseError;
        }
        char scratch2[256];
        std::string_view version;
        bool vfound = false;
        if (!string_field(rd, "version", std::span<char>(scratch, sizeof(scratch)), version, vfound) ||
            !vfound || version.empty()) {
            return Status::InvalidArg;
        }
        std::string_view module;
        bool mfound = false;
        if (!string_field(rd, "module", std::span<char>(scratch2, sizeof(scratch2)), module, mfound)) {
            return Status::ParseError;
        }
        std::string_view id;
        if (!id_text(rd, message_id, std::span<char>(id_scratch, sizeof(id_scratch)), id, false)) {
            return Status::ParseError;
        }
        const Status ts = make_ota_topic("inform", product, device, topic_out);
        if (ts != Status::Ok) {
            return ts;
        }
        JsonWriter w(body_out);
        bool ok = w.begin_object() && w.key("id") && w.string(id) &&
                  w.key("params") && w.begin_object() &&
                  w.key("version") && w.string(version);
        if (ok) {
            ok = w.key("module") && w.string(module);
        }
        ok = ok && w.end_object() && w.end_object();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        return finish_body(w, body_out, body_len);
    }
    case Channel::OtaQuery: {
        if (trimmed.front() != '{' || !validate_object(trimmed)) {
            return Status::ParseError;
        }
        std::string_view module;
        bool mfound = false;
        if (!string_field(rd, "module", std::span<char>(scratch, sizeof(scratch)), module, mfound)) {
            return Status::ParseError;
        }
        std::string_view id;
        if (!id_text(rd, message_id, std::span<char>(id_scratch, sizeof(id_scratch)), id, false)) {
            return Status::ParseError;
        }
        const Status ts = make_sys_topic(product, device, "thing/ota/firmware/get", topic_out);
        if (ts != Status::Ok) {
            return ts;
        }
        JsonWriter w(body_out);
        const bool ok = w.begin_object() && w.key("id") && w.string(id) &&
                        w.key("version") && w.string("1.0") &&
                        w.key("method") && w.string("thing.ota.firmware.get") &&
                        w.key("params") && w.begin_object() &&
                        w.key("module") && w.string(module) &&
                        w.end_object() && w.end_object();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        return finish_body(w, body_out, body_len);
    }
    case Channel::OtaProgress: {
        if (trimmed.front() != '{' || !validate_object(trimmed)) {
            return Status::ParseError;
        }
        char scratch2[256];
        std::string_view module;
        bool mfound = false;
        if (!string_field(rd, "module", std::span<char>(scratch, sizeof(scratch)), module, mfound)) {
            return Status::ParseError;
        }
        std::string_view desc;
        bool dfound = false;
        if (!string_field(rd, "desc", std::span<char>(scratch2, sizeof(scratch2)), desc, dfound)) {
            return Status::ParseError;
        }
        int64_t step = 0;
        std::string_view raw_step;
        if (rd.find("step", raw_step)) {
            if (!parse_i64_flexible(raw_step, step)) {
                return Status::ParseError;
            }
        }
        char step_buf[24];
        size_t step_len = 0;
        if (!format_i64(step, step_buf, sizeof(step_buf), step_len)) {
            return Status::InvalidArg;
        }
        std::string_view id;
        if (!id_text(rd, message_id, std::span<char>(id_scratch, sizeof(id_scratch)), id, false)) {
            return Status::ParseError;
        }
        const Status ts = make_ota_topic("progress", product, device, topic_out);
        if (ts != Status::Ok) {
            return ts;
        }
        JsonWriter w(body_out);
        const bool ok = w.begin_object() && w.key("id") && w.string(id) &&
                        w.key("params") && w.begin_object() &&
                        w.key("module") && w.string(module) &&
                        w.key("step") && w.string(std::string_view(step_buf, step_len)) &&
                        w.key("desc") && w.string(desc) &&
                        w.end_object() && w.end_object();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        return finish_body(w, body_out, body_len);
    }
    case Channel::Logs: {
        std::string_view id;
        if (trimmed.front() == '{') {
            if (!id_text(rd, message_id, std::span<char>(id_scratch, sizeof(id_scratch)), id, false)) {
                return Status::ParseError;
            }
        } else if (!message_id.empty()) {
            id = message_id;
        }
        const Status ts = make_sys_topic(product, device, "thing/log/post", topic_out);
        if (ts != Status::Ok) {
            return ts;
        }
        JsonWriter w(body_out);
        bool ok = w.begin_object() && w.key("id") && w.string(id) &&
                  w.key("version") && w.string("1.0") &&
                  w.key("method") && w.string("thing.log.post") &&
                  w.key("params") && w.begin_array();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        if (trimmed.front() == '[') {
            if (!validate_array(trimmed)) {
                return Status::ParseError;
            }
            ArrayScanner arr(trimmed);
            if (!arr.valid()) {
                return Status::ParseError;
            }
            std::string_view item;
            while (arr.next(item)) {
                if (!emit_log_entry(w, item)) {
                    return w.overflowed() ? Status::NoMem : Status::ParseError;
                }
            }
            if (!arr.ok()) {
                return Status::ParseError;
            }
        } else if (trimmed.front() == '{') {
            if (!validate_object(trimmed) || !emit_log_entry(w, trimmed)) {
                return w.overflowed() ? Status::NoMem : Status::ParseError;
            }
        } else {
            return Status::ParseError;
        }
        if (!w.end_array() || !w.end_object()) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        return finish_body(w, body_out, body_len);
    }
    default:
        return Status::Unsupported;
    }
}

// ---- Downlink conversion ------------------------------------------------

Status decode_downlink(std::string_view topic, std::string_view payload,
                       Channel& channel_out, std::span<char> json_out,
                       size_t& json_len) noexcept
{
    json_len = 0;
    DownlinkTopic dt{};
    if (!parse_downlink_topic(topic, dt)) {
        return Status::NotFound;
    }
    switch (dt.kind) {
    case DownlinkTopicKind::RpcRequest: {
        if (!validate_object(payload)) {
            return Status::ParseError;
        }
        JsonReader rd(payload);
        std::string_view raw_method;
        std::string_view body_method;
        bool has_method = false;
        if (rd.find("method", raw_method) && !JsonReader::is_null(raw_method)) {
            char m_scratch[128];
            if (scan::decode_string(raw_method, std::span<char>(m_scratch, sizeof(m_scratch)),
                                      body_method)) {
                has_method = true;
            }
        }
        const bool is_property_set =
            dt.method == "property/set" &&
            (!has_method || body_method == "thing.service.property.set");
        channel_out = is_property_set ? Channel::AttrUpdate : Channel::RpcRequest;
        if (is_property_set) {
            return decode_property_set(payload, json_out, json_len);
        }
        return decode_rpc_request(dt, payload, json_out, json_len);
    }
    case DownlinkTopicKind::DesiredGetReply:
        channel_out = Channel::AttrResponse;
        return decode_desired_reply(true, payload, json_out, json_len);
    case DownlinkTopicKind::DesiredDeleteReply:
        channel_out = Channel::AttrResponse;
        return decode_desired_reply(false, payload, json_out, json_len);
    case DownlinkTopicKind::NtpResponse:
        if (!validate_object(payload)) {
            return Status::ParseError;
        }
        channel_out = Channel::NtpResponse;
        return copy_trimmed(payload, json_out, json_len);
    case DownlinkTopicKind::OtaUpgrade: {
        if (!validate_object(payload)) {
            return Status::ParseError;
        }
        JsonReader rd(payload);
        std::string_view raw_code;
        if (!rd.find("code", raw_code)) {
            return Status::ParseError;
        }
        char code_scratch[16];
        std::string_view code;
        if (!scan::scalar_text(raw_code, std::span<char>(code_scratch, sizeof(code_scratch)), code)) {
            return Status::ParseError;
        }
        if (code == "1000") {
            channel_out = Channel::OtaUpdate;
        } else if (code == "-1") {
            channel_out = Channel::OtaCancel;
        } else {
            return Status::NotFound;
        }
        std::string_view data;
        JsonWriter w(json_out);
        if (rd.find("data", data) && !JsonReader::is_null(data)) {
            if (!w.raw(data)) {
                return w.overflowed() ? Status::NoMem : Status::ParseError;
            }
        } else {
            if (!w.raw("{}")) {
                return Status::ParseError;
            }
        }
        const Result<size_t> fin = w.finish();
        if (!fin) {
            return fin.status();
        }
        json_len = fin.value();
        return Status::Ok;
    }
    }
    return Status::Unsupported;
}

// ---- Transport ----------------------------------------------------------

AlinkTransport::AlinkTransport(mqtt::Client& client, const Config& cfg,
                               const AlinkOptions& opts) noexcept
    : client_(client), cfg_(cfg), opts_(opts)
{
    client_.on_publish(cogitor::bind<&AlinkTransport::on_client_publish>(this));
}

uint32_t AlinkTransport::now_ms() const noexcept
{
    return clock_ != nullptr ? clock_() : hal::now_ms();
}

Status AlinkTransport::prepare() noexcept
{
    if (cfg_.port == 0u || cfg_.product.empty() || cfg_.device.empty() ||
        cfg_.secret.empty()) {
        return Status::InvalidArg;
    }
    if (cfg_.product.size() > kProductKeyMaxLen ||
        cfg_.device.size() > kDeviceNameMaxLen) {
        return Status::InvalidArg;
    }
    const std::string_view region = cfg_.region.empty() ? kDefaultRegion : cfg_.region;
    if (!cfg_.host.empty()) {
        if (!host_.assign(cfg_.host)) {
            return Status::InvalidArg;
        }
    } else {
        const Status hs = build_broker_host(cfg_.product, region, host_);
        if (hs != Status::Ok) {
            return hs;
        }
    }
    AlinkCredentials creds{};
    const Status cs = build_credentials(
        cfg_.product, cfg_.device, cfg_.secret, cfg_.timestamp, creds,
        cfg_.client_model.empty() ? kDefaultClientModel : cfg_.client_model);
    if (cs != Status::Ok) {
        return cs;
    }
    username_ = creds.username;
    password_ = creds.password;
    client_id_ = creds.client_id;
    if (!cfg_.client_id.empty()) {
        if (cfg_.client_id.size() > kClientIdMaxLen || !client_id_.assign(cfg_.client_id)) {
            return Status::InvalidArg;
        }
    }

    const Status s0 = build_sys_topic(cfg_.product, cfg_.device, "thing/service/#", sub_filters_[0]);
    const Status s1 = build_sys_topic(cfg_.product, cfg_.device,
                                      "thing/property/desired/get_reply", sub_filters_[1]);
    const Status s2 = build_sys_topic(cfg_.product, cfg_.device,
                                      "thing/property/desired/delete_reply", sub_filters_[2]);
    const Status s3 = build_ntp_topic(cfg_.product, cfg_.device, "response", sub_filters_[3]);
    const Status s4 = build_ota_topic("upgrade", cfg_.product, cfg_.device, sub_filters_[4]);
    if (s0 != Status::Ok || s1 != Status::Ok || s2 != Status::Ok || s3 != Status::Ok ||
        s4 != Status::Ok) {
        return Status::NoMem;
    }
    prepared_ = true;
    return Status::Ok;
}

Status AlinkTransport::connect_once() noexcept
{
    if (!prepared_) {
        const Status st = prepare();
        if (st != Status::Ok) {
            return st;
        }
    }

    mqtt::ConnectConfig cc{};
    cc.client_id = client_id_.view();
    cc.username = username_.view();
    cc.password = password_.view();
    cc.keep_alive_s = cfg_.keep_alive_s;
    cc.clean_start = true;

    mqtt::Status ms = client_.connect(host_.view(), cfg_.port, cc, opts_.connect_timeout_ms);
    if (ms != mqtt::Status::Ok) {
        switch (ms) {
        case mqtt::Status::Ok:             return Status::Ok;
        case mqtt::Status::Timeout:        return Status::Timeout;
        case mqtt::Status::ConnectionLost: return Status::Closed;
        case mqtt::Status::ProtocolError:  return Status::IoError;
        case mqtt::Status::Rejected:       return Status::IoError;
        case mqtt::Status::Busy:           return Status::Busy;
        case mqtt::Status::InvalidArg:     return Status::InvalidArg;
        case mqtt::Status::NoMem:          return Status::NoMem;
        case mqtt::Status::IoError:        return Status::IoError;
        }
        return Status::IoError;
    }

    mqtt::Subscription subs[5] = {};
    for (size_t i = 0; i < 5u; ++i) {
        subs[i].filter = sub_filters_[i].view();
        subs[i].qos = mqtt::QoS::AtLeastOnce;
    }
    ms = client_.subscribe(std::span<const mqtt::Subscription>(subs, 5));
    if (ms != mqtt::Status::Ok) {
        (void)client_.disconnect();
        return ms == mqtt::Status::Timeout ? Status::Timeout : Status::IoError;
    }

    connected_ = true;
    reconnect_delay_armed_ = false;
    next_reconnect_at_ms_ = 0;
    if (on_connected) {
        on_connected();
    }
    return Status::Ok;
}

void AlinkTransport::schedule_reconnect(uint32_t now) noexcept
{
    uint32_t min_ms = opts_.reconnect_min_ms;
    const uint32_t max_ms = opts_.reconnect_max_ms < min_ms ? min_ms : opts_.reconnect_max_ms;
    if (!reconnect_delay_armed_) {
        reconnect_delay_ms_ = min_ms;
        reconnect_delay_armed_ = true;
    }
    next_reconnect_at_ms_ = now + reconnect_delay_ms_;
    const uint64_t doubled = static_cast<uint64_t>(reconnect_delay_ms_) * 2u;
    reconnect_delay_ms_ = doubled > max_ms ? max_ms : static_cast<uint32_t>(doubled);
}

void AlinkTransport::handle_link_lost() noexcept
{
    const bool was_connected = connected_;
    connected_ = false;
    if (was_connected && on_disconnected) {
        on_disconnected();
    }
    if (started_) {
        schedule_reconnect(now_ms());
    }
}

Status AlinkTransport::start()
{
    if (started_) {
        return Status::Ok;
    }
    clock_ = opts_.clock != nullptr ? opts_.clock : &hal::now_ms;
    prepared_ = false;
    reconnect_delay_armed_ = false;
    pending_count_ = 0;
    started_ = true;
    const Status st = connect_once();
    if (st != Status::Ok) {
        started_ = false;
        connected_ = false;
        (void)client_.disconnect();
        return st;
    }
    return Status::Ok;
}

void AlinkTransport::stop() noexcept
{
    const bool was_connected = connected_;
    started_ = false;
    connected_ = false;
    reconnect_delay_armed_ = false;
    pending_count_ = 0;
    (void)client_.disconnect();
    if (was_connected && on_disconnected) {
        on_disconnected();
    }
}

bool AlinkTransport::connected() const noexcept
{
    return started_ && connected_ && client_.connected();
}

Status AlinkTransport::send(Channel ch, std::string_view json, QoS qos, bool retain)
{
    if (is_downlink(ch)) {
        return Status::InvalidArg;
    }
    if (json.empty()) {
        return Status::InvalidArg;
    }
    if (!connected()) {
        return Status::Closed;
    }
    ++message_seq_;
    if (message_seq_ == 0u) {
        message_seq_ = 1u;
    }
    char mid_buf[16];
    size_t mid_len = 0;
    if (!format_u32(message_seq_, mid_buf, sizeof(mid_buf), mid_len)) {
        return Status::InvalidArg;
    }
    const std::string_view message_id(mid_buf, mid_len);

    std::string_view reply_method;
    std::string_view request_id;
    if (ch == Channel::RpcResponse && scan::valid_json_text(json)) {
        JsonReader rd(trim_ws(json));
        char id_scratch[COGITOR_IOT_ID_MAX];
        std::string_view raw_id;
        if (rd.find("id", raw_id)) {
            if (scan::scalar_text(raw_id, std::span<char>(id_scratch, sizeof(id_scratch)),
                                    request_id)) {
                reply_method = find_rpc_method(request_id);
            }
        }
    }

    size_t body_len = 0;
    const Status es = encode_uplink(ch, cfg_.product, cfg_.device, json, message_id,
                                    uplink_topic_, std::span<char>(uplink_body_, sizeof(uplink_body_)),
                                    body_len, reply_method);
    if (es != Status::Ok) {
        return es;
    }
    mqtt::Publish msg{};
    msg.topic = uplink_topic_.view();
    msg.payload = std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(uplink_body_), body_len);
    msg.qos = qos == QoS::AtMostOnce ? mqtt::QoS::AtMostOnce : mqtt::QoS::AtLeastOnce;
    msg.retain = retain;

    const mqtt::Status ms = client_.publish(msg);
    if ((ms == mqtt::Status::ConnectionLost || ms == mqtt::Status::ProtocolError) &&
        !client_.connected()) {
        handle_link_lost();
    }
    if (ms == mqtt::Status::Ok && ch == Channel::RpcResponse && !request_id.empty()) {
        forget_rpc(request_id);
    }
    switch (ms) {
    case mqtt::Status::Ok:             return Status::Ok;
    case mqtt::Status::Timeout:        return Status::Timeout;
    case mqtt::Status::ConnectionLost: return Status::Closed;
    case mqtt::Status::ProtocolError:  return Status::IoError;
    case mqtt::Status::Rejected:       return Status::IoError;
    case mqtt::Status::Busy:           return Status::Busy;
    case mqtt::Status::InvalidArg:     return Status::InvalidArg;
    case mqtt::Status::NoMem:          return Status::NoMem;
    case mqtt::Status::IoError:        return Status::IoError;
    }
    return Status::IoError;
}

void AlinkTransport::poll(uint32_t timeout_ms) noexcept
{
    if (!started_) {
        return;
    }
    if (!connected_) {
        const uint32_t now = now_ms();
        if (static_cast<int32_t>(now - next_reconnect_at_ms_) < 0) {
            return;
        }
        const Status st = connect_once();
        if (st != Status::Ok) {
            schedule_reconnect(now);
            return;
        }
        if (!connected_) {
            return;
        }
    }
    const mqtt::Status ms = client_.poll(timeout_ms);
    if (ms != mqtt::Status::Ok && !client_.connected()) {
        handle_link_lost();
    }
}

void AlinkTransport::remember_rpc(std::string_view id, std::string_view method) noexcept
{
    if (id.empty() || method.empty() || id.size() > COGITOR_IOT_ID_MAX ||
        method.size() > COGITOR_IOT_RPC_METHOD_MAX) {
        return;
    }
    for (uint8_t i = 0; i < pending_count_; ++i) {
        if (pending_[i].id.view() == id) {
            (void)pending_[i].method.assign(method);
            return;
        }
    }
    if (pending_count_ >= COGITOR_IOT_MAX_RPC) {
        for (uint8_t i = 1; i < pending_count_; ++i) {
            pending_[i - 1] = pending_[i];
        }
        pending_count_ = static_cast<uint8_t>(COGITOR_IOT_MAX_RPC - 1u);
    }
    PendingRpc& slot = pending_[pending_count_++];
    slot.id.clear();
    slot.method.clear();
    (void)slot.id.assign(id);
    (void)slot.method.assign(method);
}

void AlinkTransport::forget_rpc(std::string_view id) noexcept
{
    for (uint8_t i = 0; i < pending_count_; ++i) {
        if (pending_[i].id.view() == id) {
            for (uint8_t j = i; j + 1u < pending_count_; ++j) {
                pending_[j] = pending_[j + 1u];
            }
            --pending_count_;
            return;
        }
    }
}

std::string_view AlinkTransport::find_rpc_method(std::string_view id) const noexcept
{
    for (uint8_t i = 0; i < pending_count_; ++i) {
        if (pending_[i].id.view() == id) {
            return pending_[i].method.view();
        }
    }
    return {};
}

void AlinkTransport::on_client_publish(const mqtt::PublishView& msg) noexcept
{
    DownlinkTopic dt{};
    if (!parse_downlink_topic(msg.topic, dt)) {
        return;
    }
    if (dt.product != cfg_.product || dt.device != cfg_.device) {
        return;
    }
    const std::string_view payload(reinterpret_cast<const char*>(msg.payload.data()),
                                   msg.payload.size());
    Channel ch{};
    size_t len = 0;
    const Status ds = decode_downlink(
        msg.topic, payload, ch, std::span<char>(downlink_body_, sizeof(downlink_body_)), len);
    if (ds != Status::Ok) {
        return;
    }
    const std::string_view internal(downlink_body_, len);
    if (ch == Channel::RpcRequest) {
        JsonReader rd(internal);
        char id_scratch[COGITOR_IOT_ID_MAX];
        char method_scratch[COGITOR_IOT_RPC_METHOD_MAX];
        std::string_view raw_id;
        std::string_view raw_method;
        std::string_view id;
        std::string_view method;
        if (rd.find("id", raw_id) && rd.find("method", raw_method) &&
            scan::scalar_text(raw_id, std::span<char>(id_scratch, sizeof(id_scratch)), id) &&
            scan::scalar_text(raw_method, std::span<char>(method_scratch, sizeof(method_scratch)),
                                method)) {
            remember_rpc(id, method);
        }
    }
    if (on_message) {
        on_message(ch, internal);
    }
}

} // namespace cogitor::adapter::alicloud
