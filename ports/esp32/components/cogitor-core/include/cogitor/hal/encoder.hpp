#pragma once

#include <cstdint>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

struct EncoderConfig {
    uint32_t counts_per_rev = 1;
    bool inverted = false;
};

/// Quadrature encoder input returning a signed raw count position.
class Encoder {
public:
    virtual ~Encoder() = default;

    virtual Status begin(const EncoderConfig& cfg) = 0;
    /// InvalidArg/Closed/IoError on failure; position is the signed count.
    virtual Result<int32_t> position() = 0;
    virtual Status reset() = 0;
};

} // namespace cogitor::hal
