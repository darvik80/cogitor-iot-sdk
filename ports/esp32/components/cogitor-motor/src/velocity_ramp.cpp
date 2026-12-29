#include "cogitor/motor/velocity_ramp.hpp"

#include "util.hpp"

namespace cogitor::motor {

using detail::clamp_i32;

Status VelocityRamp::configure(int32_t max_accel) noexcept
{
    if (max_accel < 0) {
        return Status::InvalidArg;
    }
    max_accel_ = max_accel;
    return Status::Ok;
}

void VelocityRamp::snap(int32_t value) noexcept
{
    current_ = value;
    target_ = value;
}

int32_t VelocityRamp::update(uint32_t dt_ms) noexcept
{
    if (max_accel_ == 0) {
        current_ = target_;
        return current_;
    }
    if (dt_ms == 0u || current_ == target_) {
        return current_;
    }

    const int64_t max_delta =
        static_cast<int64_t>(max_accel_) * static_cast<int64_t>(dt_ms) / 1000;
    const int64_t diff = static_cast<int64_t>(target_) - current_;
    const int64_t limited = detail::clamp_i64(diff, -max_delta, max_delta);
    current_ = clamp_i32(static_cast<int64_t>(current_) + limited);
    return current_;
}

} // namespace cogitor::motor
