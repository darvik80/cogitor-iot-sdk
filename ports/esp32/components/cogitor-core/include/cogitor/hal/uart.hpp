#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

class Uart {
public:
    virtual ~Uart() = default;
    virtual Status begin(uint32_t baud) = 0;
    virtual bool write(std::span<const uint8_t> data) = 0;
    /// Value >0: bytes read; 0: timeout; Closed/IoError: failure.
    virtual Result<size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) = 0;
};

} // namespace cogitor::hal
