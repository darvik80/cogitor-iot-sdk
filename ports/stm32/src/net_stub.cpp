#include "cogitor/hal/stm32.hpp"

namespace cogitor::hal {

bool net_up() noexcept { return false; }

Result<IpAddress> net_ip() noexcept { return Status::NotFound; }

} // namespace cogitor::hal
