#include "cogitor/adapters/thingsboard.hpp"

#include <charconv>
#include <cstring>

#include "cogitor/core/json.hpp"
#include "cogitor/hal/system.hpp"
#include "json_scan.hpp"

namespace cogitor::adapter::thingsboard {

using namespace cogitor::iot;

namespace {

using scan::trim_ws;

bool id_valid(std::string_view id) noexcept
{
    return !id.empty() && id.find('/') == std::string_view::npos &&
           id.find('+') == std::string_view::npos &&
           id.find('#') == std::string_view::npos;
}

bool starts_with(std::string_view s, std::string_view prefix) noexcept
{
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

bool format_u32(uint32_t value, char* dst, size_t cap, size_t& len) noexcept
{
    char tmp[16];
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

bool validate_object(std::string_view json) noexcept
{
    if (!scan::valid_json_text(json)) {
        return false;
    }
    const std::string_view t = trim_ws(json);
    return !t.empty() && t.front() == '{';
}

bool validate_array(std::string_view json) noexcept
{
    if (!scan::valid_json_text(json)) {
        return false;
    }
    const std::string_view t = trim_ws(json);
    return !t.empty() && t.front() == '[';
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

bool is_nonempty_json_string(std::string_view raw) noexcept
{
    raw = trim_ws(raw);
    if (raw.size() < 2 || raw.front() != '"') {
        return false;
    }
    char scratch[COGITOR_IOT_ID_MAX];
    std::string_view text;
    return scan::decode_string(raw, std::span<char>(scratch, sizeof(scratch)), text) &&
           !text.empty();
}

bool is_numeric_json(std::string_view raw) noexcept
{
    raw = trim_ws(raw);
    return !raw.empty() && raw.front() != '"' && scan::is_json_number_text(raw);
}

Status finish_body(JsonWriter& w, size_t& body_len) noexcept
{
    const Result<size_t> fin = w.finish();
    if (!fin) {
        return fin.status();
    }
    body_len = fin.value();
    return Status::Ok;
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

Status build_topic_internal(TopicKind kind, std::string_view id, TopicStyle style,
                            TopicString& out) noexcept
{
    out.clear();
    const bool needs_id = kind == TopicKind::AttrRequest || kind == TopicKind::AttrResponse ||
                          kind == TopicKind::RpcRequest || kind == TopicKind::RpcResponse;
    if (needs_id && id.empty()) {
        return Status::InvalidArg;
    }
    bool ok = false;
    if (style == TopicStyle::Short) {
        switch (kind) {
        case TopicKind::Telemetry:
            ok = out.append("v2/t");
            break;
        case TopicKind::Attributes:
            ok = out.append("v2/a");
            break;
        case TopicKind::AttrRequest:
            ok = out.append("v2/a/req/") && out.append(id);
            break;
        case TopicKind::AttrResponse:
            ok = out.append("v2/a/res/") && out.append(id);
            break;
        case TopicKind::RpcRequest:
            ok = out.append("v2/r/req/") && out.append(id);
            break;
        case TopicKind::RpcResponse:
            ok = out.append("v2/r/res/") && out.append(id);
            break;
        }
    } else {
        switch (kind) {
        case TopicKind::Telemetry:
            ok = out.append("v1/devices/me/telemetry");
            break;
        case TopicKind::Attributes:
            ok = out.append("v1/devices/me/attributes");
            break;
        case TopicKind::AttrRequest:
            ok = out.append("v1/devices/me/attributes/request/") && out.append(id);
            break;
        case TopicKind::AttrResponse:
            ok = out.append("v1/devices/me/attributes/response/") && out.append(id);
            break;
        case TopicKind::RpcRequest:
            ok = out.append("v1/devices/me/rpc/request/") && out.append(id);
            break;
        case TopicKind::RpcResponse:
            ok = out.append("v1/devices/me/rpc/response/") && out.append(id);
            break;
        }
    }
    if (!ok) {
        out.clear();
        return Status::NoMem;
    }
    return Status::Ok;
}

} // namespace

// ---- Credentials --------------------------------------------------------

std::string_view default_client_id() noexcept
{
    return "cogitor-tb";
}

Status build_client_id(std::string_view device_id, FixedString<64>& out) noexcept
{
    if (device_id.empty() || device_id.size() + 3u > kClientIdMaxLen) {
        return Status::InvalidArg;
    }
    out.clear();
    if (!out.append("tb-") || !out.append(device_id)) {
        out.clear();
        return Status::InvalidArg;
    }
    return Status::Ok;
}

Status build_access_token_credentials(std::string_view token,
                                      std::string_view client_id,
                                      Credentials& out) noexcept
{
    if (token.empty() || token.size() > kTokenMaxLen) {
        return Status::InvalidArg;
    }
    std::string_view resolved = client_id.empty() ? default_client_id() : client_id;
    if (resolved.size() > kClientIdMaxLen) {
        return Status::InvalidArg;
    }
    if (!out.username.assign(token) || !out.password.assign("") ||
        !out.client_id.assign(resolved)) {
        out = Credentials{};
        return Status::InvalidArg;
    }
    return Status::Ok;
}

Status build_basic_credentials(std::string_view username, std::string_view password,
                               std::string_view client_id,
                               Credentials& out) noexcept
{
    if (username.empty() || username.size() > kUsernameMaxLen ||
        password.size() > kPasswordMaxLen) {
        return Status::InvalidArg;
    }
    std::string_view resolved = client_id.empty() ? default_client_id() : client_id;
    if (resolved.size() > kClientIdMaxLen) {
        return Status::InvalidArg;
    }
    if (!out.username.assign(username) || !out.password.assign(password) ||
        !out.client_id.assign(resolved)) {
        out = Credentials{};
        return Status::InvalidArg;
    }
    return Status::Ok;
}

Status build_uri(std::string_view host, uint16_t port, bool tls,
                 FixedString<256>& out) noexcept
{
    if (host.empty() || host.size() > kHostMaxLen ||
        host.find("://") != std::string_view::npos ||
        host.find('/') != std::string_view::npos ||
        host.find(' ') != std::string_view::npos ||
        host.find('\t') != std::string_view::npos) {
        return Status::InvalidArg;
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
    const bool ok = out.append(tls ? "mqtts://" : "mqtt://") && out.append(host) &&
                    out.append(":") && out.append(std::string_view(port_buf, port_len));
    if (!ok) {
        out.clear();
        return Status::NoMem;
    }
    return Status::Ok;
}

// ---- Topics -------------------------------------------------------------

Status build_topic(TopicKind kind, std::string_view id, TopicStyle style,
                   TopicString& out) noexcept
{
    return build_topic_internal(kind, id, style, out);
}

bool topic_id_valid(std::string_view id) noexcept
{
    return id_valid(id);
}

bool parse_uplink_topic(std::string_view topic, TopicStyle style,
                        UplinkTopic& out) noexcept
{
    const std::string_view t = trim_ws(topic);
    UplinkTopic parsed{};
    if (style == TopicStyle::Short) {
        if (t == "v2/t") {
            parsed.kind = UplinkKind::Telemetry;
            out = parsed;
            return true;
        }
        if (t == "v2/a") {
            parsed.kind = UplinkKind::AttrReport;
            out = parsed;
            return true;
        }
        if (starts_with(t, "v2/a/req/")) {
            const std::string_view id = t.substr(9);
            if (!id_valid(id)) {
                return false;
            }
            parsed.kind = UplinkKind::AttrRequest;
            parsed.id = id;
            out = parsed;
            return true;
        }
        if (starts_with(t, "v2/r/res/")) {
            const std::string_view id = t.substr(9);
            if (!id_valid(id)) {
                return false;
            }
            parsed.kind = UplinkKind::RpcResponse;
            parsed.id = id;
            out = parsed;
            return true;
        }
        return false;
    }

    if (t == "v1/devices/me/telemetry") {
        parsed.kind = UplinkKind::Telemetry;
        out = parsed;
        return true;
    }
    if (t == "v1/devices/me/attributes") {
        parsed.kind = UplinkKind::AttrReport;
        out = parsed;
        return true;
    }
    if (starts_with(t, "v1/devices/me/attributes/request/")) {
        constexpr std::string_view prefix = "v1/devices/me/attributes/request/";
        const std::string_view id = t.substr(prefix.size());
        if (!id_valid(id)) {
            return false;
        }
        parsed.kind = UplinkKind::AttrRequest;
        parsed.id = id;
        out = parsed;
        return true;
    }
    constexpr std::string_view kRpcResp = "v1/devices/me/rpc/response/";
    if (starts_with(t, kRpcResp)) {
        const std::string_view id = t.substr(kRpcResp.size());
        if (!id_valid(id)) {
            return false;
        }
        parsed.kind = UplinkKind::RpcResponse;
        parsed.id = id;
        out = parsed;
        return true;
    }
    // The platform accepts the v2 RPC response path for the standard dialect too.
    constexpr std::string_view kV2RpcResp = "v2/devices/me/rpc/response/";
    if (starts_with(t, kV2RpcResp)) {
        const std::string_view id = t.substr(kV2RpcResp.size());
        if (!id_valid(id)) {
            return false;
        }
        parsed.kind = UplinkKind::RpcResponse;
        parsed.id = id;
        out = parsed;
        return true;
    }
    return false;
}

bool parse_downlink_topic(std::string_view topic, TopicStyle style,
                          DownlinkTopic& out) noexcept
{
    const std::string_view t = trim_ws(topic);
    DownlinkTopic parsed{};
    if (style == TopicStyle::Short) {
        if (t == "v2/a") {
            parsed.kind = DownlinkKind::AttrUpdate;
            out = parsed;
            return true;
        }
        if (starts_with(t, "v2/a/res/")) {
            const std::string_view id = t.substr(9);
            if (!id_valid(id)) {
                return false;
            }
            parsed.kind = DownlinkKind::AttrResponse;
            parsed.id = id;
            out = parsed;
            return true;
        }
        if (starts_with(t, "v2/r/req/")) {
            const std::string_view id = t.substr(9);
            if (!id_valid(id)) {
                return false;
            }
            parsed.kind = DownlinkKind::RpcRequest;
            parsed.id = id;
            out = parsed;
            return true;
        }
        return false;
    }

    if (t == "v1/devices/me/attributes") {
        parsed.kind = DownlinkKind::AttrUpdate;
        out = parsed;
        return true;
    }
    constexpr std::string_view kAttrResp = "v1/devices/me/attributes/response/";
    if (starts_with(t, kAttrResp)) {
        const std::string_view id = t.substr(kAttrResp.size());
        if (!id_valid(id)) {
            return false;
        }
        parsed.kind = DownlinkKind::AttrResponse;
        parsed.id = id;
        out = parsed;
        return true;
    }
    constexpr std::string_view kRpcReq = "v1/devices/me/rpc/request/";
    if (starts_with(t, kRpcReq)) {
        const std::string_view id = t.substr(kRpcReq.size());
        if (!id_valid(id)) {
            return false;
        }
        parsed.kind = DownlinkKind::RpcRequest;
        parsed.id = id;
        out = parsed;
        return true;
    }
    return false;
}

// ---- Uplink conversion --------------------------------------------------

Status encode_uplink(Channel ch, std::string_view json, std::string_view message_id,
                     TopicStyle style, TopicString& topic_out,
                     std::span<char> body_out, size_t& body_len) noexcept
{
    body_len = 0;
    topic_out.clear();
    if (is_downlink(ch)) {
        return Status::InvalidArg;
    }
    if (json.empty()) {
        return Status::InvalidArg;
    }
    if (!scan::valid_json_text(json)) {
        return Status::ParseError;
    }
    const std::string_view t = trim_ws(json);
    if (t.empty()) {
        return Status::ParseError;
    }
    JsonReader rd(t);
    char id_scratch[COGITOR_IOT_ID_MAX];
    char scratch[256];

    switch (ch) {
    case Channel::Telemetry:
    case Channel::AttrReport: {
        const TopicKind kind = ch == Channel::Telemetry ? TopicKind::Telemetry
                                                        : TopicKind::Attributes;
        const Status ts = build_topic(kind, {}, style, topic_out);
        if (ts != Status::Ok) {
            return ts;
        }
        return copy_trimmed(t, body_out, body_len);
    }
    case Channel::AttrRequest: {
        if (t.front() != '{' || !validate_object(t)) {
            return Status::ParseError;
        }
        std::string_view id;
        if (!id_text(rd, message_id, std::span<char>(id_scratch, sizeof(id_scratch)), id, true) ||
            !id_valid(id)) {
            return Status::InvalidArg;
        }
        const Status ts = build_topic(TopicKind::AttrRequest, id, style, topic_out);
        if (ts != Status::Ok) {
            return ts;
        }
        std::string_view reported;
        std::string_view desired;
        const bool has_reported = rd.find("reported", reported) && !JsonReader::is_null(reported);
        const bool has_desired = rd.find("desired", desired) && !JsonReader::is_null(desired);
        if (has_reported && !validate_array(reported)) {
            return Status::ParseError;
        }
        if (has_desired && !validate_array(desired)) {
            return Status::ParseError;
        }
        std::string_view passthrough_client;
        std::string_view passthrough_shared;
        const bool has_passthrough_client =
            rd.find("clientKeys", passthrough_client) && !JsonReader::is_null(passthrough_client);
        const bool has_passthrough_shared =
            rd.find("sharedKeys", passthrough_shared) && !JsonReader::is_null(passthrough_shared);

        JsonWriter w(body_out);
        if (!w.begin_object()) {
            return Status::NoMem;
        }
        if (has_reported || has_desired) {
            if (has_reported) {
                if (!(w.key("clientKeys") && w.raw(reported))) {
                    return w.overflowed() ? Status::NoMem : Status::ParseError;
                }
            }
            if (has_desired) {
                if (!(w.key("sharedKeys") && w.raw(desired))) {
                    return w.overflowed() ? Status::NoMem : Status::ParseError;
                }
            }
        } else if (has_passthrough_client || has_passthrough_shared) {
            // Already wire-shaped; pass through.
            if (has_passthrough_client) {
                if (!(w.key("clientKeys") && w.raw(passthrough_client))) {
                    return w.overflowed() ? Status::NoMem : Status::ParseError;
                }
            }
            if (has_passthrough_shared) {
                if (!(w.key("sharedKeys") && w.raw(passthrough_shared))) {
                    return w.overflowed() ? Status::NoMem : Status::ParseError;
                }
            }
        }
        if (!w.end_object()) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        return finish_body(w, body_len);
    }
    case Channel::RpcResponse: {
        if (t.front() != '{' || !validate_object(t)) {
            return Status::ParseError;
        }
        std::string_view id;
        if (!id_text(rd, message_id, std::span<char>(id_scratch, sizeof(id_scratch)), id, true) ||
            !id_valid(id)) {
            return Status::InvalidArg;
        }
        int64_t code = 0;
        std::string_view raw_code;
        if (rd.find("code", raw_code) && !JsonReader::is_null(raw_code)) {
            if (raw_code.front() == '"') {
                if (!scan::decode_string(raw_code, std::span<char>(scratch, sizeof(scratch)), raw_code)) {
                    return Status::ParseError;
                }
            }
            if (!JsonReader::as_i64(raw_code, code)) {
                return Status::ParseError;
            }
        }
        std::string_view message;
        bool mfound = false;
        if (!string_field(rd, "message", std::span<char>(scratch, sizeof(scratch)), message, mfound)) {
            return Status::ParseError;
        }
        std::string_view data;
        const bool has_data = rd.find("data", data) && !JsonReader::is_null(data);

        bool collision = false;
        if (code == 0 && has_data && validate_object(data)) {
            JsonReader data_rd(data);
            std::string_view data_id;
            std::string_view data_code;
            if (data_rd.find("id", data_id) && is_nonempty_json_string(data_id) &&
                data_rd.find("code", data_code) && is_numeric_json(data_code)) {
                collision = true;
            }
        }

        const Status ts = build_topic(TopicKind::RpcResponse, id, style, topic_out);
        if (ts != Status::Ok) {
            return ts;
        }
        if (code == 0 && !collision) {
            if (!has_data) {
                return Status::Ok;
            }
            return copy_trimmed(data, body_out, body_len);
        }

        // Internal-shaped payload: platform passes it through unchanged when
        // top-level id is non-empty and code is numeric.
        JsonWriter w(body_out);
        bool ok = w.begin_object() && w.key("id") && w.string(id) &&
                  w.key("code") && w.i64(code) &&
                  w.key("message") && w.string(message);
        if (ok && has_data) {
            ok = w.key("data") && w.raw(data);
        }
        ok = ok && w.end_object();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        return finish_body(w, body_len);
    }
    default:
        return Status::Unsupported;
    }
}

// ---- Downlink conversion ------------------------------------------------

Status decode_downlink(std::string_view topic, std::string_view payload,
                       TopicStyle style, Channel& channel_out,
                       std::span<char> json_out, size_t& json_len) noexcept
{
    json_len = 0;
    DownlinkTopic dt{};
    if (!parse_downlink_topic(topic, style, dt)) {
        return Status::NotFound;
    }
    switch (dt.kind) {
    case DownlinkKind::AttrUpdate:
        if (!scan::valid_json_text(payload)) {
            return Status::ParseError;
        }
        channel_out = Channel::AttrUpdate;
        return copy_trimmed(payload, json_out, json_len);
    case DownlinkKind::AttrResponse: {
        if (!validate_object(payload)) {
            return Status::ParseError;
        }
        JsonReader rd(payload);
        std::string_view raw;
        std::string_view reported;
        bool has_reported = false;
        if (rd.find("client", raw) && !JsonReader::is_null(raw)) {
            reported = raw;
            has_reported = true;
        } else if (rd.find("reported", raw) && !JsonReader::is_null(raw)) {
            reported = raw;
            has_reported = true;
        }
        std::string_view desired;
        bool has_desired = false;
        if (rd.find("shared", raw) && !JsonReader::is_null(raw)) {
            desired = raw;
            has_desired = true;
        } else if (rd.find("desired", raw) && !JsonReader::is_null(raw)) {
            desired = raw;
            has_desired = true;
        }
        JsonWriter w(json_out);
        bool ok = w.begin_object() && w.key("id") && w.string(dt.id);
        if (ok && has_reported) {
            ok = w.key("reported") && w.raw(reported);
        }
        if (ok && has_desired) {
            ok = w.key("desired") && w.raw(desired);
        }
        ok = ok && w.end_object();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        const Result<size_t> fin = w.finish();
        if (!fin) {
            return fin.status();
        }
        json_len = fin.value();
        channel_out = Channel::AttrResponse;
        return Status::Ok;
    }
    case DownlinkKind::RpcRequest: {
        if (!validate_object(payload)) {
            return Status::ParseError;
        }
        JsonReader rd(payload);
        std::string_view raw_method;
        if (!rd.find("method", raw_method)) {
            return Status::ParseError;
        }
        char method_scratch[COGITOR_IOT_RPC_METHOD_MAX];
        std::string_view method;
        if (!scan::decode_string(raw_method,
                                   std::span<char>(method_scratch, sizeof(method_scratch)),
                                   method) ||
            method.empty()) {
            return Status::ParseError;
        }
        std::string_view params;
        const bool has_params = rd.find("params", params) && !JsonReader::is_null(params);
        JsonWriter w(json_out);
        bool ok = w.begin_object() && w.key("id") && w.string(dt.id) &&
                  w.key("method") && w.string(method) && w.key("params");
        if (ok) {
            ok = has_params ? w.raw(params) : w.raw("{}");
        }
        ok = ok && w.end_object();
        if (!ok) {
            return w.overflowed() ? Status::NoMem : Status::ParseError;
        }
        const Result<size_t> fin = w.finish();
        if (!fin) {
            return fin.status();
        }
        json_len = fin.value();
        channel_out = Channel::RpcRequest;
        return Status::Ok;
    }
    }
    return Status::Unsupported;
}

// ---- Transport ----------------------------------------------------------

ThingsBoardTransport::ThingsBoardTransport(mqtt::Client& client, const Config& cfg,
                                           const ThingsBoardOptions& opts) noexcept
    : client_(client), cfg_(cfg), opts_(opts)
{
    client_.on_publish(cogitor::bind<&ThingsBoardTransport::on_client_publish>(this));
}

ThingsBoardTransport::ThingsBoardTransport(mqtt::Client& client, const Config& cfg,
                                           const Credentials& creds,
                                           const ThingsBoardOptions& opts) noexcept
    : client_(client), cfg_(cfg), opts_(opts), has_custom_creds_(true), custom_creds_(creds)
{
    client_.on_publish(cogitor::bind<&ThingsBoardTransport::on_client_publish>(this));
}

uint32_t ThingsBoardTransport::now_ms() const noexcept
{
    return clock_ != nullptr ? clock_() : hal::now_ms();
}

Status ThingsBoardTransport::prepare() noexcept
{
    if (cfg_.host.empty() || cfg_.port == 0u || cfg_.host.size() > kHostMaxLen ||
        cfg_.host.find("://") != std::string_view::npos) {
        return Status::InvalidArg;
    }
    telemetry_topic_.clear();
    attributes_topic_.clear();
    const Status t0 = build_topic_internal(TopicKind::Telemetry, {}, cfg_.style, telemetry_topic_);
    const Status t1 = build_topic_internal(TopicKind::Attributes, {}, cfg_.style, attributes_topic_);
    const Status s0 = build_topic_internal(TopicKind::Attributes, {}, cfg_.style, sub_filters_[0]);
    const Status s1 = build_topic_internal(TopicKind::AttrResponse, "+", cfg_.style, sub_filters_[1]);
    const Status s2 = build_topic_internal(TopicKind::RpcRequest, "+", cfg_.style, sub_filters_[2]);
    if (t0 != Status::Ok || t1 != Status::Ok || s0 != Status::Ok || s1 != Status::Ok ||
        s2 != Status::Ok) {
        return Status::NoMem;
    }

    if (has_custom_creds_) {
        if (custom_creds_.username.empty()) {
            return Status::InvalidArg;
        }
        if (!username_.assign(custom_creds_.username.view()) ||
            !password_.assign(custom_creds_.password.view())) {
            return Status::InvalidArg;
        }
    } else {
        if (cfg_.access_token.empty() || cfg_.access_token.size() > kTokenMaxLen) {
            return Status::InvalidArg;
        }
        if (!username_.assign(cfg_.access_token)) {
            return Status::InvalidArg;
        }
        password_.clear();
    }

    if (!cfg_.client_id.empty()) {
        if (cfg_.client_id.size() > kClientIdMaxLen || !client_id_.assign(cfg_.client_id)) {
            return Status::InvalidArg;
        }
    } else if (has_custom_creds_ && !custom_creds_.client_id.empty()) {
        if (custom_creds_.client_id.size() > kClientIdMaxLen ||
            !client_id_.assign(custom_creds_.client_id.view())) {
            return Status::InvalidArg;
        }
    } else if (!cfg_.device_id.empty()) {
        const Status cs = build_client_id(cfg_.device_id, client_id_);
        if (cs != Status::Ok) {
            return cs;
        }
    } else if (!client_id_.assign(default_client_id())) {
        return Status::NoMem;
    }
    prepared_ = true;
    return Status::Ok;
}

Status ThingsBoardTransport::connect_once() noexcept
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

    mqtt::Status ms = client_.connect(cfg_.host, cfg_.port, cc, opts_.connect_timeout_ms);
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

    mqtt::Subscription subs[3] = {};
    for (size_t i = 0; i < 3u; ++i) {
        subs[i].filter = sub_filters_[i].view();
        subs[i].qos = mqtt::QoS::AtLeastOnce;
    }
    ms = client_.subscribe(std::span<const mqtt::Subscription>(subs, 3));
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

void ThingsBoardTransport::schedule_reconnect(uint32_t now) noexcept
{
    const uint32_t min_ms = opts_.reconnect_min_ms;
    const uint32_t max_ms = opts_.reconnect_max_ms < min_ms ? min_ms : opts_.reconnect_max_ms;
    if (!reconnect_delay_armed_) {
        reconnect_delay_ms_ = min_ms;
        reconnect_delay_armed_ = true;
    }
    next_reconnect_at_ms_ = now + reconnect_delay_ms_;
    const uint64_t doubled = static_cast<uint64_t>(reconnect_delay_ms_) * 2u;
    reconnect_delay_ms_ = doubled > max_ms ? max_ms : static_cast<uint32_t>(doubled);
}

void ThingsBoardTransport::handle_link_lost() noexcept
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

Status ThingsBoardTransport::start()
{
    if (started_) {
        return Status::Ok;
    }
    clock_ = opts_.clock != nullptr ? opts_.clock : &hal::now_ms;
    prepared_ = false;
    reconnect_delay_armed_ = false;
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

void ThingsBoardTransport::stop() noexcept
{
    const bool was_connected = connected_;
    started_ = false;
    connected_ = false;
    reconnect_delay_armed_ = false;
    (void)client_.disconnect();
    if (was_connected && on_disconnected) {
        on_disconnected();
    }
}

bool ThingsBoardTransport::connected() const noexcept
{
    return started_ && connected_ && client_.connected();
}

Status ThingsBoardTransport::send(Channel ch, std::string_view json, QoS qos, bool retain)
{
    if (is_downlink(ch) || json.empty()) {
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
    size_t body_len = 0;
    const Status es = encode_uplink(
        ch, json, std::string_view(mid_buf, mid_len), cfg_.style, uplink_topic_,
        std::span<char>(uplink_body_, sizeof(uplink_body_)), body_len);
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

void ThingsBoardTransport::poll(uint32_t timeout_ms) noexcept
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

void ThingsBoardTransport::on_client_publish(const mqtt::PublishView& msg) noexcept
{
    Channel ch{};
    size_t len = 0;
    const std::string_view payload(reinterpret_cast<const char*>(msg.payload.data()),
                                   msg.payload.size());
    const Status ds = decode_downlink(
        msg.topic, payload, cfg_.style, ch,
        std::span<char>(downlink_body_, sizeof(downlink_body_)), len);
    if (ds != Status::Ok) {
        return;
    }
    if (on_message) {
        on_message(ch, std::string_view(downlink_body_, len));
    }
}

} // namespace cogitor::adapter::thingsboard
