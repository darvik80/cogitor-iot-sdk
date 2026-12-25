#pragma once

#include <cstdint>
#include <span>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

enum class SpiMode : uint8_t { Mode0 = 0, Mode1 = 1, Mode2 = 2, Mode3 = 3 };

struct SpiConfig {
    uint32_t clock_hz = 1000000;
    SpiMode mode = SpiMode::Mode0;
    bool lsb_first = false;
};

/// SPI master byte bus. Chip-select is caller-owned through a Gpio line unless
/// the port is bound to a controller that asserts it automatically.
class Spi {
public:
    virtual ~Spi() = default;

    virtual Status begin(const SpiConfig& cfg) = 0;

    /// Full-duplex byte transfer. tx and rx sizes must match when both are
    /// non-empty. Empty rx writes tx only; empty tx reads 0xFF-clocked bytes.
    virtual Status transfer(std::span<const uint8_t> tx, std::span<uint8_t> rx) = 0;

    Status write(std::span<const uint8_t> data) { return transfer(data, {}); }
    Status read(std::span<uint8_t> dst) { return transfer({}, dst); }
};

} // namespace cogitor::hal
