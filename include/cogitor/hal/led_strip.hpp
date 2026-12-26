#pragma once

#include <cstdint>
#include <span>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

struct LedPixel {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
};

/// Addressable LED controller. Each gpio binding is one physical strip; the
/// implementation owns the hardware channels (RMT TX on ESP32).
class LedStrip {
public:
    virtual ~LedStrip() = default;

    /// Creates or replaces the strip bound to gpio. count is in pixels (>=1).
    virtual Status attach(int gpio, uint16_t count) = 0;
    virtual void detach(int gpio) noexcept = 0;
    virtual void detach_all() noexcept = 0;
    virtual bool attached(int gpio) const noexcept = 0;

    /// Pushes a full pixel frame in wire order (GRB for WS2812).
    virtual Status show(int gpio, std::span<const LedPixel> pixels) = 0;
};

} // namespace cogitor::hal
