#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "cogitor/app/iot_service.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/extensions/extension_service.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/iot/session.hpp"
#include "harness.hpp"

namespace tests {

namespace {

using namespace cogitor;

struct FakeTransport final : iot::Transport {
    const char* name() const noexcept override { return "fake"; }

    struct Sent {
        iot::Channel ch = iot::Channel::Telemetry;
        std::string json;
    };
    bool connected_ = false;
    std::vector<Sent> sent;

    Status start() override
    {
        if (!connected_) {
            connected_ = true;
            if (on_connected) {
                on_connected();
            }
        }
        return Status::Ok;
    }

    void stop() noexcept override
    {
        if (connected_) {
            connected_ = false;
            if (on_disconnected) {
                on_disconnected();
            }
        }
    }

    bool connected() const noexcept override { return connected_; }

    Status send(iot::Channel ch, std::string_view json, iot::QoS, bool) override
    {
        if (!connected_) {
            return Status::Closed;
        }
        sent.push_back(Sent{ch, std::string(json)});
        return Status::Ok;
    }

    void emit_rpc(std::string_view json)
    {
        if (on_message) {
            on_message(iot::Channel::RpcRequest, json);
        }
    }

    void emit_attr(std::string_view json)
    {
        if (on_message) {
            on_message(iot::Channel::AttrUpdate, json);
        }
    }
};

struct TestStorage final : hal::Storage {
    Result<size_t> get(std::string_view, std::span<uint8_t>) override
    {
        return Status::NotFound;
    }
    Status set(std::string_view, std::span<const uint8_t>) override
    {
        return Status::Ok;
    }
    Status erase(std::string_view) override { return Status::Ok; }
    Status commit() override { return Status::Ok; }
};

struct ExtensionModel {
    bool running = true;
    std::string config = R"({"effect":"off","brightness":32})";
    int start_calls = 0;
    int stop_calls = 0;
    bool start_ok = true;
    bool stop_ok = true;
    Status set_status = Status::Ok;
};

const char* manifest_cb(void*) noexcept
{
    return R"({"kind":"builtin","title":"Demo","properties":[{"key":"effect","type":"enum","values":["off","blink"],"default":"off"}]})";
}

bool write_config_cb(void* ctx, JsonWriter& w) noexcept
{
    const auto* m = static_cast<const ExtensionModel*>(ctx);
    return w.raw(m->config);
}

Status set_config_cb(void* ctx, std::string_view json) noexcept
{
    auto* m = static_cast<ExtensionModel*>(ctx);
    if (m->set_status != Status::Ok) {
        return m->set_status;
    }
    if (json.empty() || json.front() != '{') {
        return Status::ParseError;
    }
    m->config = std::string(json);
    return Status::Ok;
}

bool start_cb(void* ctx) noexcept
{
    auto* m = static_cast<ExtensionModel*>(ctx);
    ++m->start_calls;
    if (!m->start_ok) {
        return false;
    }
    m->running = true;
    return true;
}

bool stop_cb(void* ctx) noexcept
{
    auto* m = static_cast<ExtensionModel*>(ctx);
    ++m->stop_calls;
    if (!m->stop_ok) {
        return false;
    }
    m->running = false;
    return true;
}

bool running_cb(void* ctx) noexcept
{
    return static_cast<const ExtensionModel*>(ctx)->running;
}

extensions::ExtensionDef make_def(ExtensionModel& model, const char* name,
                                  const char* depends_on = nullptr)
{
    extensions::ExtensionDef d{};
    d.name = name;
    d.version = "1.2.3";
    d.depends_on = depends_on;
    d.ram = 1234;
    d.ops.ctx = &model;
    d.ops.manifest_json = &manifest_cb;
    d.ops.write_config = &write_config_cb;
    d.ops.set_config = &set_config_cb;
    d.ops.start = &start_cb;
    d.ops.stop = &stop_cb;
    d.ops.running = &running_cb;
    return d;
}

struct RpcResult {
    std::string raw;
    int code = -7777;
    std::string data;
};

int response_code(std::string_view json)
{
    JsonReader rd(json);
    std::string_view raw;
    int64_t value = 0;
    if (!rd.find("code", raw) || !JsonReader::as_i64(raw, value)) {
        return -7777;
    }
    return static_cast<int>(value);
}

std::string response_data(std::string_view json)
{
    JsonReader rd(json);
    std::string_view raw;
    if (!rd.find("data", raw)) {
        return {};
    }
    return std::string(raw);
}

RpcResult call(FakeTransport& tr, std::string_view id, std::string_view params)
{
    std::string req = "{\"id\":\"";
    req.append(id);
    req += "\",\"method\":\"extension\",\"params\":";
    req.append(params);
    req += "}";
    const size_t before = tr.sent.size();
    tr.emit_rpc(req);
    RpcResult r{};
    if (tr.sent.size() != before + 1u) {
        ++test::g_checks;
        test::fail(__FILE__, __LINE__, "rpc response count");
        return r;
    }
    const FakeTransport::Sent& s = tr.sent.back();
    ++test::g_checks;
    if (s.ch != iot::Channel::RpcResponse) {
        test::fail(__FILE__, __LINE__, "rpc response channel");
    }
    r.raw = s.json;
    r.code = response_code(r.raw);
    r.data = response_data(r.raw);
    return r;
}

bool contains(std::string_view hay, std::string_view needle)
{
    return hay.find(needle) != std::string_view::npos;
}

void test_registration()
{
    FakeTransport tr;
    TestStorage storage;
    iot::DeviceConfig cfg{};
    cfg.host = "broker.test";
    cfg.port = 1883;
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "token";
    iot::Session session(tr, cfg, storage);

    ExtensionModel model;
    ExtensionModel led_model;
    extensions::ExtensionService ext(session);

    extensions::ExtensionDef bad{};
    bad.name = "Bad Name";
    CHECK(ext.add(bad) == Status::InvalidArg);
    bad.name = "";
    CHECK(ext.add(bad) == Status::InvalidArg);
    bad.name = "this-name-is-way-too-long";
    CHECK(ext.add(bad) == Status::InvalidArg);

    CHECK(ext.add(make_def(model, "garland", "led")) == Status::Ok);
    CHECK(ext.add(make_def(led_model, "led")) == Status::Ok);
    CHECK(ext.add(make_def(model, "garland")) == Status::AlreadyExists);
    CHECK_EQ_INT(ext.count(), 2);

    static const char* const extra_names[] = {"x2", "x3", "x4", "x5", "x6", "x7"};
    ExtensionModel extra_model;
    for (const char* extra : extra_names) {
        CHECK(ext.add(make_def(extra_model, extra)) == Status::Ok);
    }
    CHECK(ext.add(make_def(model, "overflow")) == Status::NoMem);
    CHECK(ext.start());
}

void test_rpc_and_reporting()
{
    FakeTransport tr;
    TestStorage storage;
    iot::DeviceConfig cfg{};
    cfg.host = "broker.test";
    cfg.port = 1883;
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "token";
    iot::Session session(tr, cfg, storage);

    ExtensionModel garland_model;
    ExtensionModel led_model;
    extensions::ExtensionService ext(session);

    CHECK(ext.add(make_def(garland_model, "garland", "led")) == Status::Ok);
    CHECK(ext.add(make_def(led_model, "led")) == Status::Ok);
    CHECK(ext.start());
    CHECK(ext.start());
    ext.on_online();  // offline: no report
    CHECK_EQ_INT(tr.sent.size(), 0);
    CHECK(session.start() == Status::Ok);
    CHECK(session.online());

    // list
    RpcResult r = call(tr, "1", R"({"action":"list"})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(contains(r.data, R"("extensions":[)"));
    CHECK(contains(r.data, R"("name":"garland","kind":"builtin","role":"normal","state":"running","ram":1234,"refs":0,"version":"1.2.3","canStart":true,"canStop":true,"dependsOn":"led")"));
    CHECK(contains(r.data, R"("name":"led","kind":"builtin","role":"normal","state":"running","ram":1234,"refs":1,"version":"1.2.3","canStart":true,"canStop":true)"));

    // info
    r = call(tr, "2", R"({"action":"info","name":"garland"})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(contains(r.data, R"("name":"garland")"));
    CHECK(contains(r.data, R"("dependsOn":"led")"));
    // info shares the list card fields, so the lifecycle flags arrive here too.
    CHECK(contains(r.data, R"("canStart":true,"canStop":true)"));
    CHECK(contains(r.data, R"("manifest":{"kind":"builtin","title":"Demo")"));
    CHECK(contains(r.data, R"("config":{"effect":"off","brightness":32})"));
    CHECK(contains(r.data, R"("state":"running")"));

    // config-get
    r = call(tr, "3", R"({"action":"config-get","name":"garland"})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(r.data == R"({"effect":"off","brightness":32})");

    // config-set with nested object
    r = call(tr, "4", R"({"action":"config-set","name":"garland","config":{"effect":"blink","strips":[{"gpio":16,"length":8}]}})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(garland_model.config == R"({"effect":"blink","strips":[{"gpio":16,"length":8}]})");
    r = call(tr, "5", R"({"action":"config-get","name":"garland"})");
    CHECK(r.data == R"({"effect":"blink","strips":[{"gpio":16,"length":8}]})");

    // config validation/errors
    garland_model.set_status = Status::ParseError;
    r = call(tr, "6", R"({"action":"config-set","name":"garland","config":{"effect":"x"}})");
    CHECK_EQ_INT(r.code, 400);
    garland_model.set_status = Status::Ok;
    r = call(tr, "7", R"({"action":"config-set","name":"garland"})");
    CHECK_EQ_INT(r.code, 400);
    r = call(tr, "8", R"({"action":"config-set","name":"garland","config":null})");
    CHECK_EQ_INT(r.code, 400);
    r = call(tr, "9", R"({"action":"config-get","name":"missing"})");
    CHECK_EQ_INT(r.code, 404);
    r = call(tr, "10", R"({"action":"bogus","name":"garland"})");
    CHECK_EQ_INT(r.code, 404);
    r = call(tr, "11", R"({"action":"start"})");
    CHECK_EQ_INT(r.code, 400);
    r = call(tr, "12", R"({"action":"config-set","name":"garland","config":{"x":"})");
    CHECK_EQ_INT(r.code, 400);

    // Dynamic extensions need a package store this image does not have. That is a different
    // answer from "no such name", and the console should not read it as a typo.
    r = call(tr, "13", R"({"action":"install-begin","name":"lua"})");
    CHECK_EQ_INT(r.code, 501);
    r = call(tr, "14", R"({"action":"source-get","name":"lua"})");
    CHECK_EQ_INT(r.code, 501);
    r = call(tr, "15", R"({"action":"remove","name":"lua"})");
    CHECK_EQ_INT(r.code, 501);
    r = call(tr, "16", R"({"action":"create"})");
    CHECK_EQ_INT(r.code, 501);

    // start/stop/restart lifecycle
    CHECK(led_model.running);
    r = call(tr, "13", R"({"action":"stop","name":"led"})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(!led_model.running);
    CHECK_EQ_INT(led_model.stop_calls, 1);
    r = call(tr, "14", R"({"action":"info","name":"led"})");
    CHECK(contains(r.data, R"("state":"stopped")"));
    r = call(tr, "15", R"({"action":"start","name":"led"})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(led_model.running);
    CHECK_EQ_INT(led_model.start_calls, 1);
    r = call(tr, "16", R"({"action":"restart","name":"led"})");
    CHECK_EQ_INT(r.code, 0);
    CHECK_EQ_INT(led_model.stop_calls, 2);
    CHECK_EQ_INT(led_model.start_calls, 2);
    led_model.stop_ok = false;
    r = call(tr, "17", R"({"action":"stop","name":"led"})");
    CHECK_EQ_INT(r.code, 500);
    led_model.stop_ok = true;
    led_model.start_ok = false;
    led_model.running = false;
    r = call(tr, "18", R"({"action":"start","name":"led"})");
    CHECK_EQ_INT(r.code, 500);
    led_model.start_ok = true;

    // transport.set and status
    r = call(tr, "19", R"({"action":"transport.set","transport":"mqtt"})");
    CHECK_EQ_INT(r.code, 400);  // no active transport configured
    r = call(tr, "20", R"({"action":"status"})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(contains(r.data, R"({"apps":{"garland":"running","led":"stopped"}})"));

    // Attribute report produced on connect
    const char* available[] = {"mqtt", "coap", nullptr};
    extensions::ExtensionServiceOptions opts{};
    opts.active_transport = "mqtt";
    opts.available_transports = available;
    garland_model.running = false;
    {
        FakeTransport tr2;
        iot::Session session2(tr2, cfg, storage);
        extensions::ExtensionService ext2(session2, opts);
        CHECK(ext2.add(make_def(garland_model, "garland", "led")) == Status::Ok);
        CHECK(ext2.start());
        CHECK(session2.start() == Status::Ok);
        CHECK(session2.online());
        CHECK(ext2.report_attributes());
        FakeTransport::Sent report{};
        for (const auto& s : tr2.sent) {
            if (s.ch == iot::Channel::AttrReport) {
                report = s;
            }
        }
        CHECK(!report.json.empty());
        CHECK(contains(report.json, R"("features":["extensions","rpc"])"));
        CHECK(contains(report.json, R"("transport":{"active":"mqtt","available":["mqtt","coap"]})"));
        CHECK(contains(report.json, R"("apps":{"garland":{"kind":"builtin","role":"normal","state":"stopped","version":"1.2.3","ram":1234,"canStart":true,"canStop":true}})"));
        ext2.on_online();
        CHECK(!tr2.sent.empty());
        CHECK(tr2.sent.back().ch == iot::Channel::AttrReport);
        CHECK(contains(tr2.sent.back().json, R"("apps":{)"));
    }
}

void test_extension_failures()
{
    FakeTransport tr;
    TestStorage storage;
    iot::DeviceConfig cfg{};
    cfg.host = "broker.test";
    cfg.port = 1883;
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "token";
    iot::Session session(tr, cfg, storage);
    ExtensionModel model;
    extensions::ExtensionService ext(session);
    CHECK(ext.add(make_def(model, "demo")) == Status::Ok);
    CHECK(ext.start());
    CHECK(session.start() == Status::Ok);

    // Oversize config is rejected before reaching the callback.
    std::string big = R"({"a":")";
    big.append(extensions::ExtensionService::kMaxConfigBytes + 1, 'x');
    big += R"("})";
    std::string params = R"({"action":"config-set","name":"demo","config":)";
    params += big;
    params += "}";
    RpcResult r = call(tr, "1", params);
    CHECK_EQ_INT(r.code, 400);
    CHECK(model.config == R"({"effect":"off","brightness":32})");

    // Unsupported config callback.
    ExtensionModel bare;
    extensions::ExtensionDef no_cfg{};
    no_cfg.name = "bare";
    no_cfg.ops.running = &running_cb;
    no_cfg.ops.ctx = &bare;
    CHECK(ext.add(no_cfg) == Status::Ok);
    r = call(tr, "2", R"({"action":"config-get","name":"bare"})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(r.data == "{}");
}

size_t report_count(FakeTransport& tr)
{
    size_t n = 0;
    for (const FakeTransport::Sent& s : tr.sent) {
        if (s.ch == iot::Channel::AttrReport) {
            ++n;
        }
    }
    return n;
}

std::string last_report(FakeTransport& tr)
{
    std::string out;
    for (const FakeTransport::Sent& s : tr.sent) {
        if (s.ch == iot::Channel::AttrReport) {
            out = s.json;
        }
    }
    return out;
}

void test_desired_attributes()
{
    FakeTransport tr;
    TestStorage storage;
    iot::DeviceConfig cfg{};
    cfg.host = "broker.test";
    cfg.port = 1883;
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "token";
    iot::Session session(tr, cfg, storage);

    ExtensionModel garland_model;
    ExtensionModel led_model;
    ExtensionModel bare_model;
    extensions::ExtensionService ext(session);
    extensions::ExtensionDef bare{};
    bare.name = "bare";
    bare.ops.ctx = &bare_model;
    bare.ops.running = &running_cb;
    CHECK(ext.add(make_def(garland_model, "garland")) == Status::Ok);
    CHECK(ext.add(make_def(led_model, "led")) == Status::Ok);
    CHECK(ext.add(bare) == Status::Ok);
    CHECK(ext.start());
    session.on_attribute_update =
        bind<&extensions::ExtensionService::on_attribute_update>(&ext);
    CHECK(session.start() == Status::Ok);
    CHECK(garland_model.config == R"({"effect":"off","brightness":32})");

    // Keys that name no writable extension stay with their owners.
    tr.sent.clear();
    tr.emit_attr(R"({"fwVersion":"1.2.0","logLevel":2})");
    CHECK_EQ_INT(report_count(tr), 0);
    tr.emit_attr(R"({"garland":null,"led":null})");
    CHECK_EQ_INT(report_count(tr), 0);
    CHECK(led_model.config == R"({"effect":"off","brightness":32})");
    tr.emit_attr(R"({"bare":{"x":1}})");
    CHECK_EQ_INT(report_count(tr), 0);

    // A writable extension gets exactly its own value token and the resulting
    // config is reported back; untouched extensions stay out of the report.
    tr.emit_attr(R"({"garland":{"effect":"chase"},"logLevel":2})");
    CHECK(garland_model.config == R"({"effect":"chase"})");
    CHECK_EQ_INT(report_count(tr), 1);
    CHECK(last_report(tr) == R"({"garland":{"effect":"chase"}})");

    // Several extensions in one desired update share a single report.
    tr.emit_attr(R"({"garland":{"effect":"blink"},"led":{"brightness":64}})");
    CHECK(led_model.config == R"({"brightness":64})");
    CHECK_EQ_INT(report_count(tr), 2);
    CHECK(last_report(tr) ==
          R"({"garland":{"effect":"blink"},"led":{"brightness":64}})");

    // A rejected write reports the config that is actually running, so the
    // platform keeps desired and reported apart.
    garland_model.set_status = Status::InvalidArg;
    tr.emit_attr(R"({"garland":{"effect":"sparkler"}})");
    CHECK(garland_model.config == R"({"effect":"blink"})");
    CHECK_EQ_INT(report_count(tr), 3);
    CHECK(last_report(tr) == R"({"garland":{"effect":"blink"}})");
    garland_model.set_status = Status::Ok;

    // Oversize values never reach the extension, but the drift is reported.
    std::string big = R"({"garland":{"a":")";
    big.append(extensions::ExtensionService::kMaxConfigBytes + 1, 'x');
    big += R"("}})";
    tr.emit_attr(big);
    CHECK(garland_model.config == R"({"effect":"blink"})");
    CHECK_EQ_INT(report_count(tr), 4);
    CHECK(last_report(tr) == R"({"garland":{"effect":"blink"}})");

    // Malformed desired payloads never reach the extensions.
    tr.sent.clear();
    tr.emit_attr(R"("garland")");
    tr.emit_attr("{}");
    tr.emit_attr("");
    CHECK_EQ_INT(tr.sent.size(), 0);
    CHECK(garland_model.config == R"({"effect":"blink"})");

    // Transport down: the desired state is still applied, nothing is queued.
    tr.sent.clear();
    tr.stop();
    CHECK(!session.online());
    tr.emit_attr(R"({"garland":{"effect":"off"}})");
    CHECK(garland_model.config == R"({"effect":"off"})");
    CHECK_EQ_INT(tr.sent.size(), 0);
}

/// The session card the console drives: IotService describes itself as the builtin `iot` extension,
/// so `config-set` moves the log gate and its floor and the card reads back through list, info,
/// config-get and the reported apps map.
void test_iot_extension_card()
{
    FakeTransport tr;
    TestStorage storage;
    iot::DeviceConfig cfg{};
    cfg.host = "broker.test";
    cfg.port = 1883;
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "token";
    iot::Session session(tr, cfg, storage);
    Loop loop(Loop::Hooks{});
    app::IotServiceOptions iot_opts{};
    iot_opts.logs_enabled = true;
    app::IotService iot_svc(session, loop, iot_opts);

    extensions::ExtensionService ext(session);
    CHECK(ext.add(iot_svc.iot_extension()) == Status::Ok);
    CHECK(ext.start());
    CHECK(session.start() == Status::Ok);
    CHECK(iot_svc.start());

    RpcResult r = call(tr, "1", R"({"action":"list"})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(contains(r.data, "\"name\":\"iot\""));
    CHECK(contains(r.data, "\"state\":\"running\""));
    // The session card can be brought back but never taken down: the console reads this instead
    // of guessing from the card's name.
    CHECK(contains(r.data, "\"canStart\":true,\"canStop\":false"));

    r = call(tr, "2", R"({"action":"info","name":"iot"})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(contains(r.data, "\"title\":\"IoT connectivity\""));
    CHECK(contains(r.data, "\"key\":\"logs\""));
    CHECK(contains(r.data, "\"key\":\"level\""));
    CHECK(contains(r.data, "\"config\":{\"logs\":true,\"level\":\"info\",\"sync\":false}"));

    r = call(tr, "3",
             R"({"action":"config-set","name":"iot","config":{"level":"warn"}})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(iot_svc.log_level() == app::kLogWarn);
    r = call(tr, "4", R"({"action":"config-get","name":"iot"})");
    CHECK(r.data == R"({"logs":true,"level":"warn","sync":false})");

    // A word outside the ladder is refused instead of guessed at.
    r = call(tr, "5",
             R"({"action":"config-set","name":"iot","config":{"level":"verbose"}})");
    CHECK_EQ_INT(r.code, 400);
    CHECK(iot_svc.log_level() == app::kLogWarn);

    // The checkbox closes the upload; the card itself stays running, because the session is up.
    r = call(tr, "6", R"({"action":"config-set","name":"iot","config":{"logs":false}})");
    CHECK_EQ_INT(r.code, 0);
    CHECK(!iot_svc.logs_enabled());
    r = call(tr, "7", R"({"action":"status"})");
    CHECK(contains(r.data, "\"iot\":\"running\""));

    // The core card cannot be stopped from the console, and the firmware does not pretend it can.
    r = call(tr, "8", R"({"action":"stop","name":"iot"})");
    CHECK_EQ_INT(r.code, 500);
    r = call(tr, "9", R"({"action":"start","name":"iot"})");
    CHECK_EQ_INT(r.code, 0);

    CHECK(ext.report_attributes());
    CHECK(contains(last_report(tr), "\"iot\":{\"kind\":\"builtin\",\"role\":\"core\",\"state\":\"running\",\"version\":\"1.0.0\",\"ram\":0,\"canStart\":true,\"canStop\":false}"));
}

} // namespace

void extensions()
{
    test_registration();
    test_rpc_and_reporting();
    test_desired_attributes();
    test_iot_extension_card();
    test_extension_failures();
}

} // namespace tests
