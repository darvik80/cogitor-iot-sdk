#include "cogitor/hal/host.hpp"

namespace cogitor::hal::host {

Status FakeNetLink::start()
{
    ++start_calls_;
    polls_ = 0;
    return start_status_;
}

void FakeNetLink::stop() noexcept
{
    ++stop_calls_;
    polls_ = 0;
}

bool FakeNetLink::link_up() const noexcept
{
    ++polls_;
    return polls_ > up_after_;
}

} // namespace cogitor::hal::host
