#include "cogitor/hal/stm32.hpp"

#include "lwip/ip4_addr.h"
#include "lwip/netif.h"

namespace cogitor::hal {

bool net_up() noexcept
{
    const netif* const n = netif_default;
    if (n == nullptr) {
        return false;
    }
    return netif_is_up(n) && netif_is_link_up(n);
}

Result<IpAddress> net_ip() noexcept
{
    const netif* const n = netif_default;
    if (n == nullptr || !netif_is_up(n)) {
        return Status::NotFound;
    }
    const ip4_addr_t* const ip = netif_ip4_addr(n);
    if (ip == nullptr || ip4_addr_isany_val(*ip)) {
        return Status::NotFound;
    }
    char buf[16] = {};
    ip4addr_ntoa_r(ip, buf, sizeof(buf));
    IpAddress addr;
    if (!addr.assign(buf)) {
        return Status::IoError;
    }
    return addr;
}

} // namespace cogitor::hal
