#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cogitor/iot/session.hpp"
#include "harness.hpp"

namespace tests {

namespace {

using namespace cogitor;

struct FakeTransport final : iot::Transport {
    const char* name() const noexcept override { return "fake"; }

    Status start_status = Status::Ok;
    bool connect_on_start = true;
    bool notify_on_start = true;
    bool notify_on_stop = true;
    Status send_status = Status::Ok;
    int start_count = 0;
    int stop_count = 0;
    bool connected_ = false;

    struct Sent {
        iot::Channel ch = iot::Channel::Telemetry;
        std::string json;
        iot::QoS qos = iot::QoS::AtLeastOnce;
        bool retain = false;
    };
    std::vector<Sent> sent;

    Status start() override
    {
        ++start_count;
        if (start_status != Status::Ok) {
            return start_status;
        }
        if (connect_on_start && !connected_) {
            connected_ = true;
            if (notify_on_start && on_connected) {
                on_connected();
            }
        }
        return Status::Ok;
    }

    void stop() noexcept override
    {
        ++stop_count;
        if (connected_) {
            connected_ = false;
            if (notify_on_stop && on_disconnected) {
                on_disconnected();
            }
        }
    }

    bool connected() const noexcept override { return connected_; }

    Status send(iot::Channel ch, std::string_view json, iot::QoS qos, bool retain) override
    {
        if (!connected_) {
            return Status::Closed;
        }
        if (send_status != Status::Ok) {
            return send_status;
        }
        sent.push_back(Sent{ch, std::string(json), qos, retain});
        return Status::Ok;
    }

    void emit_connected()
    {
        if (!connected_) {
            connected_ = true;
            if (on_connected) {
                on_connected();
            }
        }
    }

    void emit_disconnected()
    {
        if (connected_) {
            connected_ = false;
            if (on_disconnected) {
                on_disconnected();
            }
        }
    }

    void emit_message(iot::Channel ch, std::string_view json)
    {
        if (on_message) {
            on_message(ch, json);
        }
    }
};

struct FakeStorage final : hal::Storage {
    Result<size_t> get(std::string_view, std::span<uint8_t>) override
    {
        return Status::NotFound;
    }
    Status set(std::string_view, std::span<const uint8_t>) override { return Status::Ok; }
    Status erase(std::string_view) override { return Status::Ok; }
    Status commit() override { return Status::Ok; }
};

struct SessObs {
    int online = 0;
    int offline = 0;
    int attr_updates = 0;
    int attr_responses = 0;
    int ntp_responses = 0;
    int ota_updates = 0;
    int ota_cancels = 0;
    int handler_calls = 0;
    std::string last_json;
    std::string last_ota;
    std::string last_id;
    std::string last_params;
    iot::NtpResult ntp{};
};

SessObs* g_sess = nullptr;

void sess_online()
{
    if (g_sess != nullptr) {
        ++g_sess->online;
    }
}

void sess_offline()
{
    if (g_sess != nullptr) {
        ++g_sess->offline;
    }
}

void sess_attr_update(std::string_view json)
{
    if (g_sess != nullptr) {
        ++g_sess->attr_updates;
        g_sess->last_json.assign(json);
    }
}

void sess_attr_response(std::string_view id, std::string_view json)
{
    if (g_sess != nullptr) {
        ++g_sess->attr_responses;
        g_sess->last_id.assign(id);
        g_sess->last_json.assign(json);
    }
}

void sess_ntp(const iot::NtpResult& result)
{
    if (g_sess != nullptr) {
        ++g_sess->ntp_responses;
        g_sess->ntp = result;
    }
}

void sess_ota_update(std::string_view json)
{
    if (g_sess != nullptr) {
        ++g_sess->ota_updates;
        g_sess->last_ota.assign(json);
    }
}

void sess_ota_cancel(std::string_view json)
{
    if (g_sess != nullptr) {
        ++g_sess->ota_cancels;
        g_sess->last_ota.assign(json);
        g_sess->last_json.assign(json);
    }
}

int rpc_echo(std::string_view params, JsonWriter& w)
{
    if (g_sess != nullptr) {
        ++g_sess->handler_calls;
        g_sess->last_params.assign(params);
    }
    w.raw("{\"echo\":1}");
    return 0;
}

int rpc_fail(std::string_view params, JsonWriter& w)
{
    if (g_sess != nullptr) {
        ++g_sess->handler_calls;
        g_sess->last_params.assign(params);
    }
    w.string("detail");
    return 7;
}

int rpc_nodata(std::string_view, JsonWriter&)
{
    if (g_sess != nullptr) {
        ++g_sess->handler_calls;
    }
    return 3;
}

int rpc_open(std::string_view, JsonWriter& w)
{
    w.begin_object();
    return 0;
}

int rpc_overflow(std::string_view, JsonWriter& w)
{
    constexpr size_t kOverflow = static_cast<size_t>(COGITOR_IOT_RESP_BUF) + 64;
    char big[kOverflow];
    for (char& c : big) {
        c = 'x';
    }
    w.string(std::string_view(big, sizeof(big)));
    return 0;
}

iot::DeviceConfig cfg()
{
    iot::DeviceConfig c{};
    c.host = "h";
    return c;
}

std::string expected_rpc(const std::string& id, int code, const std::string& msg,
                         std::string_view data = {})
{
    std::string out = "{\"id\":\"" + id + "\",\"code\":" + std::to_string(code) +
                      ",\"message\":\"" + msg + "\"";
    if (!data.empty()) {
        out += ",\"data\":";
        out.append(data);
    }
    out += "}";
    return out;
}

void test_lifecycle()
{
    FakeTransport tr;
    FakeStorage st;
    SessObs obs;
    g_sess = &obs;
    {
        iot::Session s(tr, cfg(), st);
        s.on_online = fn<&sess_online>();
        s.on_offline = fn<&sess_offline>();
        CHECK(!s.online());
        s.start();
        CHECK_EQ_INT(tr.start_count, 1);
        CHECK(s.online());
        CHECK_EQ_INT(obs.online, 1);
        CHECK(static_cast<bool>(tr.on_connected));
        CHECK(static_cast<bool>(tr.on_disconnected));
        CHECK(static_cast<bool>(tr.on_message));

        // Second start does not duplicate online callback.
        s.start();
        CHECK_EQ_INT(tr.start_count, 2);
        CHECK_EQ_INT(obs.online, 1);

        tr.emit_disconnected();
        CHECK(!s.online());
        CHECK_EQ_INT(obs.offline, 1);
        tr.emit_connected();
        CHECK(s.online());
        CHECK_EQ_INT(obs.online, 2);

        s.stop();
        CHECK_EQ_INT(tr.stop_count, 1);
        CHECK(!s.online());
        CHECK_EQ_INT(obs.offline, 2);
        CHECK(!tr.on_connected);
        CHECK(!tr.on_disconnected);
        CHECK(!tr.on_message);
        // Callbacks were detached, so transport events no longer touch the session.
        tr.emit_connected();
        CHECK_EQ_INT(obs.online, 2);
    }
    // Destructor detaches callbacks as well.
    CHECK(!tr.on_connected);
    CHECK(!tr.on_message);
    g_sess = nullptr;

    // Start failure leaves session offline.
    {
        FakeTransport ft;
        ft.start_status = Status::IoError;
        ft.connect_on_start = false;
        FakeStorage fs;
        SessObs o;
        g_sess = &o;
        iot::Session s(ft, cfg(), fs);
        s.on_online = fn<&sess_online>();
        s.start();
        CHECK_EQ_INT(ft.start_count, 1);
        CHECK(!s.online());
        CHECK_EQ_INT(o.online, 0);
        g_sess = nullptr;
    }

    // Transport connected without firing callback: Session notices after start.
    {
        FakeTransport ft;
        ft.notify_on_start = false;
        FakeStorage fs;
        SessObs o;
        g_sess = &o;
        iot::Session s(ft, cfg(), fs);
        s.on_online = fn<&sess_online>();
        s.start();
        CHECK(s.online());
        CHECK_EQ_INT(o.online, 1);
        g_sess = nullptr;
    }

    // Transport does not notify on stop: Session still reports offline.
    {
        FakeTransport ft;
        ft.notify_on_stop = false;
        FakeStorage fs;
        SessObs o;
        g_sess = &o;
        iot::Session s(ft, cfg(), fs);
        s.on_offline = fn<&sess_offline>();
        s.start();
        CHECK(s.online());
        s.stop();
        CHECK(!s.online());
        CHECK_EQ_INT(o.offline, 1);
        g_sess = nullptr;
    }
}

void test_uplink()
{
    FakeTransport tr;
    FakeStorage st;
    iot::Session s(tr, cfg(), st);
    s.start();

    CHECK(s.telemetry("{\"t\":1}") == Status::Ok);
    CHECK_EQ_INT(tr.sent.size(), 1);
    CHECK(tr.sent.back().ch == iot::Channel::Telemetry);
    CHECK(tr.sent.back().json == "{\"t\":1}");
    CHECK(tr.sent.back().qos == iot::QoS::AtLeastOnce);
    CHECK(!tr.sent.back().retain);

    CHECK(s.attribute_report("{\"a\":1}", iot::QoS::AtMostOnce) == Status::Ok);
    CHECK(tr.sent.back().ch == iot::Channel::AttrReport);
    CHECK(tr.sent.back().qos == iot::QoS::AtMostOnce);

    CHECK(s.event("{\"e\":1}") == Status::Ok);
    CHECK(tr.sent.back().ch == iot::Channel::Events);

    CHECK(s.log("{\"l\":1}") == Status::Ok);
    CHECK(tr.sent.back().ch == iot::Channel::Logs);
    CHECK(tr.sent.back().qos == iot::QoS::AtMostOnce);

    CHECK(s.telemetry("") == Status::InvalidArg);
    CHECK(s.attribute_report("") == Status::InvalidArg);
    CHECK(s.event("") == Status::InvalidArg);
    CHECK(s.log("") == Status::InvalidArg);
    const size_t before = tr.sent.size();
    tr.send_status = Status::Busy;
    CHECK(s.telemetry("{}") == Status::Busy);
    CHECK_EQ_INT(tr.sent.size(), before);
    tr.send_status = Status::Ok;

    // respond_rpc
    CHECK(s.respond_rpc("", 0, "ok") == Status::InvalidArg);
    CHECK(s.respond_rpc("abc", 0, "ok", "{\"x\":1}") == Status::Ok);
    CHECK(tr.sent.back().ch == iot::Channel::RpcResponse);
    CHECK(tr.sent.back().json == expected_rpc("abc", 0, "ok", "{\"x\":1}"));
    CHECK(tr.sent.back().qos == iot::QoS::AtLeastOnce);

    CHECK(s.respond_rpc("7", 2, "", {}, iot::QoS::AtMostOnce) == Status::Ok);
    CHECK(tr.sent.back().json == expected_rpc("7", 2, ""));
    CHECK(tr.sent.back().qos == iot::QoS::AtMostOnce);

    const std::string huge(COGITOR_IOT_JSON_BUF, 'm');
    CHECK(s.respond_rpc("id", 0, huge) == Status::NoMem);
    CHECK(s.respond_rpc(huge, 0, "x") == Status::NoMem);

    // request_attributes and request_ntp share an incrementing id sequence.
    CHECK(s.request_attributes(false, false) == Status::InvalidArg);
    CHECK(s.request_attributes(true, false) == Status::Ok);
    CHECK(tr.sent.back().ch == iot::Channel::AttrRequest);
    CHECK(tr.sent.back().json == "{\"id\":\"1\",\"reported\":[\"*\"]}");
    CHECK(s.request_attributes(false, true) == Status::Ok);
    CHECK(tr.sent.back().json == "{\"id\":\"2\",\"desired\":[\"*\"]}");
    CHECK(s.request_attributes(true, true) == Status::Ok);
    CHECK(tr.sent.back().json ==
          "{\"id\":\"3\",\"reported\":[\"*\"],\"desired\":[\"*\"]}");
    CHECK(s.request_ntp(1234, iot::QoS::AtMostOnce) == Status::Ok);
    CHECK(tr.sent.back().ch == iot::Channel::NtpRequest);
    CHECK(tr.sent.back().json == "{\"id\":\"4\",\"deviceSendTime\":1234}");
    CHECK(tr.sent.back().qos == iot::QoS::AtMostOnce);
    CHECK(s.request_ntp(-5) == Status::Ok);
    CHECK(tr.sent.back().json == "{\"id\":\"5\",\"deviceSendTime\":-5}");

    // Send failure propagates from compound uplinks too.
    tr.send_status = Status::Closed;
    CHECK(s.respond_rpc("id", 0, "ok") == Status::Closed);
    CHECK(s.request_attributes(true, false) == Status::Closed);
    CHECK(s.request_ntp(1) == Status::Closed);
}

void test_rpc_registration()
{
    FakeTransport tr;
    FakeStorage st;
    iot::Session s(tr, cfg(), st);

    CHECK(s.register_rpc("", fn<&rpc_echo>()) == Status::InvalidArg);
    const std::string long_method(COGITOR_IOT_RPC_METHOD_MAX + 1, 'm');
    CHECK(s.register_rpc(long_method, fn<&rpc_echo>()) == Status::InvalidArg);
    CHECK(s.register_rpc("ping", iot::Session::RpcHandler{}) == Status::InvalidArg);
    const std::string max_method(COGITOR_IOT_RPC_METHOD_MAX, 'm');
    CHECK(s.register_rpc(max_method, fn<&rpc_echo>()) == Status::Ok);
    CHECK(s.register_rpc(max_method, fn<&rpc_echo>()) == Status::InvalidArg);

    for (int i = 1; i < COGITOR_IOT_MAX_RPC; ++i) {
        const std::string name = "m" + std::to_string(i);
        CHECK(s.register_rpc(name, fn<&rpc_echo>()) == Status::Ok);
    }
    CHECK(s.register_rpc("one-too-many", fn<&rpc_echo>()) == Status::NoMem);
    // Duplicate detection still works when the table is full.
    CHECK(s.register_rpc("m1", fn<&rpc_echo>()) == Status::InvalidArg);
}

void test_incoming_attributes_and_ntp()
{
    FakeTransport tr;
    FakeStorage st;
    SessObs obs;
    g_sess = &obs;
    {
        iot::Session s(tr, cfg(), st);
        s.on_attribute_update = fn<&sess_attr_update>();
        s.on_attribute_response = fn<&sess_attr_response>();
        s.on_ntp_response = fn<&sess_ntp>();
        s.start();

        tr.emit_message(iot::Channel::AttrUpdate, "{\"dp\":1}");
        CHECK_EQ_INT(obs.attr_updates, 1);
        CHECK_EQ_INT(obs.attr_responses, 0);
        CHECK(obs.last_json == "{\"dp\":1}");

        // Attribute response ids: quoted, numeric, negative, whitespace, escaped.
        tr.emit_message(iot::Channel::AttrResponse, "{\"id\":\"req-1\",\"reported\":{}}");
        CHECK_EQ_INT(obs.attr_responses, 1);
        CHECK(obs.last_id == "req-1");
        tr.emit_message(iot::Channel::AttrResponse, "{\"id\":42}");
        CHECK_EQ_INT(obs.attr_responses, 2);
        CHECK(obs.last_id == "42");
        tr.emit_message(iot::Channel::AttrResponse, "{\"id\": -7 }");
        CHECK_EQ_INT(obs.attr_responses, 3);
        CHECK(obs.last_id == "-7");
        tr.emit_message(iot::Channel::AttrResponse, "{\"id\":\"a\\\"b\"}");
        CHECK_EQ_INT(obs.attr_responses, 4);
        CHECK(obs.last_id == "a\"b");
        tr.emit_message(iot::Channel::AttrResponse, "{\"id\":\"\"}");
        CHECK_EQ_INT(obs.attr_responses, 4);

        // Malformed ids are dropped.
        const char* bad[] = {
            "{\"other\":1}",
            "{\"id\":null}",
            "{\"id\":true}",
            "{\"id\":false}",
            "{\"id\":{}}",
            "{\"id\":[]}",
            "{\"id\":\"unterminated}",
            "{\"id\":--1}",
            "{\"id\":-}",
            "{\"id\":1-2}",
            "{\"id\":1.5}",
            "not json",
            "",
        };
        for (const char* json : bad) {
            tr.emit_message(iot::Channel::AttrResponse, json);
        }
        CHECK_EQ_INT(obs.attr_responses, 4);

        // NTP numeric values.
        tr.emit_message(iot::Channel::NtpResponse,
                        "{\"deviceSendTime\":100,\"serverRecvTime\":200,"
                        "\"serverSendTime\":300}");
        CHECK_EQ_INT(obs.ntp_responses, 1);
        CHECK_EQ_INT(obs.ntp.device_send_ms, 100);
        CHECK_EQ_INT(obs.ntp.server_recv_ms, 200);
        CHECK_EQ_INT(obs.ntp.server_send_ms, 300);

        // NTP string values.
        tr.emit_message(iot::Channel::NtpResponse,
                        "{\"deviceSendTime\":\"101\",\"serverRecvTime\":\"201\","
                        "\"serverSendTime\":\"301\"}");
        CHECK_EQ_INT(obs.ntp_responses, 2);
        CHECK_EQ_INT(obs.ntp.device_send_ms, 101);
        CHECK_EQ_INT(obs.ntp.server_recv_ms, 201);
        CHECK_EQ_INT(obs.ntp.server_send_ms, 301);

        // serverTime fallback fills both server times.
        tr.emit_message(iot::Channel::NtpResponse,
                        "{\"deviceSendTime\":1,\"serverTime\":5000}");
        CHECK_EQ_INT(obs.ntp_responses, 3);
        CHECK_EQ_INT(obs.ntp.device_send_ms, 1);
        CHECK_EQ_INT(obs.ntp.server_recv_ms, 5000);
        CHECK_EQ_INT(obs.ntp.server_send_ms, 5000);

        // serverTime fills only missing serverSendTime when recv is present.
        tr.emit_message(iot::Channel::NtpResponse,
                        "{\"serverRecvTime\":200,\"serverTime\":5000}");
        CHECK_EQ_INT(obs.ntp_responses, 4);
        CHECK_EQ_INT(obs.ntp.server_recv_ms, 200);
        CHECK_EQ_INT(obs.ntp.server_send_ms, 5000);

        // Existing serverSendTime wins over serverTime.
        tr.emit_message(iot::Channel::NtpResponse,
                        "{\"serverSendTime\":300,\"serverTime\":5000}");
        CHECK_EQ_INT(obs.ntp_responses, 5);
        CHECK_EQ_INT(obs.ntp.server_recv_ms, 0);
        CHECK_EQ_INT(obs.ntp.server_send_ms, 300);

        // Missing/garbage fields yield zeros but still notify.
        tr.emit_message(iot::Channel::NtpResponse, "{}");
        CHECK_EQ_INT(obs.ntp_responses, 6);
        CHECK_EQ_INT(obs.ntp.device_send_ms, 0);
        CHECK_EQ_INT(obs.ntp.server_recv_ms, 0);
        CHECK_EQ_INT(obs.ntp.server_send_ms, 0);
        tr.emit_message(iot::Channel::NtpResponse, "not json");
        CHECK_EQ_INT(obs.ntp_responses, 7);

        // Uplink-only channels are ignored on downlink.
        tr.emit_message(iot::Channel::Telemetry, "{}");
        CHECK_EQ_INT(obs.attr_updates, 1);
        CHECK_EQ_INT(obs.attr_responses, 4);
        CHECK_EQ_INT(obs.ntp_responses, 7);
    }
    g_sess = nullptr;
}

void test_incoming_rpc()
{
    FakeTransport tr;
    FakeStorage st;
    SessObs obs;
    g_sess = &obs;
    {
        iot::Session s(tr, cfg(), st);
        CHECK(s.register_rpc("echo", fn<&rpc_echo>()) == Status::Ok);
        CHECK(s.register_rpc("fail", fn<&rpc_fail>()) == Status::Ok);
        CHECK(s.register_rpc("nodata", fn<&rpc_nodata>()) == Status::Ok);
        CHECK(s.register_rpc("open", fn<&rpc_open>()) == Status::Ok);
        CHECK(s.register_rpc("overflow", fn<&rpc_overflow>()) == Status::Ok);
        s.start();

        // Normal dispatch with params and response data.
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\":\"r1\",\"method\":\"echo\",\"params\":{\"a\":1}}");
        CHECK_EQ_INT(obs.handler_calls, 1);
        CHECK(obs.last_params == "{\"a\":1}");
        CHECK_EQ_INT(tr.sent.size(), 1);
        CHECK(tr.sent.back().ch == iot::Channel::RpcResponse);
        CHECK(tr.sent.back().json == expected_rpc("r1", 0, "ok", "{\"echo\":1}"));

        // Numeric id and params with surrounding whitespace.
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\": 42 , \"method\":\"echo\",\"params\": {\"b\":2} }");
        CHECK_EQ_INT(obs.handler_calls, 2);
        CHECK(obs.last_params == "{\"b\":2}");
        CHECK(tr.sent.back().json == expected_rpc("42", 0, "ok", "{\"echo\":1}"));

        // Absent and null params default to {}.
        tr.emit_message(iot::Channel::RpcRequest, "{\"id\":\"r2\",\"method\":\"echo\"}");
        CHECK_EQ_INT(obs.handler_calls, 3);
        CHECK(obs.last_params == "{}");
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\":\"r3\",\"method\":\"echo\",\"params\":null}");
        CHECK_EQ_INT(obs.handler_calls, 4);
        CHECK(obs.last_params == "{}");

        // Non-zero handler code and data.
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\":\"r4\",\"method\":\"fail\",\"params\":{}}");
        CHECK(tr.sent.back().json == expected_rpc("r4", 7, "error", "\"detail\""));

        // Handler returning data must still produce a response.
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\":\"r5\",\"method\":\"nodata\",\"params\":{}}");
        CHECK(tr.sent.back().json == expected_rpc("r5", 3, "error"));

        // Unknown method -> 404.
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\":\"u1\",\"method\":\"missing\",\"params\":{}}");
        CHECK(tr.sent.back().json == expected_rpc("u1", 404, "unknown method"));

        // Params too large -> 400, handler is not invoked.
        std::string big = "{\"id\":\"p1\",\"method\":\"echo\",\"params\":\"";
        big.append(COGITOR_IOT_RPC_PARAMS_MAX + 1, 'x');
        big += "\"}";
        const int calls_before = obs.handler_calls;
        tr.emit_message(iot::Channel::RpcRequest, big);
        CHECK_EQ_INT(obs.handler_calls, calls_before);
        CHECK(tr.sent.back().json == expected_rpc("p1", 400, "params too large"));

        // Handler leaves container open -> 500 invalid response.
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\":\"b1\",\"method\":\"open\",\"params\":{}}");
        CHECK(tr.sent.back().json == expected_rpc("b1", 500, "invalid response"));

        // Handler overflows response buffer -> 500 response too large.
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\":\"b2\",\"method\":\"overflow\",\"params\":{}}");
        CHECK(tr.sent.back().json == expected_rpc("b2", 500, "response too large"));

        // Malformed requests are dropped without responses.
        const size_t sent_before = tr.sent.size();
        CHECK_EQ_INT(obs.handler_calls, calls_before);
        const char* bad[] = {
            "{\"method\":\"echo\"}",
            "{\"id\":\"x\"}",
            "{\"id\":null,\"method\":\"echo\"}",
            "{\"id\":\"\",\"method\":\"echo\"}",
            "{\"id\":{},\"method\":\"echo\"}",
            "{\"id\":\"x\",\"method\":\"\"}",
            "{\"id\":\"x\",\"method\":7}",
            "{\"id\":\"x\",\"method\":\"unterminated}",
            "{\"id\":\"x\",\"method\":\"too-long-method-name-0123456789ABCD\"}",
            "not json",
        };
        for (const char* json : bad) {
            tr.emit_message(iot::Channel::RpcRequest, json);
        }
        CHECK_EQ_INT(tr.sent.size(), sent_before);
        CHECK_EQ_INT(obs.handler_calls, calls_before);

        // Response send failure is swallowed in the callback path.
        tr.send_status = Status::Closed;
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\":\"r9\",\"method\":\"echo\",\"params\":{}}");
        CHECK_EQ_INT(obs.handler_calls, calls_before + 1);

        // Built-in catalog lists handlers in registration order, alias included.
        tr.send_status = Status::Ok;
        const std::string catalog =
            "[{\"method\":\"echo\"},{\"method\":\"fail\"},{\"method\":\"nodata\"},"
            "{\"method\":\"open\"},{\"method\":\"overflow\"}]";
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\":\"c1\",\"method\":\"rpc-list\",\"params\":{}}");
        CHECK(tr.sent.back().json == expected_rpc("c1", 0, "ok", catalog));
        tr.emit_message(iot::Channel::RpcRequest, "{\"id\":\"c2\",\"method\":\"rpc_list\"}");
        CHECK(tr.sent.back().json == expected_rpc("c2", 0, "ok", catalog));
        CHECK_EQ_INT(obs.handler_calls, calls_before + 1);

        // An app handler registered under the reserved name takes over the channel.
        CHECK(s.register_rpc("rpc-list", fn<&rpc_echo>()) == Status::Ok);
        tr.emit_message(iot::Channel::RpcRequest,
                        "{\"id\":\"c3\",\"method\":\"rpc-list\",\"params\":{\"z\":1}}");
        CHECK(tr.sent.back().json == expected_rpc("c3", 0, "ok", "{\"echo\":1}"));
        CHECK_EQ_INT(obs.handler_calls, calls_before + 2);
    }
    g_sess = nullptr;
}

void test_rpc_catalog()
{
    FakeTransport tr;
    FakeStorage st;
    {
        iot::Session s(tr, cfg(), st);
        s.start();
        tr.emit_message(iot::Channel::RpcRequest, "{\"id\":\"e1\",\"method\":\"rpc-list\"}");
        CHECK_EQ_INT(tr.sent.size(), 1);
        CHECK(tr.sent.back().json == expected_rpc("e1", 0, "ok", "[]"));
    }
    {
        FakeTransport tr_full;
        FakeStorage st_full;
        iot::Session s(tr_full, cfg(), st_full);
        std::string expected = "[";
        for (int i = 0; i < COGITOR_IOT_MAX_RPC; ++i) {
            const std::string name = i + 1 == COGITOR_IOT_MAX_RPC
                                         ? std::string(COGITOR_IOT_RPC_METHOD_MAX, 'm')
                                         : "m" + std::to_string(i);
            CHECK(s.register_rpc(name, fn<&rpc_nodata>()) == Status::Ok);
            if (i > 0) {
                expected += ",";
            }
            expected += "{\"method\":\"" + name + "\"}";
        }
        expected += "]";
        s.start();
        tr_full.emit_message(iot::Channel::RpcRequest, "{\"id\":\"f1\",\"method\":\"rpc-list\"}");
        CHECK_EQ_INT(tr_full.sent.size(), 1);
        CHECK(tr_full.sent.back().json == expected_rpc("f1", 0, "ok", expected));
    }
}

void test_ota()
{
    FakeTransport tr;
    FakeStorage st;
    SessObs obs;
    g_sess = &obs;
    {
        iot::Session s(tr, cfg(), st);
        s.on_ota_update = fn<&sess_ota_update>();
        s.on_ota_cancel = fn<&sess_ota_cancel>();
        s.start();

        // Downlink OTA channels reach the callbacks unchanged; other downlink
        // channels do not.
        tr.emit_message(iot::Channel::OtaUpdate,
                        "{\"version\":\"2\",\"url\":\"http://h/f\"}");
        CHECK_EQ_INT(obs.ota_updates, 1);
        CHECK(obs.last_ota == "{\"version\":\"2\",\"url\":\"http://h/f\"}");
        tr.emit_message(iot::Channel::OtaCancel, "{\"module\":\"main\"}");
        CHECK_EQ_INT(obs.ota_cancels, 1);
        CHECK(obs.last_ota == "{\"module\":\"main\"}");
        tr.emit_message(iot::Channel::OtaProgress, "{}");
        tr.emit_message(iot::Channel::OtaVersion, "{}");
        tr.emit_message(iot::Channel::Telemetry, "{}");
        CHECK_EQ_INT(obs.ota_updates, 1);
        CHECK_EQ_INT(obs.ota_cancels, 1);

        // ota_version JSON and validation.
        CHECK(s.ota_version("2.2.0") == Status::Ok);
        CHECK(tr.sent.back().ch == iot::Channel::OtaVersion);
        CHECK(tr.sent.back().json == "{\"version\":\"2.2.0\",\"module\":\"main\"}");
        CHECK(tr.sent.back().qos == iot::QoS::AtLeastOnce);
        CHECK(s.ota_version("2.3.0", "aux", iot::QoS::AtMostOnce) == Status::Ok);
        CHECK(tr.sent.back().json == "{\"version\":\"2.3.0\",\"module\":\"aux\"}");
        CHECK(tr.sent.back().qos == iot::QoS::AtMostOnce);
        CHECK(s.ota_version("a\"b") == Status::Ok);
        CHECK(tr.sent.back().json == "{\"version\":\"a\\\"b\",\"module\":\"main\"}");
        CHECK(s.ota_version("", "main") == Status::InvalidArg);
        CHECK(s.ota_version("1", "") == Status::InvalidArg);

        // ota_query JSON and validation.
        CHECK(s.ota_query() == Status::Ok);
        CHECK(tr.sent.back().ch == iot::Channel::OtaQuery);
        CHECK(tr.sent.back().json == "{\"module\":\"main\"}");
        CHECK(s.ota_query("aux") == Status::Ok);
        CHECK(tr.sent.back().json == "{\"module\":\"aux\"}");
        CHECK(s.ota_query("main", "2.2.0") == Status::Ok);
        CHECK(tr.sent.back().json == "{\"module\":\"main\",\"version\":\"2.2.0\"}");
        CHECK(s.ota_query("main", "", iot::QoS::AtMostOnce) == Status::Ok);
        CHECK(tr.sent.back().json == "{\"module\":\"main\"}");
        CHECK(tr.sent.back().qos == iot::QoS::AtMostOnce);
        CHECK(s.ota_query("") == Status::InvalidArg);

        // ota_progress JSON, boundaries and validation.
        CHECK(s.ota_progress("main", 0) == Status::Ok);
        CHECK(tr.sent.back().ch == iot::Channel::OtaProgress);
        CHECK(tr.sent.back().json == "{\"module\":\"main\",\"step\":0,\"desc\":\"\"}");
        CHECK(tr.sent.back().qos == iot::QoS::AtLeastOnce);
        CHECK(s.ota_progress("aux", 50, "Downloading firmware") == Status::Ok);
        CHECK(tr.sent.back().json ==
              "{\"module\":\"aux\",\"step\":50,\"desc\":\"Downloading firmware\"}");
        CHECK(s.ota_progress("main", 101, "done", iot::QoS::AtMostOnce) == Status::Ok);
        CHECK(tr.sent.back().qos == iot::QoS::AtMostOnce);
        CHECK(s.ota_progress("main", -1, "fail") == Status::Ok);
        CHECK(s.ota_progress("main", -4, "cancelled") == Status::Ok);
        CHECK(s.ota_progress("main", 102, "x") == Status::InvalidArg);
        CHECK(s.ota_progress("main", -5, "x") == Status::InvalidArg);
        CHECK(s.ota_progress("", 0, "x") == Status::InvalidArg);
        CHECK(s.ota_progress("main", 1, "tab\t\"q\"") == Status::Ok);
        CHECK(tr.sent.back().json ==
              "{\"module\":\"main\",\"step\":1,\"desc\":\"tab\\t\\\"q\\\"\"}");

        // Buffer limits and send failures propagate.
        const std::string huge(COGITOR_IOT_JSON_BUF, 'x');
        CHECK(s.ota_version(huge) == Status::NoMem);
        CHECK(s.ota_query(huge) == Status::NoMem);
        CHECK(s.ota_progress(huge, 0) == Status::NoMem);
        const std::string huge_desc(COGITOR_IOT_JSON_BUF, 'd');
        CHECK(s.ota_progress("main", 0, huge_desc) == Status::NoMem);
        const size_t before = tr.sent.size();
        tr.send_status = Status::Busy;
        CHECK(s.ota_version("1") == Status::Busy);
        CHECK(s.ota_query() == Status::Busy);
        CHECK(s.ota_progress("main", 0) == Status::Busy);
        CHECK_EQ_INT(tr.sent.size(), before);
        tr.send_status = Status::Ok;
    }

    // Missing callbacks are ignored safely.
    g_sess = nullptr;
    {
        FakeTransport ft;
        FakeStorage fs;
        iot::Session s(ft, cfg(), fs);
        s.start();
        ft.emit_message(iot::Channel::OtaUpdate, "{\"version\":\"1\"}");
        ft.emit_message(iot::Channel::OtaCancel, "{}");
        CHECK_EQ_INT(ft.sent.size(), 0);
    }
}

} // namespace

void session()
{
    test_lifecycle();
    test_uplink();
    test_rpc_registration();
    test_incoming_attributes_and_ntp();
    test_incoming_rpc();
    test_rpc_catalog();
    test_ota();
}

} // namespace tests
