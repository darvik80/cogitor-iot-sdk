#pragma once

#include <cstdint>
#include <span>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

struct I2cConfig {
    uint32_t clock_hz = 100000;
};

/// I2C master with 7-bit addressing. Addresses above 0x7F are invalid.
class I2c {
public:
    virtual ~I2c() = default;

    virtual Status begin(const I2cConfig& cfg) = 0;

    /// Empty data performs an address-only probe. NotFound reports a NACK.
    virtual Status write(uint8_t address, std::span<const uint8_t> data) = 0;
    virtual Status read(uint8_t address, std::span<uint8_t> dst) = 0;

    /// Combined transaction with repeated START. Empty tx acts as read();
    /// empty rx acts as write(); both empty probes the address.
    virtual Status write_read(uint8_t address, std::span<const uint8_t> tx,
                              std::span<uint8_t> rx) = 0;

    Status probe(uint8_t address) { return write(address, {}); }
};

} // namespace cogitor::hal
