#pragma once

#include <cstdint>

#include "cogitor/core/result.hpp"

namespace cogitor::motor {

inline constexpr int32_t kPidOne = 1 << 16;

/// Integer PID with Q16.16 gains. The derivative is taken on the error; the
/// first update after reset has no derivative term.
struct PidConfig {
    int32_t kp_q16 = 0;
    int32_t ki_q16 = 0;
    int32_t kd_q16 = 0;
    int32_t out_min = -10000;
    int32_t out_max = 10000;
    int32_t integral_min = -1000000;
    int32_t integral_max = 1000000;
};

class Pid {
public:
    Status configure(const PidConfig& cfg) noexcept;
    void reset() noexcept;
    int32_t update(int32_t error, uint32_t dt_ms) noexcept;

    const PidConfig& config() const noexcept { return cfg_; }
    int32_t output() const noexcept { return output_; }

private:
    PidConfig cfg_{};
    int64_t integral_q16_ = 0;
    int32_t prev_error_ = 0;
    bool has_prev_ = false;
    int32_t output_ = 0;
};

} // namespace cogitor::motor
