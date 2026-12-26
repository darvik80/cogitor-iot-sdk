#pragma once

#include "cogitor/core/json.hpp"

namespace cogitor::hal {

/// Contributes device metrics to one telemetry frame.
class MetricsSource {
public:
    virtual ~MetricsSource() = default;

    /// Writes `"key":value` pairs into the already open JSON object.
    /// false means the source contributed nothing this cycle.
    virtual bool write(JsonWriter& out) noexcept = 0;
};

} // namespace cogitor::hal
