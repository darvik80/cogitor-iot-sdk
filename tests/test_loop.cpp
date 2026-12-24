#include "harness.hpp"

#include <string_view>

#include "cogitor/core/loop.hpp"

namespace tests {
namespace {

struct FakeClock {
    uint32_t now = 0;
};

uint32_t fake_now(void* ctx) noexcept { return static_cast<FakeClock*>(ctx)->now; }

cogitor::Loop::Hooks fake_hooks(FakeClock& clock) noexcept
{
    cogitor::Loop::Hooks h{};
    h.now_ms = &fake_now;
    h.ctx = &clock;
    return h;
}

int g_fires = 0;
cogitor::Loop* g_loop = nullptr;

void count_fire() noexcept { ++g_fires; }

void post_from_callback() noexcept { g_loop->post(&count_fire); }

struct Repeater {
    cogitor::Loop* loop = nullptr;
    cogitor::TimerId id = 0;
    int fires = 0;

    void on_timer() noexcept
    {
        ++fires;
        if (fires == 3) {
            loop->cancel_timer(id);
        }
    }
};

void test_one_shot()
{
    FakeClock clock;
    cogitor::Loop loop(fake_hooks(clock));
    g_fires = 0;
    const auto id = loop.add_timer(10, false, &count_fire);
    CHECK(id != 0);
    CHECK_EQ_INT(loop.active_timers(), 1);
    CHECK_EQ_INT(loop.step(0), 10);
    CHECK_EQ_INT(g_fires, 0);
    CHECK_EQ_INT(loop.step(9), 1);
    CHECK_EQ_INT(g_fires, 0);
    CHECK_EQ_INT(loop.step(10), cogitor::Loop::kWaitForever);
    CHECK_EQ_INT(g_fires, 1);
    CHECK_EQ_INT(loop.active_timers(), 0);
    CHECK_EQ_INT(loop.step(11), cogitor::Loop::kWaitForever);
    CHECK_EQ_INT(g_fires, 1);
}

void test_repeat_and_cancel()
{
    FakeClock clock;
    cogitor::Loop loop(fake_hooks(clock));
    Repeater r;
    r.loop = &loop;
    r.id = loop.add_timer(5, true, cogitor::bind<&Repeater::on_timer>(&r));
    CHECK(r.id != 0);
    CHECK_EQ_INT(loop.step(0), 5);
    CHECK_EQ_INT(loop.step(5), 5);
    CHECK_EQ_INT(r.fires, 1);
    CHECK_EQ_INT(loop.step(10), 5);
    CHECK_EQ_INT(r.fires, 2);
    CHECK_EQ_INT(loop.step(15), cogitor::Loop::kWaitForever);
    CHECK_EQ_INT(r.fires, 3);
    CHECK_EQ_INT(loop.active_timers(), 0);
}

void test_repeat_skips_missed()
{
    FakeClock clock;
    cogitor::Loop loop(fake_hooks(clock));
    g_fires = 0;
    CHECK(loop.add_timer(5, true, &count_fire) != 0);
    CHECK_EQ_INT(loop.step(0), 5);
    CHECK_EQ_INT(loop.step(100), 5);
    CHECK_EQ_INT(g_fires, 1);
    CHECK_EQ_INT(loop.step(105), 5);
    CHECK_EQ_INT(g_fires, 2);
}

void test_timer_table_full()
{
    FakeClock clock;
    cogitor::Loop loop(fake_hooks(clock));
    int added = 0;
    cogitor::TimerId first = 0;
    for (int i = 0; i < cogitor::Loop::kMaxTimers; ++i) {
        const auto id = loop.add_timer(100, false, &count_fire);
        if (id != 0) {
            ++added;
            if (first == 0) {
                first = id;
            }
        }
    }
    CHECK_EQ_INT(added, cogitor::Loop::kMaxTimers);
    CHECK_EQ_INT(loop.add_timer(100, false, &count_fire), 0);
    CHECK_EQ_INT(loop.add_timer(10, false, cogitor::function_ref<void()>{}), 0);
    CHECK_EQ_INT(loop.active_timers(), cogitor::Loop::kMaxTimers);

    loop.cancel_timer(first);
    CHECK_EQ_INT(loop.active_timers(), cogitor::Loop::kMaxTimers - 1);
    CHECK(loop.add_timer(10, false, &count_fire) != 0);
    CHECK_EQ_INT(loop.active_timers(), cogitor::Loop::kMaxTimers);
}

void test_post_drain()
{
    FakeClock clock;
    cogitor::Loop loop(fake_hooks(clock));
    g_fires = 0;
    CHECK(loop.post(&count_fire));
    CHECK(loop.post(&count_fire));
    CHECK_EQ_INT(loop.pending_posts(), 2);
    CHECK_EQ_INT(loop.step(0), cogitor::Loop::kWaitForever);
    CHECK_EQ_INT(g_fires, 2);
    CHECK_EQ_INT(loop.pending_posts(), 0);
    CHECK(!loop.post(cogitor::function_ref<void()>{}));
}

void test_post_ring_full()
{
    FakeClock clock;
    cogitor::Loop loop(fake_hooks(clock));
    g_fires = 0;
    for (int i = 0; i < cogitor::Loop::kMaxPosts; ++i) {
        CHECK(loop.post(&count_fire));
    }
    CHECK(!loop.post(&count_fire));
    CHECK_EQ_INT(loop.pending_posts(), cogitor::Loop::kMaxPosts);
    CHECK_EQ_INT(loop.step(0), cogitor::Loop::kWaitForever);
    CHECK_EQ_INT(g_fires, cogitor::Loop::kMaxPosts);
    CHECK_EQ_INT(loop.pending_posts(), 0);
    CHECK(loop.post(&count_fire));
    CHECK_EQ_INT(loop.step(0), cogitor::Loop::kWaitForever);
    CHECK_EQ_INT(g_fires, cogitor::Loop::kMaxPosts + 1);
}

void test_post_during_step()
{
    FakeClock clock;
    cogitor::Loop loop(fake_hooks(clock));
    g_loop = &loop;
    g_fires = 0;

    // Post issued while draining posts is drained in the same step.
    CHECK(loop.post(&post_from_callback));
    CHECK_EQ_INT(loop.step(0), cogitor::Loop::kWaitForever);
    CHECK_EQ_INT(g_fires, 1);
    CHECK_EQ_INT(loop.pending_posts(), 0);

    // Post issued from a timer callback makes step() return 0 for an immediate rerun.
    g_fires = 0;
    CHECK(loop.add_timer(0, false, &post_from_callback) != 0);
    CHECK_EQ_INT(loop.step(0), 0);
    CHECK_EQ_INT(g_fires, 0);
    CHECK_EQ_INT(loop.pending_posts(), 1);
    CHECK_EQ_INT(loop.step(0), cogitor::Loop::kWaitForever);
    CHECK_EQ_INT(g_fires, 1);
}

struct Listener {
    int up = 0;
    int down = 0;
    std::string_view last_ip;

    void on_up(const cogitor::SystemEventData& data) noexcept
    {
        ++up;
        last_ip = data.ip != nullptr ? data.ip : "";
    }
    void on_down(const cogitor::SystemEventData&) noexcept { ++down; }
};

void test_events()
{
    FakeClock clock;
    cogitor::Loop loop(fake_hooks(clock));
    Listener a;
    Listener b;
    Listener c;
    const auto up_a =
        loop.subscribe(cogitor::SystemEvent::NetUp, cogitor::bind<&Listener::on_up>(&a));
    const auto up_b =
        loop.subscribe(cogitor::SystemEvent::NetUp, cogitor::bind<&Listener::on_up>(&b));
    const auto down_id =
        loop.subscribe(cogitor::SystemEvent::NetDown, cogitor::bind<&Listener::on_down>(&c));
    CHECK(up_a != 0);
    CHECK(up_b != 0);
    CHECK(down_id != 0);
    CHECK_EQ_INT(loop.subscribe(cogitor::SystemEvent::NetUp, cogitor::function_ref<void(
                                 const cogitor::SystemEventData&)>{}) ,
                 0);

    const cogitor::SystemEventData data{"10.0.0.5"};
    loop.emit(cogitor::SystemEvent::NetUp, data);
    CHECK_EQ_INT(a.up, 1);
    CHECK_EQ_INT(b.up, 1);
    CHECK(a.last_ip == "10.0.0.5");
    CHECK_EQ_INT(c.down, 0);

    loop.emit(cogitor::SystemEvent::NetDown, cogitor::SystemEventData{});
    CHECK_EQ_INT(c.down, 1);
    CHECK_EQ_INT(a.up, 1);

    loop.unsubscribe(up_a);
    loop.unsubscribe(0);
    loop.emit(cogitor::SystemEvent::NetUp, data);
    CHECK_EQ_INT(a.up, 1);
    CHECK_EQ_INT(b.up, 2);

    // Two slots are taken (up_b, down_id); the rest fill up to kMaxListeners.
    int extra = 0;
    for (int i = 0; i < cogitor::Loop::kMaxListeners; ++i) {
        if (loop.subscribe(cogitor::SystemEvent::NetUp, cogitor::bind<&Listener::on_up>(&c)) != 0) {
            ++extra;
        }
    }
    CHECK_EQ_INT(extra, cogitor::Loop::kMaxListeners - 2);
}

} // namespace

void loop()
{
    test_one_shot();
    test_repeat_and_cancel();
    test_repeat_skips_missed();
    test_timer_table_full();
    test_post_drain();
    test_post_ring_full();
    test_post_during_step();
    test_events();
}

} // namespace tests
