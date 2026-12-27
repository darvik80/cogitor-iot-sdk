#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "cogitor/app/iot_service.hpp"
#include "cogitor/app/service_manager.hpp"
#include "cogitor/app/service.hpp"
#include "fake_stream.hpp"
#include "harness.hpp"

namespace tests {

namespace {

using namespace cogitor;

uint32_t loop_now(void*) noexcept { return test::g_fake_now; }

Loop::Hooks loop_hooks()
{
    Loop::Hooks h{};
    h.now_ms = &loop_now;
    return h;
}

int64_t g_epoch_base = 1700000000000LL;

int64_t fake_epoch() noexcept
{
    return g_epoch_base + static_cast<int64_t>(test::g_fake_now);
}

bool g_net_up_flag = true;

bool fake_net_up() noexcept { return g_net_up_flag; }

struct FakeIotTransport final : iot::Transport {
    const char* name() const noexcept override { return "fake-iot"; }

    Status start_status = Status::Ok;
    bool connect_on_start = true;
    bool reconnect_on_poll = false;
    bool notify_connect = true;
    bool notify_disconnect = true;
    Status send_status = Status::Ok;

    int start_calls = 0;
    int stop_calls = 0;
    int poll_calls = 0;
    uint32_t last_poll_timeout = 0;
    bool started = false;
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
        ++start_calls;
        if (start_status != Status::Ok) {
            started = false;
            return start_status;
        }
        started = true;
        if (connect_on_start && !connected_) {
            connected_ = true;
            if (notify_connect && on_connected) {
                on_connected();
            }
        }
        return Status::Ok;
    }

    void stop() noexcept override
    {
        ++stop_calls;
        started = false;
        if (connected_) {
            connected_ = false;
            if (notify_disconnect && on_disconnected) {
                on_disconnected();
            }
        }
    }

    bool connected() const noexcept override { return connected_; }

    void poll(uint32_t timeout_ms) noexcept override
    {
        ++poll_calls;
        last_poll_timeout = timeout_ms;
        if (!started) {
            return;
        }
        if (!connected_ && reconnect_on_poll) {
            connected_ = true;
            if (notify_connect && on_connected) {
                on_connected();
            }
        }
    }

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
        if (started && !connected_) {
            connected_ = true;
            if (notify_connect && on_connected) {
                on_connected();
            }
        }
    }

    void emit_disconnected()
    {
        if (connected_) {
            connected_ = false;
            if (notify_disconnect && on_disconnected) {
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

    int count(iot::Channel ch) const
    {
        int n = 0;
        for (const Sent& s : sent) {
            if (s.ch == ch) {
                ++n;
            }
        }
        return n;
    }

    const Sent* last(iot::Channel ch) const
    {
        for (size_t i = sent.size(); i-- > 0;) {
            if (sent[i].ch == ch) {
                return &sent[i];
            }
        }
        return nullptr;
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

struct Obs {
    int online = 0;
    int offline = 0;
    int ntp = 0;
    iot::NtpResult last_ntp{};
};

Obs* g_obs = nullptr;

void obs_online()
{
    if (g_obs != nullptr) {
        ++g_obs->online;
    }
}

void obs_offline()
{
    if (g_obs != nullptr) {
        ++g_obs->offline;
    }
}

void obs_ntp(const iot::NtpResult& result)
{
    if (g_obs != nullptr) {
        ++g_obs->ntp;
        g_obs->last_ntp = result;
    }
}

struct StopObs {
    app::IotService* service = nullptr;
    int online_calls = 0;
};

StopObs* g_stop_obs = nullptr;

void obs_stop_on_online()
{
    if (g_stop_obs != nullptr) {
        ++g_stop_obs->online_calls;
        if (g_stop_obs->service != nullptr) {
            g_stop_obs->service->stop();
        }
    }
}

iot::DeviceConfig device_cfg()
{
    iot::DeviceConfig c{};
    c.host = "broker.test";
    c.port = 1883;
    c.product_id = "prod";
    c.device_id = "dev";
    c.access_token = "token";
    return c;
}

app::IotServiceOptions quiet_opts()
{
    app::IotServiceOptions o{};
    o.poll_interval_ms = 10;
    o.ntp_enabled = false;
    o.logs_enabled = false;
    o.metrics_interval_ms = 0;
    o.clock = &test::fake_now;
    o.epoch_clock = nullptr;
    o.net_up = &fake_net_up;
    return o;
}

void advance(Loop& loop, uint32_t now)
{
    test::g_fake_now = now;
    (void)loop.step(now);
}

void dummy_timer() noexcept {}

void dummy_event(const SystemEventData&) noexcept {}

void test_start_stop_and_chaining()
{
    g_net_up_flag = true;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    Obs obs;
    g_obs = &obs;
    session.on_online = fn<&obs_online>();
    session.on_offline = fn<&obs_offline>();
    session.on_ntp_response = fn<&obs_ntp>();

    app::IotService svc(session, loop, quiet_opts());
    CHECK(!svc.healthy());
    CHECK(!svc.online());
    CHECK(svc.init());
    CHECK(svc.start());
    CHECK(svc.healthy());
    CHECK(svc.online());
    CHECK(session.online());
    CHECK_EQ_INT(tr.start_calls, 1);
    CHECK_EQ_INT(svc.stats().connects, 1);
    CHECK_EQ_INT(svc.stats().reconnects, 0);
    CHECK_EQ_INT(obs.online, 1);
    CHECK_EQ_INT(loop.active_timers(), 1);
    CHECK(tr.sent.empty());
    CHECK(svc.net_available());

    // Double start is a no-op.
    CHECK(svc.start());
    CHECK_EQ_INT(tr.start_calls, 1);
    CHECK_EQ_INT(loop.active_timers(), 1);

    advance(loop, 10);
    CHECK_EQ_INT(tr.poll_calls, 1);
    CHECK_EQ_INT(tr.last_poll_timeout, 0);
    advance(loop, 25);
    CHECK_EQ_INT(tr.poll_calls, 2);

    svc.stop();
    CHECK(!svc.healthy());
    CHECK(!svc.online());
    CHECK(!session.online());
    CHECK_EQ_INT(tr.stop_calls, 1);
    CHECK_EQ_INT(loop.active_timers(), 0);
    CHECK(!svc.stats().disconnects); // explicit stop is not a disconnect event
    CHECK_EQ_INT(obs.offline, 1);

    // Previous Session callbacks were restored and remain callable.
    CHECK(static_cast<bool>(session.on_online));
    CHECK(static_cast<bool>(session.on_offline));
    CHECK(static_cast<bool>(session.on_ntp_response));
    session.on_online();
    session.on_offline();
    session.on_ntp_response(iot::NtpResult{});
    CHECK_EQ_INT(obs.online, 2);
    CHECK_EQ_INT(obs.offline, 2);
    CHECK_EQ_INT(obs.ntp, 1);

    // Restart resets counters and installs hooks again.
    CHECK(svc.start());
    CHECK_EQ_INT(tr.start_calls, 2);
    CHECK_EQ_INT(svc.stats().connects, 1);
    CHECK_EQ_INT(svc.stats().disconnects, 0);
    CHECK_EQ_INT(loop.active_timers(), 1);
    svc.stop();
    g_obs = nullptr;
}

void test_fw_version_report()
{
    g_net_up_flag = true;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeStorage st;

    FakeIotTransport silent_tr;
    iot::Session silent_session(silent_tr, device_cfg(), st);
    app::IotService silent(silent_session, loop, quiet_opts());
    CHECK(silent.init());
    CHECK(silent.start());
    // Silence is the default: without a reported version the platform cannot
    // target the device and auto-OTA never fires.
    CHECK(silent_tr.sent.empty());
    silent.stop();

    FakeIotTransport tr;
    iot::Session session(tr, device_cfg(), st);
    app::IotServiceOptions opts = quiet_opts();
    opts.fw_version = "1.2.3";
    app::IotService svc(session, loop, opts);
    CHECK(svc.init());
    CHECK(svc.start());
    CHECK_EQ_INT(tr.count(iot::Channel::OtaVersion), 1);
    const FakeIotTransport::Sent* sent = tr.last(iot::Channel::OtaVersion);
    CHECK(sent != nullptr);
    if (sent != nullptr) {
        CHECK(sent->json == R"({"version":"1.2.3","module":"main"})");
    }

    // Every reconnect re-reports the version.
    tr.sent.clear();
    tr.emit_disconnected();
    tr.emit_connected();
    CHECK_EQ_INT(tr.count(iot::Channel::OtaVersion), 1);
    svc.stop();
}

void test_retry_backoff_and_recovery()
{
    g_net_up_flag = true;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    app::IotServiceOptions opts = quiet_opts();
    opts.retry_min_ms = 1000;
    opts.retry_max_ms = 4000;
    tr.start_status = Status::IoError;
    tr.connect_on_start = false;

    app::IotService svc(session, loop, opts);
    CHECK(svc.start());
    CHECK_EQ_INT(tr.start_calls, 1);
    CHECK(!svc.online());
    CHECK(svc.healthy());
    CHECK_EQ_INT(svc.stats().connect_failures, 1);
    CHECK(svc.last_connect_status() == Status::IoError);
    CHECK_EQ_INT(loop.active_timers(), 1);

    // No retry before retry_min.
    advance(loop, 500);
    advance(loop, 990);
    CHECK_EQ_INT(tr.start_calls, 1);

    advance(loop, 1000);
    CHECK_EQ_INT(tr.start_calls, 2);
    CHECK_EQ_INT(svc.stats().connect_failures, 2);

    // Backoff doubled to 2000.
    advance(loop, 2000);
    CHECK_EQ_INT(tr.start_calls, 2);
    advance(loop, 3000);
    CHECK_EQ_INT(tr.start_calls, 3);
    CHECK_EQ_INT(svc.stats().connect_failures, 3);

    // Backoff doubled to 4000 and then capped.
    advance(loop, 6000);
    CHECK_EQ_INT(tr.start_calls, 3);
    advance(loop, 7000);
    CHECK_EQ_INT(tr.start_calls, 4);
    advance(loop, 10990);
    CHECK_EQ_INT(tr.start_calls, 4);
    advance(loop, 11000);
    CHECK_EQ_INT(tr.start_calls, 5);
    CHECK_EQ_INT(svc.stats().connect_failures, 5);
    CHECK(!svc.online());

    // Success stops retries and starts polling.
    tr.start_status = Status::Ok;
    tr.connect_on_start = true;
    advance(loop, 15000);
    CHECK_EQ_INT(tr.start_calls, 6);
    CHECK(svc.online());
    CHECK_EQ_INT(svc.stats().connects, 1);
    CHECK_EQ_INT(svc.stats().connect_failures, 5);
    CHECK(svc.last_connect_status() == Status::Ok);
    advance(loop, 15010);
    CHECK(tr.poll_calls >= 1);
    CHECK_EQ_INT(tr.stop_calls, 0);

    svc.stop();
    CHECK_EQ_INT(tr.stop_calls, 1);
}

void test_retry_clock_wrap()
{
    g_net_up_flag = true;
    test::g_fake_now = 0xFFFFFF00u;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    app::IotServiceOptions opts = quiet_opts();
    opts.retry_min_ms = 1000;
    opts.retry_max_ms = 4000;
    tr.start_status = Status::IoError;
    tr.connect_on_start = false;

    app::IotService svc(session, loop, opts);
    CHECK(svc.start());
    CHECK_EQ_INT(tr.start_calls, 1);

    // 0xFFFFFF00 + 1000 wraps to 744.
    advance(loop, 700);
    CHECK_EQ_INT(tr.start_calls, 1);
    advance(loop, 744);
    CHECK_EQ_INT(tr.start_calls, 2);
    CHECK_EQ_INT(svc.stats().connect_failures, 2);
    svc.stop();
}

void test_network_events_gating()
{
    g_net_up_flag = false;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    Obs obs;
    g_obs = &obs;
    session.on_online = fn<&obs_online>();
    session.on_offline = fn<&obs_offline>();

    app::IotService svc(session, loop, quiet_opts());
    CHECK(svc.start());
    CHECK(svc.healthy());
    CHECK(!svc.net_available());
    CHECK(!svc.online());
    CHECK_EQ_INT(tr.start_calls, 0);
    CHECK_EQ_INT(obs.online, 0);

    advance(loop, 100);
    advance(loop, 200);
    CHECK_EQ_INT(tr.start_calls, 0);
    CHECK_EQ_INT(tr.poll_calls, 0);

    SystemEventData data{"10.0.0.2"};
    test::g_fake_now = 300;
    g_net_up_flag = true;
    loop.emit(SystemEvent::NetUp, data);
    CHECK(svc.net_available());
    CHECK(svc.online());
    CHECK_EQ_INT(tr.start_calls, 1);
    CHECK_EQ_INT(svc.stats().connects, 1);
    CHECK_EQ_INT(obs.online, 1);

    // Duplicate NetUp does not restart an active transport.
    loop.emit(SystemEvent::NetUp, data);
    CHECK_EQ_INT(tr.start_calls, 1);
    CHECK_EQ_INT(obs.online, 1);

    advance(loop, 310);
    CHECK_EQ_INT(tr.poll_calls, 1);

    test::g_fake_now = 400;
    g_net_up_flag = false;
    loop.emit(SystemEvent::NetDown, SystemEventData{});
    CHECK(!svc.net_available());
    CHECK(!svc.online());
    CHECK(!session.online());
    CHECK_EQ_INT(tr.stop_calls, 1);
    CHECK_EQ_INT(svc.stats().disconnects, 1);
    CHECK_EQ_INT(obs.offline, 1);

    // No polling or connecting while the network is down.
    const int polls = tr.poll_calls;
    advance(loop, 900);
    advance(loop, 5000);
    CHECK_EQ_INT(tr.poll_calls, polls);
    CHECK_EQ_INT(tr.start_calls, 1);

    test::g_fake_now = 6000;
    g_net_up_flag = true;
    loop.emit(SystemEvent::NetUp, data);
    CHECK(svc.online());
    CHECK_EQ_INT(tr.start_calls, 2);
    CHECK_EQ_INT(svc.stats().connects, 2);
    CHECK_EQ_INT(svc.stats().reconnects, 1);
    CHECK_EQ_INT(obs.online, 2);
    svc.stop();

    // A failed connect on NetUp is retried; NetDown resets the backoff.
    g_net_up_flag = false;
    test::g_fake_now = 0;
    Loop loop2(loop_hooks());
    FakeIotTransport tr2;
    iot::Session session2(tr2, device_cfg(), st);
    app::IotServiceOptions opts = quiet_opts();
    opts.retry_min_ms = 1000;
    opts.retry_max_ms = 4000;
    tr2.start_status = Status::IoError;
    tr2.connect_on_start = false;
    app::IotService svc2(session2, loop2, opts);
    CHECK(svc2.start());
    CHECK_EQ_INT(tr2.start_calls, 0);
    g_net_up_flag = true;
    loop2.emit(SystemEvent::NetUp, data);
    CHECK_EQ_INT(tr2.start_calls, 1);
    CHECK_EQ_INT(svc2.stats().connect_failures, 1);
    advance(loop2, 1000);
    CHECK_EQ_INT(tr2.start_calls, 2);
    CHECK_EQ_INT(svc2.stats().connect_failures, 2);
    g_net_up_flag = false;
    loop2.emit(SystemEvent::NetDown, SystemEventData{});
    tr2.start_status = Status::Ok;
    tr2.connect_on_start = true;
    g_net_up_flag = true;
    loop2.emit(SystemEvent::NetUp, data);
    CHECK(svc2.online());
    CHECK_EQ_INT(tr2.start_calls, 3);
    CHECK_EQ_INT(svc2.stats().connect_failures, 2);
    CHECK_EQ_INT(svc2.stats().connects, 1);
    svc2.stop();
    g_obs = nullptr;
}

void test_net_polling_transitions()
{
    g_net_up_flag = false;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    Obs obs;
    g_obs = &obs;
    session.on_online = fn<&obs_online>();
    session.on_offline = fn<&obs_offline>();

    app::IotService svc(session, loop, quiet_opts());
    CHECK(svc.start());
    CHECK(!svc.net_available());
    advance(loop, 10);
    CHECK_EQ_INT(tr.start_calls, 0);

    // Interface comes up without a SystemEvent (e.g. DHCP lease after netbridge).
    g_net_up_flag = true;
    advance(loop, 20);
    CHECK(svc.net_available());
    CHECK(svc.online());
    CHECK_EQ_INT(tr.start_calls, 1);
    CHECK_EQ_INT(svc.stats().connects, 1);
    CHECK_EQ_INT(obs.online, 1);

    // Interface loss is detected by polling as well.
    g_net_up_flag = false;
    advance(loop, 30);
    CHECK(!svc.net_available());
    CHECK(!svc.online());
    CHECK_EQ_INT(tr.stop_calls, 1);
    CHECK_EQ_INT(svc.stats().disconnects, 1);
    CHECK_EQ_INT(obs.offline, 1);

    g_net_up_flag = true;
    advance(loop, 40);
    CHECK(svc.online());
    CHECK_EQ_INT(tr.start_calls, 2);
    CHECK_EQ_INT(svc.stats().connects, 2);
    CHECK_EQ_INT(svc.stats().reconnects, 1);
    CHECK_EQ_INT(obs.online, 2);

    // A stale NetUp event is corrected on the next tick when the link is down.
    g_net_up_flag = false;
    loop.emit(SystemEvent::NetUp, SystemEventData{"stale"});
    CHECK(svc.net_available());
    advance(loop, 50);
    CHECK(!svc.net_available());
    CHECK(!svc.online());
    svc.stop();
    g_obs = nullptr;
}

void test_async_connect_and_link_loss()
{
    g_net_up_flag = true;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    Obs obs;
    g_obs = &obs;
    session.on_online = fn<&obs_online>();
    session.on_offline = fn<&obs_offline>();

    tr.connect_on_start = false;
    tr.reconnect_on_poll = true;
    app::IotService svc(session, loop, quiet_opts());
    CHECK(svc.start());
    CHECK_EQ_INT(tr.start_calls, 1);
    CHECK(!svc.online()); // transport active, connect completes asynchronously

    advance(loop, 10);
    CHECK_EQ_INT(tr.poll_calls, 1);
    CHECK(svc.online());
    CHECK_EQ_INT(svc.stats().connects, 1);
    CHECK_EQ_INT(obs.online, 1);

    // Link loss in poll: transport stays started and reconnects by polling.
    tr.emit_disconnected();
    CHECK(!svc.online());
    CHECK_EQ_INT(svc.stats().disconnects, 1);
    CHECK_EQ_INT(obs.offline, 1);
    advance(loop, 20);
    CHECK_EQ_INT(tr.poll_calls, 2);
    CHECK(svc.online());
    CHECK_EQ_INT(svc.stats().connects, 2);
    CHECK_EQ_INT(svc.stats().reconnects, 1);
    CHECK_EQ_INT(obs.online, 2);
    CHECK_EQ_INT(tr.stop_calls, 0);
    svc.stop();
    CHECK_EQ_INT(tr.stop_calls, 1);
    g_obs = nullptr;
}

void test_ntp_sync_and_resync()
{
    g_net_up_flag = true;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    Obs obs;
    g_obs = &obs;
    session.on_ntp_response = fn<&obs_ntp>();

    app::IotServiceOptions opts = quiet_opts();
    opts.ntp_enabled = true;
    opts.ntp_resync_ms = 60000;
    opts.epoch_clock = &fake_epoch;
    app::IotService svc(session, loop, opts);
    CHECK(svc.start());
    CHECK(!svc.ntp_synced());
    CHECK_EQ_INT(svc.ntp_offset_ms(), 0);
    CHECK_EQ_INT(tr.count(iot::Channel::NtpRequest), 1);
    const auto* req = tr.last(iot::Channel::NtpRequest);
    CHECK(req != nullptr);
    if (req != nullptr) {
        CHECK(req->json == "{\"id\":\"1\",\"deviceSendTime\":1700000000000}");
    }
    CHECK_EQ_INT(svc.now_epoch_ms(), 1700000000000LL);
    CHECK_EQ_INT(svc.stats().ntp_syncs, 0);

    // Server is 500 ms ahead; RTT = 100 ms, symmetric.
    test::g_fake_now = 100;
    tr.emit_message(
        iot::Channel::NtpResponse,
        "{\"id\":\"1\",\"deviceSendTime\":1700000000000,"
        "\"serverRecvTime\":1700000000550,\"serverSendTime\":1700000000550}");
    CHECK(svc.ntp_synced());
    CHECK_EQ_INT(svc.ntp_offset_ms(), 500);
    CHECK_EQ_INT(svc.stats().ntp_syncs, 1);
    CHECK_EQ_INT(svc.now_epoch_ms(), 1700000000600LL);
    CHECK_EQ_INT(obs.ntp, 1);
    CHECK_EQ_INT(obs.last_ntp.device_send_ms, 1700000000000LL);
    CHECK_EQ_INT(obs.last_ntp.server_recv_ms, 1700000000550LL);
    CHECK_EQ_INT(obs.last_ntp.server_send_ms, 1700000000550LL);

    // Duplicate response without a pending request is ignored internally.
    tr.emit_message(iot::Channel::NtpResponse,
                    "{\"serverSendTime\":1700000000900}");
    CHECK_EQ_INT(svc.stats().ntp_syncs, 1);
    CHECK_EQ_INT(svc.ntp_offset_ms(), 500);
    CHECK_EQ_INT(obs.ntp, 2);

    // Periodic resync: next request at 100 + 60000 = 60100.
    advance(loop, 60090);
    CHECK_EQ_INT(tr.count(iot::Channel::NtpRequest), 1);
    advance(loop, 60100);
    CHECK_EQ_INT(tr.count(iot::Channel::NtpRequest), 2);
    req = tr.last(iot::Channel::NtpRequest);
    CHECK(req != nullptr);
    if (req != nullptr) {
        CHECK(req->json == "{\"id\":\"2\",\"deviceSendTime\":1700000060100}");
    }

    // Fallback when serverRecvTime/deviceSendTime are omitted:
    // offset = serverSendTime + RTT/2 - deviceRecvTime = +300.
    test::g_fake_now = 60100;
    tr.emit_message(iot::Channel::NtpResponse,
                    "{\"serverSendTime\":1700000060400}");
    CHECK(svc.ntp_synced());
    CHECK_EQ_INT(svc.ntp_offset_ms(), 300);
    CHECK_EQ_INT(svc.stats().ntp_syncs, 2);
    CHECK_EQ_INT(svc.now_epoch_ms(), 1700000060400LL);
    CHECK_EQ_INT(obs.ntp, 3);

    // Negative offset: server is behind.
    test::g_fake_now = 120100;
    advance(loop, 120100);
    CHECK_EQ_INT(tr.count(iot::Channel::NtpRequest), 3);
    tr.emit_message(
        iot::Channel::NtpResponse,
        "{\"deviceSendTime\":1700000120100,"
        "\"serverRecvTime\":1700000120050,\"serverSendTime\":1700000120050}");
    // t3 = base + 120100; offset = ((t1-t0) + (t2-t3)) / 2 = (-50 + -50)/2 = -50.
    CHECK_EQ_INT(svc.ntp_offset_ms(), -50);
    CHECK_EQ_INT(svc.stats().ntp_syncs, 3);
    CHECK_EQ_INT(svc.now_epoch_ms(), 1700000120050LL);

    // Link loss clears pending state but keeps the last sync result.
    tr.emit_disconnected();
    CHECK(svc.ntp_synced());
    CHECK_EQ_INT(svc.stats().ntp_syncs, 3);
    svc.stop();
    g_obs = nullptr;
}

void test_ntp_validation_and_failures()
{
    g_net_up_flag = true;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    Obs obs;
    g_obs = &obs;
    session.on_ntp_response = fn<&obs_ntp>();

    app::IotServiceOptions opts = quiet_opts();
    opts.ntp_enabled = true;
    opts.ntp_resync_ms = 60000;
    opts.epoch_clock = &fake_epoch;
    app::IotService svc(session, loop, opts);
    CHECK(svc.start());

    // RTT above 30 s is rejected.
    test::g_fake_now = 40000;
    tr.emit_message(
        iot::Channel::NtpResponse,
        "{\"deviceSendTime\":1700000000000,"
        "\"serverRecvTime\":1700000040100,\"serverSendTime\":1700000040100}");
    CHECK(!svc.ntp_synced());
    CHECK_EQ_INT(svc.stats().ntp_syncs, 0);
    CHECK_EQ_INT(obs.ntp, 1);

    // Rejected response clears pending, so the retry at resync still works.
    advance(loop, 60000);
    CHECK_EQ_INT(tr.count(iot::Channel::NtpRequest), 2);
    test::g_fake_now = 60000;
    tr.emit_message(
        iot::Channel::NtpResponse,
        "{\"deviceSendTime\":1700000060000,"
        "\"serverRecvTime\":1700000060100,\"serverSendTime\":0}");
    CHECK(!svc.ntp_synced());
    CHECK_EQ_INT(obs.ntp, 2);
    svc.stop();

    // deviceSendTime in the future (t3 < t0) is rejected; response with zero
    // serverSendTime is rejected.
    test::g_fake_now = 0;
    Loop loop2(loop_hooks());
    FakeIotTransport tr2;
    iot::Session session2(tr2, device_cfg(), st);
    app::IotServiceOptions opts2 = opts;
    opts2.ntp_resync_ms = 0; // no periodic retry
    obs = Obs{};
    app::IotService svc2(session2, loop2, opts2);
    CHECK(svc2.start());
    CHECK_EQ_INT(tr2.count(iot::Channel::NtpRequest), 1);
    tr2.emit_message(
        iot::Channel::NtpResponse,
        "{\"deviceSendTime\":1700000005000,"
        "\"serverRecvTime\":1700000005100,\"serverSendTime\":1700000005100}");
    CHECK(!svc2.ntp_synced());
    // No resync request is scheduled when ntp_resync_ms == 0.
    advance(loop2, 100000);
    CHECK_EQ_INT(tr2.count(iot::Channel::NtpRequest), 1);
    svc2.stop();

    // NTP send failure schedules a quick retry and succeeds later.
    test::g_fake_now = 0;
    Loop loop3(loop_hooks());
    FakeIotTransport tr3;
    iot::Session session3(tr3, device_cfg(), st);
    app::IotServiceOptions opts3 = opts;
    opts3.retry_min_ms = 500;
    opts3.ntp_resync_ms = 10000;
    tr3.send_status = Status::Busy;
    app::IotService svc3(session3, loop3, opts3);
    CHECK(svc3.start());
    CHECK_EQ_INT(tr3.count(iot::Channel::NtpRequest), 0);
    tr3.send_status = Status::Ok;
    advance(loop3, 490);
    CHECK_EQ_INT(tr3.count(iot::Channel::NtpRequest), 0);
    advance(loop3, 500);
    CHECK_EQ_INT(tr3.count(iot::Channel::NtpRequest), 1);
    svc3.stop();

    // No epoch clock or NTP disabled: nothing sent, but chained callback works.
    test::g_fake_now = 0;
    Loop loop4(loop_hooks());
    FakeIotTransport tr4;
    iot::Session session4(tr4, device_cfg(), st);
    Obs obs4;
    g_obs = &obs4;
    session4.on_ntp_response = fn<&obs_ntp>();
    app::IotServiceOptions opts4 = quiet_opts();
    opts4.ntp_enabled = true;
    opts4.epoch_clock = nullptr;
    app::IotService svc4(session4, loop4, opts4);
    CHECK(svc4.start());
    CHECK_EQ_INT(tr4.count(iot::Channel::NtpRequest), 0);
    session4.on_ntp_response(iot::NtpResult{});
    CHECK_EQ_INT(obs4.ntp, 1);
    CHECK_EQ_INT(svc4.now_epoch_ms(), 0);
    svc4.stop();

    g_obs = nullptr;
}

void test_logs_and_metrics()
{
    g_net_up_flag = true;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    app::IotServiceOptions opts = quiet_opts();
    opts.ntp_enabled = true;
    opts.logs_enabled = true;
    opts.metrics_interval_ms = 1000;
    opts.epoch_clock = &fake_epoch;
    tr.reconnect_on_poll = true;
    app::IotService svc(session, loop, opts);
    CHECK(svc.start());
    CHECK_EQ_INT(svc.stats().logs_sent, 1);
    CHECK_EQ_INT(tr.count(iot::Channel::Logs), 1);
    CHECK_EQ_INT(tr.count(iot::Channel::NtpRequest), 1);
    const auto* log = tr.last(iot::Channel::Logs);
    CHECK(log != nullptr);
    if (log != nullptr) {
        CHECK(log->json ==
              "{\"ts\":1700000000000,\"level\":\"INFO\",\"module\":\"iot\","
              "\"message\":\"online\"}");
        CHECK(log->qos == iot::QoS::AtMostOnce);
    }

    // Explicit log reporting with escaping and empty module fallback.
    CHECK(svc.report_log("WARN", "sensor", "hi \"x\"") == Status::Ok);
    CHECK_EQ_INT(svc.stats().logs_sent, 2);
    log = tr.last(iot::Channel::Logs);
    CHECK(log != nullptr);
    if (log != nullptr) {
        CHECK(log->json ==
              "{\"ts\":1700000000000,\"level\":\"WARN\",\"module\":\"sensor\","
              "\"message\":\"hi \\\"x\\\"\"}");
    }
    CHECK(svc.report_log("INFO", "", "no module") == Status::Ok);
    log = tr.last(iot::Channel::Logs);
    CHECK(log != nullptr);
    if (log != nullptr) {
        CHECK(log->json ==
              "{\"ts\":1700000000000,\"level\":\"INFO\",\"module\":\"app\","
              "\"message\":\"no module\"}");
    }
    CHECK(svc.report_log("", "iot", "bad") == Status::InvalidArg);
    const std::string big(600, 'x');
    CHECK(svc.report_log("INFO", "iot", big) == Status::NoMem);
    CHECK_EQ_INT(svc.stats().logs_sent, 3);

    // Manual metrics report.
    CHECK(svc.report_metrics() == Status::Ok);
    CHECK_EQ_INT(svc.stats().metrics_sent, 1);
    const auto* metrics = tr.last(iot::Channel::Telemetry);
    CHECK(metrics != nullptr);
    if (metrics != nullptr) {
        CHECK(metrics->json ==
              "{\"ts\":1700000000000,\"uptimeMs\":0,\"connects\":1,"
              "\"disconnects\":0,\"reconnects\":0,\"connectFailures\":0,"
              "\"ntpSyncs\":0,\"ntpSynced\":false,\"ntpOffsetMs\":0}");
        CHECK(metrics->qos == iot::QoS::AtMostOnce);
    }

    // Periodic metrics at +1000 ms.
    advance(loop, 1000);
    CHECK_EQ_INT(svc.stats().metrics_sent, 2);
    metrics = tr.last(iot::Channel::Telemetry);
    CHECK(metrics != nullptr);
    if (metrics != nullptr) {
        CHECK(metrics->json ==
              "{\"ts\":1700000001000,\"uptimeMs\":1000,\"connects\":1,"
              "\"disconnects\":0,\"reconnects\":0,\"connectFailures\":0,"
              "\"ntpSyncs\":0,\"ntpSynced\":false,\"ntpOffsetMs\":0}");
    }

    // Offline: reporting returns Closed and does not count.
    test::g_fake_now = 1500;
    tr.emit_disconnected();
    CHECK(svc.report_log("INFO", "iot", "x") == Status::Closed);
    CHECK(svc.report_metrics() == Status::Closed);
    CHECK_EQ_INT(svc.stats().logs_sent, 3);
    CHECK_EQ_INT(svc.stats().metrics_sent, 2);

    // Poll-driven reconnect re-arms metrics relative to the new connect time.
    advance(loop, 2000);
    CHECK(svc.online());
    CHECK_EQ_INT(svc.stats().connects, 2);
    CHECK_EQ_INT(svc.stats().reconnects, 1);
    CHECK_EQ_INT(svc.stats().logs_sent, 4);
    CHECK_EQ_INT(tr.count(iot::Channel::NtpRequest), 2);
    advance(loop, 2990);
    CHECK_EQ_INT(svc.stats().metrics_sent, 2);
    advance(loop, 3000);
    CHECK_EQ_INT(svc.stats().metrics_sent, 3);
    metrics = tr.last(iot::Channel::Telemetry);
    CHECK(metrics != nullptr);
    if (metrics != nullptr) {
        CHECK(metrics->json ==
              "{\"ts\":1700000003000,\"uptimeMs\":3000,\"connects\":2,"
              "\"disconnects\":1,\"reconnects\":1,\"connectFailures\":0,"
              "\"ntpSyncs\":0,\"ntpSynced\":false,\"ntpOffsetMs\":0}");
    }
    svc.stop();
}

void test_reentrant_stop_from_callback()
{
    g_net_up_flag = true;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    Obs obs;
    g_obs = &obs;
    session.on_offline = fn<&obs_offline>();
    app::IotService svc(session, loop, quiet_opts());
    StopObs stop_obs;
    stop_obs.service = &svc;
    g_stop_obs = &stop_obs;
    session.on_online = fn<&obs_stop_on_online>();

    CHECK(!svc.start());
    CHECK_EQ_INT(stop_obs.online_calls, 1);
    CHECK(!svc.healthy());
    CHECK_EQ_INT(tr.start_calls, 1);
    CHECK_EQ_INT(tr.stop_calls, 1);
    CHECK(!session.online());
    CHECK_EQ_INT(loop.active_timers(), 0);
    CHECK_EQ_INT(obs.offline, 1); // restored app callback still receives offline
    // Session callbacks restored by stop().
    CHECK(static_cast<bool>(session.on_online));
    CHECK(static_cast<bool>(session.on_offline));

    // A second explicit stop is harmless.
    svc.stop();
    CHECK_EQ_INT(tr.stop_calls, 1);
    g_stop_obs = nullptr;
    g_obs = nullptr;
}

void test_loop_resource_failures()
{
    g_net_up_flag = true;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    app::IotServiceOptions opts = quiet_opts();

    TimerId ids[Loop::kMaxTimers] = {};
    for (uint8_t i = 0; i < Loop::kMaxTimers; ++i) {
        ids[i] = loop.add_timer(1000, false, &dummy_timer);
        CHECK(ids[i] != 0);
    }
    app::IotService svc(session, loop, opts);
    CHECK(!svc.start());
    CHECK(!svc.healthy());
    CHECK_EQ_INT(tr.start_calls, 0);
    CHECK(!session.on_online);
    CHECK(!session.on_offline);
    CHECK(!session.on_ntp_response);

    // Subscriptions were rolled back: NetUp is not handled.
    loop.emit(SystemEvent::NetUp, SystemEventData{"ip"});
    CHECK_EQ_INT(tr.start_calls, 0);

    for (uint8_t i = 0; i < Loop::kMaxTimers; ++i) {
        loop.cancel_timer(ids[i]);
    }
    CHECK(svc.start());
    CHECK(svc.online());
    CHECK_EQ_INT(loop.active_timers(), 1);
    svc.stop();
    CHECK_EQ_INT(loop.active_timers(), 0);

    // Listener table full: NetUp subscription fits in the last slot, NetDown
    // fails, and the partial subscription is rolled back.
    Loop loop2(loop_hooks());
    SubId subs[Loop::kMaxListeners] = {};
    for (uint8_t i = 0; i + 1u < Loop::kMaxListeners; ++i) {
        subs[i] = loop2.subscribe(SystemEvent::NetUp, fn<&dummy_event>());
        CHECK(subs[i] != 0);
    }
    FakeIotTransport tr2;
    iot::Session session2(tr2, device_cfg(), st);
    app::IotService svc2(session2, loop2, opts);
    CHECK(!svc2.start());
    CHECK_EQ_INT(loop2.active_timers(), 0);
    CHECK_EQ_INT(tr2.start_calls, 0);
    CHECK(!session2.on_online);

    for (uint8_t i = 0; i + 1u < Loop::kMaxListeners; ++i) {
        loop2.unsubscribe(subs[i]);
    }
    CHECK(svc2.start());
    CHECK(svc2.online());
    svc2.stop();

    // Stop before start and init alone are harmless.
    app::IotService idle(session2, loop2, opts);
    CHECK(idle.init());
    idle.stop();
    CHECK(!idle.healthy());
}

struct DummyService final : app::Service {
    const char* name() const noexcept override { return "dummy"; }
    bool healthy_ = true;
    int starts = 0;
    int stops = 0;
    bool start() noexcept override
    {
        ++starts;
        return true;
    }
    void stop() noexcept override { ++stops; }
    bool healthy() const noexcept override { return healthy_; }
};

void test_service_manager_integration()
{
    g_net_up_flag = true;
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeIotTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    DummyService dummy;
    app::IotService svc(session, loop, quiet_opts());
    app::ServiceManager mgr;
    CHECK(mgr.add(dummy));
    CHECK(mgr.add(svc, 1u));
    CHECK(!mgr.healthy());
    CHECK(mgr.bring_up());
    CHECK(mgr.healthy());
    CHECK(svc.online());
    CHECK_EQ_INT(dummy.starts, 1);
    CHECK_EQ_INT(tr.start_calls, 1);

    mgr.shut_down();
    CHECK(!mgr.healthy());
    CHECK(!svc.online());
    CHECK_EQ_INT(dummy.stops, 1);
    CHECK_EQ_INT(tr.stop_calls, 1);
    CHECK_EQ_INT(loop.active_timers(), 0);

    CHECK(mgr.bring_up());
    CHECK(mgr.healthy());
    CHECK(svc.online());
    CHECK_EQ_INT(tr.start_calls, 2);
    mgr.shut_down();
    CHECK_EQ_INT(tr.stop_calls, 2);
}

} // namespace

void iot_service()
{
    test_start_stop_and_chaining();
    test_fw_version_report();
    test_retry_backoff_and_recovery();
    test_retry_clock_wrap();
    test_network_events_gating();
    test_net_polling_transitions();
    test_async_connect_and_link_loss();
    test_ntp_sync_and_resync();
    test_ntp_validation_and_failures();
    test_logs_and_metrics();
    test_reentrant_stop_from_callback();
    test_loop_resource_failures();
    test_service_manager_integration();
}

} // namespace tests
