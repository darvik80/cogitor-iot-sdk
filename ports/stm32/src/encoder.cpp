#include "cogitor/hal/stm32.hpp"

#include <limits>

#include "chip.hpp"

namespace cogitor::hal::stm32 {

namespace {

struct EncoderRegs {
    TIM_TypeDef* regs = nullptr;
    uint32_t apb1_enable = 0;
};

EncoderRegs resolve_encoder(Encoder::Instance inst) noexcept
{
    switch (inst) {
    case Encoder::Instance::Tim2: return {TIM2, 1u << 0};
    case Encoder::Instance::Tim3: return {TIM3, 1u << 1};
    case Encoder::Instance::Tim4: return {TIM4, 1u << 2};
    case Encoder::Instance::Tim5: return {TIM5, 1u << 3};
    }
    return {};
}

void enable_timer_clock(const EncoderRegs& r) noexcept
{
#if defined(STM32H743xx)
    RCC->APB1LENR |= r.apb1_enable;
    (void)RCC->APB1LENR;
#else
    RCC->APB1ENR |= r.apb1_enable;
    (void)RCC->APB1ENR;
#endif
}

uint32_t read_counter(TIM_TypeDef* t, bool wide) noexcept
{
    const uint32_t raw = t->CNT;
    return wide ? raw : (raw & 0xFFFFu);
}

int32_t clamp_and_invert(int64_t count, bool inverted) noexcept
{
    constexpr int64_t kMin = std::numeric_limits<int32_t>::min();
    constexpr int64_t kMax = std::numeric_limits<int32_t>::max();
    int64_t value = count;
    if (value > kMax) {
        value = kMax;
    } else if (value < kMin) {
        value = kMin;
    }
    if (inverted) {
        value = -value;
    }
    if (value > kMax) {
        value = kMax;
    } else if (value < kMin) {
        value = kMin;
    }
    return static_cast<int32_t>(value);
}

} // namespace

Status Encoder::begin(const EncoderConfig& cfg)
{
    started_ = false;
    if (cfg.counts_per_rev == 0u) {
        return Status::InvalidArg;
    }
    const EncoderRegs r = resolve_encoder(instance_);
    if (r.regs == nullptr) {
        return Status::Unsupported;
    }
    enable_timer_clock(r);
    wide_ = instance_ == Instance::Tim2 || instance_ == Instance::Tim5;
    inverted_ = cfg.inverted;

    TIM_TypeDef* const t = r.regs;
    t->CR1 = 0;
    t->PSC = 0;
    t->ARR = wide_ ? 0xFFFFFFFFu : 0xFFFFu;
    t->SMCR = 3u; // SMS=011: encoder mode, count on both TI1 and TI2 edges
    t->CCMR1 = (1u << 0) | (1u << 8); // CC1S=TI1, CC2S=TI2
    t->CCER &= ~((1u << 1) | (1u << 5)); // non-inverted inputs
    t->EGR = 1u;
    t->SR &= ~1u;
    t->CNT = 0;
    t->CR1 |= 1u;
    last_cnt_ = 0;
    count_ = 0;
    started_ = true;
    return Status::Ok;
}

Result<int32_t> Encoder::position()
{
    if (!started_) {
        return Status::Closed;
    }
    const EncoderRegs r = resolve_encoder(instance_);
    if (r.regs == nullptr) {
        return Status::Unsupported;
    }
    const uint32_t raw = read_counter(r.regs, wide_);
    if (wide_) {
        const uint32_t diff = raw - last_cnt_;
        const int64_t delta = diff <= 0x7FFFFFFFu
            ? static_cast<int64_t>(diff)
            : static_cast<int64_t>(diff) - 4294967296ll;
        count_ += delta;
    } else {
        const uint16_t diff = static_cast<uint16_t>(raw - last_cnt_);
        const int64_t delta = diff <= 0x7FFFu
            ? static_cast<int64_t>(diff)
            : static_cast<int64_t>(diff) - 65536ll;
        count_ += delta;
    }
    last_cnt_ = raw;
    return clamp_and_invert(count_, inverted_);
}

Status Encoder::reset()
{
    if (!started_) {
        return Status::Closed;
    }
    const EncoderRegs r = resolve_encoder(instance_);
    if (r.regs == nullptr) {
        return Status::Unsupported;
    }
    TIM_TypeDef* const t = r.regs;
    t->CR1 &= ~1u;
    t->CNT = 0;
    t->CR1 |= 1u;
    last_cnt_ = 0;
    count_ = 0;
    return Status::Ok;
}

} // namespace cogitor::hal::stm32
