#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cogitor/app/metrics_service.hpp"
#include "cogitor/app/service_manager.hpp"
#include "cogitor/hal/metrics.hpp"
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

uint64_t g_uptime = 42;

uint64_t fake_uptime() noexcept { return g_uptime; }

void noop_timer() noexcept {}

struct FakeTransport final : iot::Transport {
    const char* name() const noexcept override { return "fake-metrics"; }

    Status start_status = Status::Ok;
    bool connect_on_start = true;
    Status send_status = Status::Ok;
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
        if (start_status != Status::Ok) {
            started = false;
            return start_status;
        }
        started = true;
        if (connect_on_start && !connected_) {
            connected_ = true;
            if (on_connected) {
                on_connected();
            }
        }
        return Status::Ok;
    }

    void stop() noexcept override
    {
        started = false;
        if (connected_) {
            connected_ = false;
            if (on_disconnected) {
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

    const Sent* last() const { return sent.empty() ? nullptr : &sent.back(); }

    int telemetry_count() const
    {
        int n = 0;
        for (const Sent& s : sent) {
            if (s.ch == iot::Channel::Telemetry) {
                ++n;
            }
        }
        return n;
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

struct HeapSource final : hal::MetricsSource {
    int calls = 0;

    bool write(JsonWriter& out) noexcept override
    {
        ++calls;
        return out.key("freeHeap") && out.u64(1024) &&
               out.key("minFreeHeap") && out.u64(512);
    }
};

struct WifiSource final : hal::MetricsSource {
    int calls = 0;
    bool associated = true;

    bool write(JsonWriter& out) noexcept override
    {
        ++calls;
        bool ok = out.key("wifiConnected") && out.boolean(associated);
        if (ok && associated) {
            ok = out.key("wifiSsid") && out.string("test-net");
        }
        return ok;
    }
};

struct SilentSource final : hal::MetricsSource {
    int calls = 0;

    bool write(JsonWriter&) noexcept override
    {
        ++calls;
        return false;
    }
};

struct HugeSource final : hal::MetricsSource {
    std::string big;

    HugeSource() : big(app::MetricsService::kJsonBytes + 64u, 'x') {}

    bool write(JsonWriter& out) noexcept override
    {
        return out.key("big") && out.string(big);
    }
};

struct KeySource final : hal::MetricsSource {
    std::string key;
    int calls = 0;

    explicit KeySource(std::string k) : key(std::move(k)) {}

    bool write(JsonWriter& out) noexcept override
    {
        ++calls;
        return out.key(key) && out.u64(1);
    }
};

void advance(Loop& loop, uint32_t now)
{
    test::g_fake_now = now;
    (void)loop.step(now);
}

app::MetricsServiceOptions manual_opts()
{
    app::MetricsServiceOptions o{};
    o.interval_ms = 0;
    o.uptime = &fake_uptime;
    return o;
}

void test_base_frame_shape()
{
    test::g_fake_now = 0;
    g_uptime = 42;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);
    CHECK(session.online());

    app::MetricsService svc(session, loop, manual_opts());
    CHECK(std::string_view(svc.name()) == "metrics");
    CHECK(svc.init());
    CHECK(!svc.healthy());
    CHECK(svc.report() == Status::Ok);

    const auto* frame = tr.last();
    CHECK(frame != nullptr);
    if (frame != nullptr) {
        CHECK(frame->ch == iot::Channel::Telemetry);
        CHECK(frame->qos == iot::QoS::AtMostOnce);
        CHECK(!frame->retain);
        CHECK(frame->json == "{\"uptimeSeconds\":42}");
    }
    CHECK_EQ_INT(svc.stats().frames_sent, 1);
    CHECK_EQ_INT(svc.stats().frames_dropped, 0);

    g_uptime = 4294967296ULL + 7ULL;
    CHECK(svc.report() == Status::Ok);
    frame = tr.last();
    CHECK(frame != nullptr);
    if (frame != nullptr) {
        CHECK(frame->json == "{\"uptimeSeconds\":4294967303}");
    }
    CHECK_EQ_INT(svc.stats().frames_sent, 2);
}

void test_source_merge_order()
{
    test::g_fake_now = 0;
    g_uptime = 7;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    HeapSource heap;
    WifiSource wifi;
    app::MetricsService svc(session, loop, manual_opts());
    CHECK(svc.add_source(heap) == Status::Ok);
    CHECK(svc.add_source(wifi) == Status::Ok);
    CHECK(svc.report() == Status::Ok);

    const auto* frame = tr.last();
    CHECK(frame != nullptr);
    if (frame != nullptr) {
        CHECK(frame->json ==
              "{\"uptimeSeconds\":7,\"freeHeap\":1024,\"minFreeHeap\":512,"
              "\"wifiConnected\":true,\"wifiSsid\":\"test-net\"}");
    }
    CHECK_EQ_INT(heap.calls, 1);
    CHECK_EQ_INT(wifi.calls, 1);

    // A source registered after the first frame joins the next one.
    SilentSource silent;
    CHECK(svc.add_source(silent) == Status::Ok);
    wifi.associated = false;
    CHECK(svc.report() == Status::Ok);
    frame = tr.last();
    CHECK(frame != nullptr);
    if (frame != nullptr) {
        CHECK(frame->json ==
              "{\"uptimeSeconds\":7,\"freeHeap\":1024,\"minFreeHeap\":512,"
              "\"wifiConnected\":false}");
    }
    CHECK_EQ_INT(heap.calls, 2);
    CHECK_EQ_INT(wifi.calls, 2);
    CHECK_EQ_INT(silent.calls, 1);
}

void test_silent_source_contributes_nothing()
{
    test::g_fake_now = 0;
    g_uptime = 42;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    SilentSource silent;
    app::MetricsService svc(session, loop, manual_opts());
    CHECK(svc.add_source(silent) == Status::Ok);
    CHECK(svc.report() == Status::Ok);

    const auto* frame = tr.last();
    CHECK(frame != nullptr);
    if (frame != nullptr) {
        CHECK(frame->json == "{\"uptimeSeconds\":42}");
    }
    CHECK_EQ_INT(silent.calls, 1);
    CHECK_EQ_INT(svc.stats().frames_sent, 1);
    CHECK_EQ_INT(svc.stats().frames_dropped, 0);
}

void test_overflow_drops_whole_frame()
{
    test::g_fake_now = 0;
    g_uptime = 42;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    HeapSource heap;
    HugeSource huge;
    app::MetricsService svc(session, loop, manual_opts());
    CHECK(svc.add_source(heap) == Status::Ok);
    CHECK(svc.add_source(huge) == Status::Ok);
    CHECK(svc.report() == Status::NoMem);

    // Nothing is published, not even the part written before the overflow.
    CHECK_EQ_INT(tr.telemetry_count(), 0);
    CHECK_EQ_INT(heap.calls, 1);
    CHECK_EQ_INT(svc.stats().frames_sent, 0);
    CHECK_EQ_INT(svc.stats().frames_dropped, 1);

    CHECK(svc.report() == Status::NoMem);
    CHECK_EQ_INT(tr.telemetry_count(), 0);
    CHECK_EQ_INT(svc.stats().frames_dropped, 2);
}

void test_offline_reports_closed()
{
    test::g_fake_now = 0;
    g_uptime = 42;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);

    HeapSource heap;
    app::MetricsService svc(session, loop, manual_opts());
    CHECK(svc.add_source(heap) == Status::Ok);

    // Session never started.
    CHECK(!session.online());
    CHECK(svc.report() == Status::Closed);
    CHECK_EQ_INT(heap.calls, 0);
    CHECK_EQ_INT(tr.telemetry_count(), 0);
    CHECK_EQ_INT(svc.stats().frames_sent, 0);
    CHECK_EQ_INT(svc.stats().frames_dropped, 0);

    CHECK(session.start() == Status::Ok);
    CHECK(svc.report() == Status::Ok);
    CHECK_EQ_INT(heap.calls, 1);
    CHECK_EQ_INT(tr.telemetry_count(), 1);

    session.stop();
    CHECK(!session.online());
    CHECK(svc.report() == Status::Closed);
    CHECK_EQ_INT(heap.calls, 1);
    CHECK_EQ_INT(tr.telemetry_count(), 1);
    // Going offline is not a dropped frame.
    CHECK_EQ_INT(svc.stats().frames_sent, 1);
    CHECK_EQ_INT(svc.stats().frames_dropped, 0);
}

void test_send_failure_counts_dropped()
{
    test::g_fake_now = 0;
    g_uptime = 42;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    HeapSource heap;
    app::MetricsService svc(session, loop, manual_opts());
    CHECK(svc.add_source(heap) == Status::Ok);

    tr.send_status = Status::Busy;
    CHECK(svc.report() == Status::Busy);
    CHECK_EQ_INT(tr.telemetry_count(), 0);
    CHECK_EQ_INT(svc.stats().frames_sent, 0);
    CHECK_EQ_INT(svc.stats().frames_dropped, 1);

    tr.send_status = Status::Ok;
    CHECK(svc.report() == Status::Ok);
    CHECK_EQ_INT(tr.telemetry_count(), 1);
    CHECK_EQ_INT(svc.stats().frames_sent, 1);
    CHECK_EQ_INT(svc.stats().frames_dropped, 1);
}

void test_source_table_full()
{
    test::g_fake_now = 0;
    g_uptime = 42;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    app::MetricsService svc(session, loop, manual_opts());
    KeySource sources[app::MetricsService::kMaxSources + 1] = {
        KeySource("k0"), KeySource("k1"), KeySource("k2"), KeySource("k3"),
        KeySource("k4"), KeySource("k5"), KeySource("k6"), KeySource("k7"),
        KeySource("k8"),
    };
    for (uint8_t i = 0; i < app::MetricsService::kMaxSources; ++i) {
        CHECK(svc.add_source(sources[i]) == Status::Ok);
    }
    CHECK(svc.add_source(sources[app::MetricsService::kMaxSources]) == Status::Full);

    CHECK(svc.report() == Status::Ok);
    const auto* frame = tr.last();
    CHECK(frame != nullptr);
    if (frame != nullptr) {
        CHECK(frame->json ==
              "{\"uptimeSeconds\":42,\"k0\":1,\"k1\":1,\"k2\":1,\"k3\":1,"
              "\"k4\":1,\"k5\":1,\"k6\":1,\"k7\":1}");
    }
    CHECK_EQ_INT(sources[app::MetricsService::kMaxSources].calls, 0);
}

void test_lifecycle_and_timer()
{
    test::g_fake_now = 0;
    g_uptime = 42;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    app::MetricsServiceOptions opts{};
    opts.interval_ms = 1000;
    opts.uptime = &fake_uptime;
    app::MetricsService svc(session, loop, opts);

    CHECK(svc.report() == Status::Ok);
    CHECK_EQ_INT(svc.stats().frames_sent, 1);

    CHECK(svc.start());
    CHECK(svc.healthy());
    CHECK_EQ_INT(loop.active_timers(), 1);
    // start() resets counters and a second start does not arm another timer.
    CHECK_EQ_INT(svc.stats().frames_sent, 0);
    CHECK(svc.start());
    CHECK_EQ_INT(loop.active_timers(), 1);

    svc.stop();
    CHECK(!svc.healthy());
    CHECK_EQ_INT(loop.active_timers(), 0);
    svc.stop();
    CHECK_EQ_INT(loop.active_timers(), 0);

    CHECK(svc.start());
    CHECK_EQ_INT(loop.active_timers(), 1);
    advance(loop, 999);
    CHECK_EQ_INT(tr.telemetry_count(), 1);
    advance(loop, 1000);
    CHECK_EQ_INT(tr.telemetry_count(), 2);
    svc.stop();
    advance(loop, 5000);
    CHECK_EQ_INT(tr.telemetry_count(), 2);
}

void test_periodic_ticks()
{
    test::g_fake_now = 0;
    g_uptime = 1;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    HeapSource heap;
    app::MetricsServiceOptions opts{};
    opts.interval_ms = 1000;
    opts.uptime = &fake_uptime;
    app::MetricsService svc(session, loop, opts);
    CHECK(svc.add_source(heap) == Status::Ok);
    CHECK(svc.start());

    advance(loop, 500);
    CHECK_EQ_INT(tr.telemetry_count(), 0);
    advance(loop, 999);
    CHECK_EQ_INT(tr.telemetry_count(), 0);

    advance(loop, 1000);
    CHECK_EQ_INT(tr.telemetry_count(), 1);
    const auto* frame = tr.last();
    CHECK(frame != nullptr);
    if (frame != nullptr) {
        CHECK(frame->json ==
              "{\"uptimeSeconds\":1,\"freeHeap\":1024,\"minFreeHeap\":512}");
    }

    g_uptime = 2;
    advance(loop, 2000);
    CHECK_EQ_INT(tr.telemetry_count(), 2);
    frame = tr.last();
    CHECK(frame != nullptr);
    if (frame != nullptr) {
        CHECK(frame->json ==
              "{\"uptimeSeconds\":2,\"freeHeap\":1024,\"minFreeHeap\":512}");
    }
    CHECK_EQ_INT(svc.stats().frames_sent, 2);
    CHECK_EQ_INT(heap.calls, 2);

    // Ticks while offline neither publish nor count as dropped.
    session.stop();
    advance(loop, 3000);
    advance(loop, 4000);
    CHECK_EQ_INT(tr.telemetry_count(), 2);
    CHECK_EQ_INT(svc.stats().frames_sent, 2);
    CHECK_EQ_INT(svc.stats().frames_dropped, 0);
    CHECK_EQ_INT(heap.calls, 2);

    // Reconnecting resumes the periodic frame.
    CHECK(session.start() == Status::Ok);
    advance(loop, 5000);
    CHECK_EQ_INT(tr.telemetry_count(), 3);
    CHECK_EQ_INT(svc.stats().frames_sent, 3);
    svc.stop();
}

void test_manual_only_interval_zero()
{
    test::g_fake_now = 0;
    g_uptime = 42;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    HeapSource heap;
    app::MetricsService svc(session, loop, manual_opts());
    CHECK(svc.add_source(heap) == Status::Ok);
    CHECK(svc.start());
    CHECK(svc.healthy());
    CHECK_EQ_INT(loop.active_timers(), 0);

    advance(loop, 1000);
    advance(loop, 60000);
    CHECK_EQ_INT(tr.telemetry_count(), 0);

    CHECK(svc.report() == Status::Ok);
    CHECK_EQ_INT(tr.telemetry_count(), 1);
    CHECK_EQ_INT(heap.calls, 1);
    svc.stop();
    CHECK(!svc.healthy());
}

void test_start_without_free_timer()
{
    test::g_fake_now = 0;
    g_uptime = 42;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    TimerId ids[Loop::kMaxTimers] = {};
    for (uint8_t i = 0; i < Loop::kMaxTimers; ++i) {
        ids[i] = loop.add_timer(1000, false, &noop_timer);
        CHECK(ids[i] != 0);
    }

    app::MetricsServiceOptions opts{};
    opts.interval_ms = 1000;
    opts.uptime = &fake_uptime;
    app::MetricsService svc(session, loop, opts);
    CHECK(!svc.start());
    CHECK(!svc.healthy());
    CHECK_EQ_INT(loop.active_timers(), Loop::kMaxTimers);

    for (uint8_t i = 0; i < Loop::kMaxTimers; ++i) {
        loop.cancel_timer(ids[i]);
    }
    CHECK(svc.start());
    CHECK(svc.healthy());
    CHECK_EQ_INT(loop.active_timers(), 1);
    svc.stop();
}

void test_default_uptime_from_hal()
{
    test::g_fake_now = 0;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    app::MetricsServiceOptions opts{};
    opts.interval_ms = 0;
    opts.uptime = nullptr;
    app::MetricsService svc(session, loop, opts);
    CHECK(svc.report() == Status::Ok);

    const auto* frame = tr.last();
    CHECK(frame != nullptr);
    if (frame != nullptr) {
        JsonReader reader(frame->json);
        std::string_view raw;
        int64_t uptime = -1;
        CHECK(reader.find("uptimeSeconds", raw));
        CHECK(JsonReader::as_i64(raw, uptime));
        CHECK(uptime >= 0);
    }
}

void test_service_manager_integration()
{
    test::g_fake_now = 0;
    g_uptime = 42;
    Loop loop(loop_hooks());
    FakeTransport tr;
    FakeStorage st;
    iot::Session session(tr, device_cfg(), st);
    CHECK(session.start() == Status::Ok);

    HeapSource heap;
    app::MetricsServiceOptions opts{};
    opts.interval_ms = 1000;
    opts.uptime = &fake_uptime;
    app::MetricsService svc(session, loop, opts);
    CHECK(svc.add_source(heap) == Status::Ok);

    app::ServiceManager mgr;
    CHECK(mgr.add(svc));
    CHECK(!mgr.healthy());
    CHECK(mgr.bring_up());
    CHECK(mgr.healthy());
    CHECK_EQ_INT(loop.active_timers(), 1);

    advance(loop, 1000);
    CHECK_EQ_INT(tr.telemetry_count(), 1);

    mgr.shut_down();
    CHECK(!mgr.healthy());
    CHECK_EQ_INT(loop.active_timers(), 0);
    advance(loop, 2000);
    CHECK_EQ_INT(tr.telemetry_count(), 1);

    CHECK(mgr.bring_up());
    CHECK(mgr.healthy());
    advance(loop, 3000);
    CHECK_EQ_INT(tr.telemetry_count(), 2);
    mgr.shut_down();
}

} // namespace

void metrics()
{
    test_base_frame_shape();
    test_source_merge_order();
    test_silent_source_contributes_nothing();
    test_overflow_drops_whole_frame();
    test_offline_reports_closed();
    test_send_failure_counts_dropped();
    test_source_table_full();
    test_lifecycle_and_timer();
    test_periodic_ticks();
    test_manual_only_interval_zero();
    test_start_without_free_timer();
    test_default_uptime_from_hal();
    test_service_manager_integration();
}

} // namespace tests
