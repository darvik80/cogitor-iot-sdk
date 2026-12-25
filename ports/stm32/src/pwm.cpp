#include "cogitor/hal/stm32.hpp"

#include "chip.hpp"

namespace cogitor::hal::stm32 {

namespace {

struct TimerRegs {
    TIM_TypeDef* regs = nullptr;
    uint32_t apb1_enable = 0;
    uint32_t apb2_enable = 0;
    bool advanced = false;
};

TimerRegs resolve_pwm(Pwm::Instance inst) noexcept
{
    switch (inst) {
    case Pwm::Instance::Tim1: return {TIM1, 0u, 1u << 0, true};
    case Pwm::Instance::Tim2: return {TIM2, 1u << 0, 0u, false};
    case Pwm::Instance::Tim3: return {TIM3, 1u << 1, 0u, false};
    case Pwm::Instance::Tim4: return {TIM4, 1u << 2, 0u, false};
    case Pwm::Instance::Tim5: return {TIM5, 1u << 3, 0u, false};
    case Pwm::Instance::Tim8: return {TIM8, 0u, 1u << 1, true};
    }
    return {};
}

void enable_timer_clock(const TimerRegs& r) noexcept
{
#if defined(STM32H743xx)
    if (r.apb1_enable != 0u) {
        RCC->APB1LENR |= r.apb1_enable;
        (void)RCC->APB1LENR;
    }
#else
    if (r.apb1_enable != 0u) {
        RCC->APB1ENR |= r.apb1_enable;
        (void)RCC->APB1ENR;
    }
#endif
    if (r.apb2_enable != 0u) {
        RCC->APB2ENR |= r.apb2_enable;
        (void)RCC->APB2ENR;
    }
}

bool valid_channel(Pwm::Channel ch) noexcept
{
    const uint8_t raw = static_cast<uint8_t>(ch);
    return raw >= 1u && raw <= 4u;
}

bool compute_period(uint32_t clock_hz, uint32_t frequency_hz,
                    uint32_t& psc, uint16_t& arr) noexcept
{
    if (clock_hz == 0u || frequency_hz == 0u) {
        return false;
    }
    const uint64_t clock = clock_hz;
    const uint64_t freq = frequency_hz;
    if (clock < freq * 2u) {
        return false;
    }
    const uint64_t ticks = clock / freq;
    uint64_t psc64 = 0;
    if (ticks > 65535u) {
        psc64 = (ticks + 65534u) / 65535u - 1u;
    }
    if (psc64 > 65535u) {
        return false;
    }
    const uint64_t divisor = (psc64 + 1u) * freq;
    if (divisor == 0u || divisor > clock) {
        return false;
    }
    const uint64_t period_ticks = clock / divisor;
    if (period_ticks < 2u || period_ticks > 65535u) {
        return false;
    }
    const uint64_t arr64 = period_ticks - 1u;
    if (arr64 > 65534u) {
        return false;
    }
    psc = static_cast<uint32_t>(psc64);
    arr = static_cast<uint16_t>(arr64);
    return true;
}

uint32_t ccr_for(uint16_t arr, uint16_t duty_bp) noexcept
{
    const uint64_t period = static_cast<uint64_t>(arr) + 1u;
    return static_cast<uint32_t>(period * duty_bp / kPwmDutyMax);
}

void configure_channel(TIM_TypeDef* t, Pwm::Channel ch, bool inverted) noexcept
{
    switch (ch) {
    case Pwm::Channel::Ch1:
        t->CCMR1 = (t->CCMR1 & ~((7u << 4) | (1u << 3) | 3u)) |
                   (6u << 4) | (1u << 3);
        t->CCER = (t->CCER & ~(3u << 0)) | (inverted ? (1u << 1) : 0u);
        t->CCR1 = 0;
        break;
    case Pwm::Channel::Ch2:
        t->CCMR1 = (t->CCMR1 & ~((7u << 12) | (1u << 11) | (3u << 8))) |
                   (6u << 12) | (1u << 11);
        t->CCER = (t->CCER & ~(3u << 4)) | (inverted ? (1u << 5) : 0u);
        t->CCR2 = 0;
        break;
    case Pwm::Channel::Ch3:
        t->CCMR2 = (t->CCMR2 & ~((7u << 4) | (1u << 3) | 3u)) |
                   (6u << 4) | (1u << 3);
        t->CCER = (t->CCER & ~(3u << 8)) | (inverted ? (1u << 9) : 0u);
        t->CCR3 = 0;
        break;
    case Pwm::Channel::Ch4:
        t->CCMR2 = (t->CCMR2 & ~((7u << 12) | (1u << 11) | (3u << 8))) |
                   (6u << 12) | (1u << 11);
        t->CCER = (t->CCER & ~(3u << 12)) | (inverted ? (1u << 13) : 0u);
        t->CCR4 = 0;
        break;
    }
}

void write_ccr(TIM_TypeDef* t, Pwm::Channel ch, uint32_t value) noexcept
{
    switch (ch) {
    case Pwm::Channel::Ch1: t->CCR1 = value; break;
    case Pwm::Channel::Ch2: t->CCR2 = value; break;
    case Pwm::Channel::Ch3: t->CCR3 = value; break;
    case Pwm::Channel::Ch4: t->CCR4 = value; break;
    }
}

void set_channel_enabled(TIM_TypeDef* t, Pwm::Channel ch, bool enabled) noexcept
{
    const uint32_t shift = (static_cast<uint32_t>(ch) - 1u) * 4u;
    const uint32_t bit = 1u << shift;
    if (enabled) {
        t->CCER |= bit;
    } else {
        t->CCER &= ~bit;
    }
}

} // namespace

Status Pwm::begin(const PwmConfig& cfg)
{
    started_ = false;
    enabled_ = false;
    if (!valid_channel(channel_) || cfg.frequency_hz == 0u ||
        cfg.duty_bp > kPwmDutyMax || timer_clock_hz_ == 0u) {
        return Status::InvalidArg;
    }
    const TimerRegs r = resolve_pwm(instance_);
    if (r.regs == nullptr) {
        return Status::Unsupported;
    }
    uint32_t psc = 0;
    uint16_t arr = 0;
    if (!compute_period(timer_clock_hz_, cfg.frequency_hz, psc, arr)) {
        return Status::InvalidArg;
    }
    enable_timer_clock(r);
    TIM_TypeDef* const t = r.regs;
    t->CR1 = 1u << 7; // ARPE, counter stopped, edge-aligned upcount
    t->PSC = psc;
    t->ARR = arr;
    configure_channel(t, channel_, cfg.inverted);
    write_ccr(t, channel_, ccr_for(arr, cfg.duty_bp));
    t->EGR = 1u;
    t->SR &= ~1u;
    if (r.advanced) {
        t->BDTR |= 1u << 15; // MOE for TIM1/TIM8
    }
    t->CR1 |= 1u;
    arr_ = arr;
    frequency_hz_ = cfg.frequency_hz;
    duty_bp_ = cfg.duty_bp;
    started_ = true;
    return Status::Ok;
}

Status Pwm::set_frequency(uint32_t frequency_hz)
{
    if (!started_) {
        return Status::Closed;
    }
    if (frequency_hz == 0u) {
        return Status::InvalidArg;
    }
    const TimerRegs r = resolve_pwm(instance_);
    if (r.regs == nullptr) {
        return Status::Unsupported;
    }
    uint32_t psc = 0;
    uint16_t arr = 0;
    if (!compute_period(timer_clock_hz_, frequency_hz, psc, arr)) {
        return Status::InvalidArg;
    }
    TIM_TypeDef* const t = r.regs;
    const bool was_enabled = enabled_;
    set_channel_enabled(t, channel_, false);
    t->PSC = psc;
    t->ARR = arr;
    write_ccr(t, channel_, ccr_for(arr, duty_bp_));
    t->EGR = 1u;
    t->SR &= ~1u;
    if (was_enabled) {
        set_channel_enabled(t, channel_, true);
    }
    arr_ = arr;
    frequency_hz_ = frequency_hz;
    enabled_ = was_enabled;
    return Status::Ok;
}

Status Pwm::set_duty(uint16_t duty_bp)
{
    if (!started_) {
        return Status::Closed;
    }
    if (duty_bp > kPwmDutyMax) {
        return Status::InvalidArg;
    }
    const TimerRegs r = resolve_pwm(instance_);
    if (r.regs == nullptr) {
        return Status::Unsupported;
    }
    write_ccr(r.regs, channel_, ccr_for(arr_, duty_bp));
    duty_bp_ = duty_bp;
    return Status::Ok;
}

Status Pwm::set_enabled(bool enabled)
{
    if (!started_) {
        return Status::Closed;
    }
    const TimerRegs r = resolve_pwm(instance_);
    if (r.regs == nullptr) {
        return Status::Unsupported;
    }
    set_channel_enabled(r.regs, channel_, enabled);
    enabled_ = enabled;
    return Status::Ok;
}

} // namespace cogitor::hal::stm32
