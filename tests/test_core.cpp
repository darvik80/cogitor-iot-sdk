#include "harness.hpp"

#include <cstring>
#include <string_view>

#include "cogitor/app/service_manager.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/core/ring_buffer.hpp"
#include "cogitor/core/static_vector.hpp"

namespace tests {
namespace {

int g_calls = 0;

void free_inc() noexcept { ++g_calls; }
int free_add(int a, int b) noexcept { return a + b; }

struct Counter {
    int value = 5;
    int add(int x) const noexcept { return value + x; }
    void bump() noexcept { ++value; }
};

void test_result()
{
    auto ok = cogitor::Result<int>(42);
    CHECK(ok.ok());
    CHECK(static_cast<bool>(ok));
    CHECK(ok.status() == cogitor::Status::Ok);
    CHECK_EQ_INT(ok.value(), 42);
    CHECK_EQ_INT(ok.value_or(-1), 42);

    auto err = cogitor::Result<int>(cogitor::Status::NoMem);
    CHECK(!err.ok());
    CHECK(!static_cast<bool>(err));
    CHECK(err.status() == cogitor::Status::NoMem);
    CHECK_EQ_INT(err.value_or(-1), -1);

    CHECK(std::strcmp(cogitor::status_name(cogitor::Status::ParseError), "ParseError") == 0);
    CHECK(std::strcmp(cogitor::status_name(cogitor::Status::Ok), "Ok") == 0);
}

void test_fixed_string()
{
    cogitor::FixedString<8> s;
    CHECK(s.empty());
    CHECK_EQ_INT(s.size(), 0);
    CHECK(s.assign("abc"));
    CHECK(s.view() == "abc");
    CHECK(std::strcmp(s.c_str(), "abc") == 0);
    CHECK(s.append("de"));
    CHECK(s.view() == "abcde");
    CHECK(!s.append("fghij"));
    CHECK(s.view() == "abcde");
    CHECK(s.append("fgh"));
    CHECK(s.view() == "abcdefgh");
    CHECK(!s.append("i"));
    CHECK(s.view() == "abcdefgh");
    s.clear();
    CHECK(s.empty());
    CHECK(s.view() == "");
    CHECK(!s.assign("123456789"));
    CHECK(s.empty());
}

void test_static_vector()
{
    cogitor::StaticVector<int, 2> v;
    CHECK(v.empty());
    CHECK_EQ_INT(v.capacity(), 2);
    CHECK(v.push_back(10));
    CHECK(v.push_back(20));
    CHECK(!v.push_back(30));
    CHECK_EQ_INT(v.size(), 2);
    int sum = 0;
    for (int x : v) {
        sum += x;
    }
    CHECK_EQ_INT(sum, 30);
    CHECK_EQ_INT(v[0], 10);
    CHECK_EQ_INT(v[1], 20);
    v.pop_back();
    CHECK_EQ_INT(v.size(), 1);
    v.pop_back();
    v.pop_back();
    CHECK(v.empty());
}

void test_ring_buffer()
{
    cogitor::RingBuffer<int, 3> r;
    CHECK(r.empty());
    CHECK(!r.full());
    int out = 0;
    CHECK(!r.pop(out));
    CHECK(r.push(1));
    CHECK(r.push(2));
    CHECK(r.push(3));
    CHECK(r.full());
    CHECK(!r.push(4));
    CHECK(r.pop(out));
    CHECK_EQ_INT(out, 1);
    CHECK(r.push(4));
    CHECK(r.pop(out));
    CHECK_EQ_INT(out, 2);
    CHECK(r.pop(out));
    CHECK_EQ_INT(out, 3);
    CHECK(r.pop(out));
    CHECK_EQ_INT(out, 4);
    CHECK(r.empty());
    CHECK(r.push(9));
    r.clear();
    CHECK(r.empty());
    CHECK(!r.pop(out));
}

void test_function_ref()
{
    cogitor::function_ref<void()> empty;
    CHECK(!empty);

    g_calls = 0;
    auto fi = cogitor::fn<&free_inc>();
    CHECK(static_cast<bool>(fi));
    fi();
    fi();
    CHECK_EQ_INT(g_calls, 2);

    auto sum = cogitor::fn<&free_add>();
    CHECK_EQ_INT(sum(2, 3), 5);

    Counter c;
    auto add_ref = cogitor::bind<&Counter::add>(&c);
    CHECK_EQ_INT(add_ref(4), 9);
    auto bump_ref = cogitor::bind<&Counter::bump>(&c);
    bump_ref();
    bump_ref();
    CHECK_EQ_INT(c.value, 7);

    cogitor::function_ref<int(int, int)> fptr = &free_add;
    CHECK(static_cast<bool>(fptr));
    CHECK_EQ_INT(fptr(10, 20), 30);

    cogitor::function_ref<int(int)> copy = add_ref;
    CHECK_EQ_INT(copy(5), 12);

    g_calls = 0;
    cogitor::function_ref<void()> from_ptr = &free_inc;
    from_ptr();
    CHECK_EQ_INT(g_calls, 1);
}

struct RecService final : cogitor::app::Service {
    const char* name_ = "svc";
    char* log = nullptr;
    int* log_len = nullptr;
    bool fail_init = false;
    bool fail_start = false;
    bool healthy_ = true;
    int inits = 0;
    int starts = 0;
    int stops = 0;

    RecService() noexcept = default;
    explicit RecService(const char* name) noexcept : name_(name) {}

    const char* name() const noexcept override { return name_; }
    bool init() noexcept override
    {
        ++inits;
        record('I');
        return !fail_init;
    }
    bool start() noexcept override
    {
        ++starts;
        record('S');
        return !fail_start;
    }
    void stop() noexcept override
    {
        ++stops;
        record('T');
    }
    bool healthy() const noexcept override { return healthy_; }

private:
    void record(char ch) noexcept
    {
        if (log != nullptr && log_len != nullptr && *log_len < 31) {
            log[(*log_len)++] = ch;
            log[*log_len] = '\0';
        }
    }
};

struct AuxService final : cogitor::app::Service {
    const char* name() const noexcept override { return "aux"; }
    bool init() noexcept override { return true; }
    bool start() noexcept override { return true; }
    void stop() noexcept override {}
    bool healthy() const noexcept override { return true; }
};

void test_service_manager()
{
    using cogitor::app::ServiceManager;
    ServiceManager mgr;
    char log[32] = {};
    int log_len = 0;
    RecService s0("s0");
    RecService s1("s1");
    RecService s2("s2");
    for (RecService* s : {&s0, &s1, &s2}) {
        s->log = log;
        s->log_len = &log_len;
    }

    CHECK(!mgr.add(s0, 1u));
    CHECK(mgr.get<RecService>() == nullptr);
    CHECK(mgr.add(s0));
    CHECK(mgr.get<RecService>() == &s0);
    CHECK(!mgr.add(s1, 3u));
    CHECK(mgr.add(s1, 1u));
    CHECK(mgr.add(s2, 3u));
    CHECK_EQ_INT(mgr.count(), 3);
    CHECK(mgr.get<RecService>() == &s0);

    CHECK(mgr.bring_up());
    CHECK(std::string_view(log) == "ISISIS");
    CHECK(mgr.healthy());
    CHECK(mgr.bring_up());
    CHECK(std::string_view(log) == "ISISIS");

    mgr.shut_down();
    CHECK(std::string_view(log) == "ISISISTTT");
    CHECK(!mgr.healthy());
    CHECK_EQ_INT(s0.stops, 1);

    log_len = 0;
    log[0] = '\0';
    s0.stops = 0;
    s1.stops = 0;
    s2.stops = 0;
    s1.fail_start = true;
    CHECK(!mgr.bring_up());
    CHECK(std::string_view(log) == "ISISTT");
    CHECK_EQ_INT(s0.stops, 1);
    CHECK_EQ_INT(s1.stops, 1);
    CHECK_EQ_INT(s2.inits, 1);
    CHECK_EQ_INT(s2.starts, 1);

    s1.fail_start = false;
    log_len = 0;
    log[0] = '\0';
    CHECK(mgr.bring_up());
    CHECK(std::string_view(log) == "ISISIS");
    CHECK(mgr.healthy());
    s2.healthy_ = false;
    CHECK(!mgr.healthy());
    s2.healthy_ = true;
    mgr.shut_down();

    // init() failure rolls back only already-started services.
    ServiceManager m2;
    RecService a("a");
    RecService b("b");
    a.log = log;
    a.log_len = &log_len;
    b.log = log;
    b.log_len = &log_len;
    b.fail_init = true;
    CHECK(m2.add(a));
    CHECK(m2.add(b, 1u));
    log_len = 0;
    log[0] = '\0';
    CHECK(!m2.bring_up());
    CHECK(std::string_view(log) == "ISIT");
    CHECK_EQ_INT(a.stops, 1);
    CHECK_EQ_INT(b.inits, 1);
    CHECK_EQ_INT(b.stops, 0);

    // Capacity.
    const int max = ServiceManager::kMaxServices;
    ServiceManager full;
    RecService pool[ServiceManager::kMaxServices + 1];
    int added = 0;
    for (int i = 0; i <= max; ++i) {
        if (full.add(pool[i], i == 0 ? 0u : 1u)) {
            ++added;
        }
    }
    CHECK_EQ_INT(added, max);
    CHECK_EQ_INT(full.count(), max);

    // Typed lookup returns the first service of the concrete type.
    ServiceManager registry;
    CHECK(registry.get<RecService>() == nullptr);
    CHECK(registry.get<AuxService>() == nullptr);
    RecService r1("r1");
    RecService r2("r2");
    AuxService aux;
    CHECK(registry.add(aux));
    CHECK(registry.add(r1));
    CHECK(registry.add(r2));
    CHECK(registry.get<AuxService>() == &aux);
    CHECK(registry.get<RecService>() == &r1);
    const ServiceManager& const_registry = registry;
    CHECK(const_registry.get<AuxService>() == &aux);
    CHECK(const_registry.get<RecService>() == &r1);

    // A service added through the Service base carries no type token.
    ServiceManager untyped;
    AuxService only;
    cogitor::app::Service& base = only;
    CHECK(untyped.add(base));
    CHECK(untyped.get<AuxService>() == nullptr);
}

} // namespace

void core()
{
    test_result();
    test_fixed_string();
    test_static_vector();
    test_ring_buffer();
    test_function_ref();
    test_service_manager();
}

} // namespace tests
