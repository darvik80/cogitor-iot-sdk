#include "cogitor/hal/host.hpp"

#include <algorithm>
#include <cstddef>

namespace cogitor::hal::host {

Status FakeUart::begin(uint32_t baud)
{
    baud_ = baud;
    return Status::Ok;
}

bool FakeUart::write(std::span<const uint8_t> data)
{
    for (uint8_t b : data) {
        if (rx_.size() < 256) {
            rx_.push_back(b);
        }
    }
    return true;
}

Result<size_t> FakeUart::read(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    (void)timeout_ms;
    const size_t n = std::min(dst.size(), rx_.size());
    for (size_t i = 0; i < n; ++i) {
        dst[i] = rx_[i];
    }
    rx_.erase(rx_.begin(), rx_.begin() + static_cast<std::ptrdiff_t>(n));
    return n;
}

} // namespace cogitor::hal::host
