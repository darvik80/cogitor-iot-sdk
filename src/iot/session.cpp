#include "cogitor/iot/session.hpp"

#include <cstring>

namespace cogitor::iot {

namespace {

bool is_ws(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::string_view trim(std::string_view s) noexcept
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

bool parse_id_value(std::string_view raw,
                    FixedString<COGITOR_IOT_ID_MAX>& out) noexcept
{
    raw = trim(raw);
    if (raw.empty()) {
        return false;
    }
    if (raw.front() == '"') {
        char scratch[COGITOR_IOT_ID_MAX];
        std::string_view decoded;
        if (!JsonReader::as_string(raw, std::span<char>(scratch, sizeof(scratch)), decoded)) {
            return false;
        }
        return out.assign(decoded);
    }
    if (raw.front() == '{' || raw.front() == '[' || JsonReader::is_null(raw) ||
        raw == "true" || raw == "false") {
        return false;
    }
    // Unquoted JSON numbers are accepted as decimal ids.
    bool has_digit = false;
    for (size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '-') {
            if (i != 0u) {
                return false;
            }
            continue;
        }
        if (c < '0' || c > '9') {
            return false;
        }
        has_digit = true;
    }
    return has_digit && out.assign(raw);
}

bool parse_i64_flexible(std::string_view raw, int64_t& out) noexcept
{
    raw = trim(raw);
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

size_t decimal_u32(uint32_t value, char* dst, size_t cap) noexcept
{
    char tmp[10];
    size_t n = 0;
    do {
        tmp[n++] = static_cast<char>('0' + (value % 10u));
        value /= 10u;
    } while (value > 0u && n < sizeof(tmp));
    if (cap < n) {
        return 0;
    }
    for (size_t i = 0; i < n; ++i) {
        dst[i] = tmp[n - 1u - i];
    }
    return n;
}

} // namespace

Session::Session(Transport& transport, const DeviceConfig& cfg,
                 hal::Storage& storage) noexcept
    : transport_(transport), cfg_(cfg), storage_(storage)
{
}

Session::~Session() noexcept
{
    transport_.on_connected = {};
    transport_.on_disconnected = {};
    transport_.on_message = {};
}

Status Session::start() noexcept
{
    transport_.on_connected = cogitor::bind<&Session::on_transport_connected>(this);
    transport_.on_disconnected = cogitor::bind<&Session::on_transport_disconnected>(this);
    transport_.on_message = cogitor::bind<&Session::on_transport_message>(this);
    const Status st = transport_.start();
    if (transport_.connected() && !online_) {
        on_transport_connected();
    }
    return st;
}

void Session::stop() noexcept
{
    transport_.stop();
    if (online_) {
        on_transport_disconnected();
    }
    transport_.on_connected = {};
    transport_.on_disconnected = {};
    transport_.on_message = {};
}

void Session::poll(uint32_t timeout_ms) noexcept
{
    transport_.poll(timeout_ms);
}

bool Session::online() const noexcept
{
    return online_;
}

void Session::on_transport_connected() noexcept
{
    if (online_) {
        return;
    }
    online_ = true;
    if (on_online) {
        on_online();
    }
}

void Session::on_transport_disconnected() noexcept
{
    if (!online_) {
        return;
    }
    online_ = false;
    if (on_offline) {
        on_offline();
    }
}

Status Session::send_json(Channel ch, std::string_view json, QoS qos)
{
    if (json.empty()) {
        return Status::InvalidArg;
    }
    return transport_.send(ch, json, qos, false);
}

Status Session::telemetry(std::string_view json, QoS qos)
{
    return send_json(Channel::Telemetry, json, qos);
}

Status Session::attribute_report(std::string_view json, QoS qos)
{
    return send_json(Channel::AttrReport, json, qos);
}

Status Session::event(std::string_view json, QoS qos)
{
    return send_json(Channel::Events, json, qos);
}

Status Session::log(std::string_view json, QoS qos)
{
    return send_json(Channel::Logs, json, qos);
}

uint32_t Session::next_request_id() noexcept
{
    ++request_seq_;
    if (request_seq_ == 0u) {
        request_seq_ = 1u;
    }
    return request_seq_;
}

Status Session::respond_rpc(std::string_view request_id, int code,
                            std::string_view message, std::string_view data_json,
                            QoS qos)
{
    if (request_id.empty()) {
        return Status::InvalidArg;
    }
    JsonWriter w(std::span<char>(uplink_json_, sizeof(uplink_json_)));
    bool ok = w.begin_object() &&
              w.key("id") && w.string(request_id) &&
              w.key("code") && w.i64(code) &&
              w.key("message") && w.string(message);
    if (ok && !data_json.empty()) {
        ok = w.key("data") && w.raw(data_json);
    }
    ok = ok && w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::InvalidArg;
    }
    const Result<size_t> finished = w.finish();
    if (!finished) {
        return finished.status();
    }
    return send_json(Channel::RpcResponse,
                     std::string_view(uplink_json_, finished.value()), qos);
}

Status Session::request_attributes(bool reported_all, bool desired_all, QoS qos)
{
    if (!reported_all && !desired_all) {
        return Status::InvalidArg;
    }
    char id_buf[16];
    const size_t id_len = decimal_u32(next_request_id(), id_buf, sizeof(id_buf));
    if (id_len == 0u) {
        return Status::NoMem;
    }
    JsonWriter w(std::span<char>(uplink_json_, sizeof(uplink_json_)));
    bool ok = w.begin_object() &&
              w.key("id") && w.string(std::string_view(id_buf, id_len));
    if (ok && reported_all) {
        ok = w.key("reported") && w.begin_array() && w.string("*") && w.end_array();
    }
    if (ok && desired_all) {
        ok = w.key("desired") && w.begin_array() && w.string("*") && w.end_array();
    }
    ok = ok && w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::InvalidArg;
    }
    const Result<size_t> finished = w.finish();
    if (!finished) {
        return finished.status();
    }
    return send_json(Channel::AttrRequest,
                     std::string_view(uplink_json_, finished.value()), qos);
}

Status Session::request_ntp(int64_t device_send_ms, QoS qos)
{
    char id_buf[16];
    const size_t id_len = decimal_u32(next_request_id(), id_buf, sizeof(id_buf));
    if (id_len == 0u) {
        return Status::NoMem;
    }
    JsonWriter w(std::span<char>(uplink_json_, sizeof(uplink_json_)));
    const bool ok = w.begin_object() &&
                    w.key("id") && w.string(std::string_view(id_buf, id_len)) &&
                    w.key("deviceSendTime") && w.i64(device_send_ms) &&
                    w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::InvalidArg;
    }
    const Result<size_t> finished = w.finish();
    if (!finished) {
        return finished.status();
    }
    return send_json(Channel::NtpRequest,
                     std::string_view(uplink_json_, finished.value()), qos);
}

Status Session::ota_version(std::string_view version, std::string_view module, QoS qos)
{
    if (version.empty() || module.empty()) {
        return Status::InvalidArg;
    }
    JsonWriter w(std::span<char>(uplink_json_, sizeof(uplink_json_)));
    const bool ok = w.begin_object() &&
                    w.key("version") && w.string(version) &&
                    w.key("module") && w.string(module) &&
                    w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::InvalidArg;
    }
    const Result<size_t> finished = w.finish();
    if (!finished) {
        return finished.status();
    }
    return send_json(Channel::OtaVersion,
                     std::string_view(uplink_json_, finished.value()), qos);
}

Status Session::ota_query(std::string_view module, std::string_view version, QoS qos)
{
    if (module.empty()) {
        return Status::InvalidArg;
    }
    JsonWriter w(std::span<char>(uplink_json_, sizeof(uplink_json_)));
    bool ok = w.begin_object() &&
              w.key("module") && w.string(module);
    if (ok && !version.empty()) {
        ok = w.key("version") && w.string(version);
    }
    ok = ok && w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::InvalidArg;
    }
    const Result<size_t> finished = w.finish();
    if (!finished) {
        return finished.status();
    }
    return send_json(Channel::OtaQuery,
                     std::string_view(uplink_json_, finished.value()), qos);
}

Status Session::ota_progress(std::string_view module, int step,
                             std::string_view desc, QoS qos)
{
    if (module.empty() || step < -4 || step > 101) {
        return Status::InvalidArg;
    }
    JsonWriter w(std::span<char>(uplink_json_, sizeof(uplink_json_)));
    const bool ok = w.begin_object() &&
                    w.key("module") && w.string(module) &&
                    w.key("step") && w.i64(step) &&
                    w.key("desc") && w.string(desc) &&
                    w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::InvalidArg;
    }
    const Result<size_t> finished = w.finish();
    if (!finished) {
        return finished.status();
    }
    return send_json(Channel::OtaProgress,
                     std::string_view(uplink_json_, finished.value()), qos);
}

Status Session::register_rpc(std::string_view method, RpcHandler handler) noexcept
{
    if (method.empty() || method.size() > COGITOR_IOT_RPC_METHOD_MAX || !handler) {
        return Status::InvalidArg;
    }
    for (uint8_t i = 0; i < rpc_count_; ++i) {
        if (std::string_view(rpc_[i].method, rpc_[i].method_len) == method) {
            return Status::InvalidArg;
        }
    }
    if (rpc_count_ >= COGITOR_IOT_MAX_RPC) {
        return Status::NoMem;
    }
    RpcEntry& entry = rpc_[rpc_count_];
    std::memcpy(entry.method, method.data(), method.size());
    entry.method_len = static_cast<uint16_t>(method.size());
    entry.handler = handler;
    ++rpc_count_;
    return Status::Ok;
}

void Session::on_transport_message(Channel ch, std::string_view json) noexcept
{
    switch (ch) {
    case Channel::AttrUpdate:
        if (on_attribute_update) {
            on_attribute_update(json);
        }
        break;
    case Channel::AttrResponse:
        handle_attr_response(json);
        break;
    case Channel::NtpResponse:
        handle_ntp_response(json);
        break;
    case Channel::RpcRequest:
        handle_rpc_request(json);
        break;
    case Channel::OtaUpdate:
        if (on_ota_update) {
            on_ota_update(json);
        }
        break;
    case Channel::OtaCancel:
        if (on_ota_cancel) {
            on_ota_cancel(json);
        }
        break;
    default:
        break;
    }
}

void Session::handle_attr_response(std::string_view json) noexcept
{
    if (!on_attribute_response) {
        return;
    }
    JsonReader rd(json);
    std::string_view raw_id;
    if (!rd.find("id", raw_id)) {
        return;
    }
    FixedString<COGITOR_IOT_ID_MAX> id;
    if (!parse_id_value(raw_id, id) || id.empty()) {
        return;
    }
    on_attribute_response(id.view(), json);
}

void Session::handle_ntp_response(std::string_view json) noexcept
{
    if (!on_ntp_response) {
        return;
    }
    JsonReader rd(json);
    NtpResult result{};
    std::string_view raw;
    if (rd.find("deviceSendTime", raw)) {
        (void)parse_i64_flexible(raw, result.device_send_ms);
    }
    if (rd.find("serverRecvTime", raw)) {
        (void)parse_i64_flexible(raw, result.server_recv_ms);
    }
    if (rd.find("serverSendTime", raw)) {
        (void)parse_i64_flexible(raw, result.server_send_ms);
    }
    int64_t server_time = 0;
    if (rd.find("serverTime", raw) && parse_i64_flexible(raw, server_time) &&
        result.server_send_ms == 0 && server_time != 0) {
        result.server_send_ms = server_time;
        if (result.server_recv_ms == 0) {
            result.server_recv_ms = server_time;
        }
    }
    on_ntp_response(result);
}

bool Session::write_rpc_catalog(JsonWriter& w) noexcept
{
    if (!w.begin_array()) {
        return false;
    }
    for (uint8_t i = 0; i < rpc_count_; ++i) {
        if (!w.begin_object() || !w.key("method") ||
            !w.string(std::string_view(rpc_[i].method, rpc_[i].method_len)) ||
            !w.end_object()) {
            return false;
        }
    }
    return w.end_array();
}

void Session::handle_rpc_request(std::string_view json) noexcept
{
    JsonReader rd(json);
    std::string_view raw_id;
    if (!rd.find("id", raw_id)) {
        return;
    }
    FixedString<COGITOR_IOT_ID_MAX> id;
    if (!parse_id_value(raw_id, id) || id.empty()) {
        return;
    }

    std::string_view raw_method;
    if (!rd.find("method", raw_method)) {
        return;
    }
    char method_buf[COGITOR_IOT_RPC_METHOD_MAX];
    std::string_view method;
    if (!JsonReader::as_string(raw_method,
                               std::span<char>(method_buf, sizeof(method_buf)), method) ||
        method.empty() || method.size() > COGITOR_IOT_RPC_METHOD_MAX) {
        return;
    }

    std::string_view params = "{}";
    std::string_view raw_params;
    if (rd.find("params", raw_params) && !JsonReader::is_null(raw_params)) {
        params = trim(raw_params);
        if (params.size() > COGITOR_IOT_RPC_PARAMS_MAX) {
            (void)respond_rpc(id.view(), 400, "params too large");
            return;
        }
    }

    const RpcEntry* found = nullptr;
    for (uint8_t i = 0; i < rpc_count_; ++i) {
        if (std::string_view(rpc_[i].method, rpc_[i].method_len) == method) {
            found = &rpc_[i];
            break;
        }
    }
    if (found == nullptr) {
        // The platform's built-in method catalog. Handlers carry no parameter
        // schema, so only names are advertised. An app-registered "rpc-list"
        // handler shadows this and can report richer entries.
        if (method != "rpc-list" && method != "rpc_list") {
            (void)respond_rpc(id.view(), 404, "unknown method");
            return;
        }
        JsonWriter catalog(std::span<char>(rpc_resp_buf_, sizeof(rpc_resp_buf_)));
        const Result<size_t> done = write_rpc_catalog(catalog) ? catalog.finish()
                                                              : Result<size_t>{Status::NoMem};
        if (!done) {
            (void)respond_rpc(id.view(), 500, "catalog too large");
            return;
        }
        (void)respond_rpc(id.view(), 0, "ok", std::string_view(rpc_resp_buf_, done.value()));
        return;
    }

    JsonWriter writer(std::span<char>(rpc_resp_buf_, sizeof(rpc_resp_buf_)));
    const int code = found->handler(params, writer);
    const Result<size_t> finished = writer.finish();
    if (!finished) {
        (void)respond_rpc(id.view(), 500,
                          finished.status() == Status::NoMem ? "response too large"
                                                             : "invalid response");
        return;
    }
    std::string_view data;
    if (finished.value() > 0u) {
        data = std::string_view(rpc_resp_buf_, finished.value());
    }
    (void)respond_rpc(id.view(), code, code == 0 ? "ok" : "error", data);
}

} // namespace cogitor::iot
