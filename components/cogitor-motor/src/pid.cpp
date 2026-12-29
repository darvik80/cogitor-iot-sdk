#include "cogitor/motor/pid.hpp"

#include "util.hpp"

namespace cogitor::motor {

using detail::clamp_i64;
using detail::sat_add;
using detail::sat_mul;

Status Pid::configure(const PidConfig& cfg) noexcept
{
    if (cfg.out_min > cfg.out_max || cfg.integral_min > cfg.integral_max) {
        return Status::InvalidArg;
    }
    cfg_ = cfg;
    reset();
    return Status::Ok;
}

void Pid::reset() noexcept
{
    integral_q16_ = 0;
    prev_error_ = 0;
    has_prev_ = false;
    output_ = 0;
}

int32_t Pid::update(int32_t error, uint32_t dt_ms) noexcept
{
    const int64_t p = sat_mul(cfg_.kp_q16, error) / kPidOne;

    if (dt_ms > 0u) {
        const int64_t inc = sat_mul(sat_mul(cfg_.ki_q16, error), dt_ms) / 1000;
        integral_q16_ = sat_add(integral_q16_, inc);
        const int64_t i_min = static_cast<int64_t>(cfg_.integral_min) * kPidOne;
        const int64_t i_max = static_cast<int64_t>(cfg_.integral_max) * kPidOne;
        integral_q16_ = clamp_i64(integral_q16_, i_min, i_max);
    }

    int64_t d = 0;
    if (dt_ms > 0u && has_prev_) {
        const int64_t delta = static_cast<int64_t>(error) - prev_error_;
        const int64_t num = sat_mul(sat_mul(cfg_.kd_q16, delta), 1000);
        const int64_t den = static_cast<int64_t>(dt_ms) * kPidOne;
        d = num / den;
    }

    prev_error_ = error;
    has_prev_ = true;

    const int64_t integ_out = integral_q16_ / kPidOne;
    int64_t total = sat_add(p, integ_out);
    total = sat_add(total, d);
    total = clamp_i64(total, cfg_.out_min, cfg_.out_max);
    output_ = static_cast<int32_t>(total);
    return output_;
}

} // namespace cogitor::motor
