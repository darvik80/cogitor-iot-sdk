#include "harness.hpp"

#include <cstdint>

#include "cogitor/hal/host.hpp"
#include "cogitor/hal/netlink.hpp"

namespace tests {
namespace {

using cogitor::Status;
using namespace cogitor::hal;
using namespace cogitor::hal::host;

void test_link_up_immediately()
{
    FakeNetLink link;
    CHECK(link.start() == Status::Ok);
    CHECK_EQ_INT(link.start_calls(), 1);
    CHECK(wait_link(link, 1000, 1) == Status::Ok);
    CHECK_EQ_INT(link.polls(), 1);
}

void test_link_up_after_polls()
{
    FakeNetLink link;
    link.set_up_after_polls(3);
    CHECK(link.start() == Status::Ok);
    CHECK(wait_link(link, 1000, 1) == Status::Ok);
    CHECK_EQ_INT(link.polls(), 4);
}

void test_link_timeout()
{
    FakeNetLink link;
    link.set_up_after_polls(1000000);
    CHECK(link.start() == Status::Ok);
    CHECK(wait_link(link, 5, 1) == Status::Timeout);
    CHECK(link.polls() >= 1);
}

void test_zero_timeout_and_zero_poll()
{
    FakeNetLink down;
    down.set_up_after_polls(1);
    CHECK(down.start() == Status::Ok);
    CHECK(wait_link(down, 0, 1) == Status::Timeout);
    CHECK_EQ_INT(down.polls(), 1);

    FakeNetLink clamped;
    clamped.set_up_after_polls(1);
    CHECK(clamped.start() == Status::Ok);
    CHECK(wait_link(clamped, 500, 0) == Status::Ok);
    CHECK_EQ_INT(clamped.polls(), 2);
}

void test_start_status_and_stop()
{
    FakeNetLink link;
    link.set_start_status(Status::IoError);
    link.set_up_after_polls(1000);
    CHECK(link.start() == Status::IoError);
    CHECK(!link.link_up());
    link.stop();
    CHECK_EQ_INT(link.stop_calls(), 1);
}

} // namespace

void netlink()
{
    test_link_up_immediately();
    test_link_up_after_polls();
    test_link_timeout();
    test_zero_timeout_and_zero_poll();
    test_start_status_and_stop();
}

} // namespace tests
