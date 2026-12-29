#include "harness.hpp"

#include <cstring>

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

} // namespace

void core()
{
    test_result();
    test_fixed_string();
    test_static_vector();
    test_ring_buffer();
    test_function_ref();
}

} // namespace tests
