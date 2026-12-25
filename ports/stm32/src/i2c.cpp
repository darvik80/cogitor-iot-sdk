#include "cogitor/hal/stm32.hpp"

#include "chip.hpp"

namespace cogitor::hal::stm32 {

namespace {

constexpr uint32_t kI2cSpinLimit = 2000000u;

#if defined(STM32H743xx)

constexpr uint32_t kH7IcrAll = I2C_ICR_ADDRCF | I2C_ICR_NACKCF | I2C_ICR_STOPCF |
                               I2C_ICR_BERRCF | I2C_ICR_ARLOCF | I2C_ICR_OVRCF |
                               I2C_ICR_TIMOUTCF;
constexpr uint32_t kH7ErrorFlags = I2C_ISR_NACKF | I2C_ISR_BERR | I2C_ISR_ARLO |
                                   I2C_ISR_OVR | I2C_ISR_TIMEOUT;

I2C_TypeDef* resolve_i2c(I2c::Instance inst) noexcept
{
    switch (inst) {
    case I2c::Instance::I2c1:
        RCC->APB1LENR |= RCC_APB1LENR_I2C1EN;
        (void)RCC->APB1LENR;
        return I2C1;
    case I2c::Instance::I2c2:
        RCC->APB1LENR |= RCC_APB1LENR_I2C2EN;
        (void)RCC->APB1LENR;
        return I2C2;
    case I2c::Instance::I2c3:
        RCC->APB1LENR |= RCC_APB1LENR_I2C3EN;
        (void)RCC->APB1LENR;
        return I2C3;
    case I2c::Instance::I2c4:
        RCC->APB4ENR |= RCC_APB4ENR_I2C4EN;
        (void)RCC->APB4ENR;
        return I2C4;
    }
    return nullptr;
}

bool h7_wait_idle(I2C_TypeDef* i2c) noexcept
{
    uint32_t spins = kI2cSpinLimit;
    while ((i2c->ISR & I2C_ISR_BUSY) != 0u) {
        if (--spins == 0u) {
            return false;
        }
    }
    return true;
}

Status h7_wait_isr(I2C_TypeDef* i2c, uint32_t want) noexcept
{
    uint32_t spins = kI2cSpinLimit;
    for (;;) {
        const uint32_t isr = i2c->ISR;
        if ((isr & kH7ErrorFlags) != 0u) {
            if ((isr & I2C_ISR_NACKF) != 0u) {
                i2c->ICR = I2C_ICR_NACKCF | I2C_ICR_STOPCF;
                return Status::NotFound;
            }
            if ((isr & I2C_ISR_TIMEOUT) != 0u) {
                i2c->ICR = kH7IcrAll;
                return Status::Timeout;
            }
            i2c->ICR = kH7IcrAll;
            return Status::IoError;
        }
        if ((isr & want) != 0u) {
            return Status::Ok;
        }
        if (--spins == 0u) {
            i2c->ICR = kH7IcrAll;
            return Status::Timeout;
        }
    }
}

Status h7_begin(I2C_TypeDef* i2c, uint32_t pclk_hz, uint32_t clock_hz)
{
    if (i2c == nullptr) {
        return Status::Unsupported;
    }
    if (pclk_hz == 0u || clock_hz == 0u || clock_hz > 1000000u) {
        return Status::InvalidArg;
    }
    const uint64_t denom = static_cast<uint64_t>(clock_hz) * 100ull;
    uint64_t p = (static_cast<uint64_t>(pclk_hz) + denom - 1u) / denom;
    if (p == 0u) {
        p = 1u;
    }
    if (p > 16u) {
        return Status::Unsupported;
    }
    const uint32_t presc = static_cast<uint32_t>(p - 1u);
    const uint32_t tick_hz = pclk_hz / (presc + 1u);
    uint32_t period = tick_hz / clock_hz;
    if (period < 8u) {
        period = 8u;
    }
    if (period > 510u) {
        return Status::Unsupported;
    }
    const bool fast = clock_hz > 100000u;
    uint32_t sclh = fast ? (period * 3u / 10u) : (period * 45u / 100u);
    if (sclh < 3u) {
        sclh = 3u;
    }
    uint32_t scll = period - sclh;
    if (scll < 3u) {
        scll = 3u;
    }
    if (sclh > 255u || scll > 255u) {
        return Status::Unsupported;
    }
    const uint64_t tick_ns = (static_cast<uint64_t>(presc + 1u) * 1000000000ull) / pclk_hz;
    if (tick_ns == 0u) {
        return Status::Unsupported;
    }
    uint32_t scl_del = static_cast<uint32_t>((300ull + tick_ns - 1u) / tick_ns);
    uint32_t sda_del = static_cast<uint32_t>((100ull + tick_ns - 1u) / tick_ns);
    if (scl_del > 15u) {
        scl_del = 15u;
    }
    if (sda_del > 15u) {
        sda_del = 15u;
    }

    i2c->CR1 &= ~I2C_CR1_PE;
    if (!h7_wait_idle(i2c)) {
        return Status::Busy;
    }
    i2c->TIMINGR = (presc << I2C_TIMINGR_PRESC_Pos) |
                   (scl_del << I2C_TIMINGR_SCLDEL_Pos) |
                   (sda_del << I2C_TIMINGR_SDADEL_Pos) |
                   (sclh << I2C_TIMINGR_SCLH_Pos) |
                   (scll << I2C_TIMINGR_SCLL_Pos);
    i2c->ICR = kH7IcrAll;
    i2c->CR1 |= I2C_CR1_PE;
    return Status::Ok;
}

Status h7_write(I2C_TypeDef* i2c, uint8_t address, std::span<const uint8_t> data)
{
    if (!h7_wait_idle(i2c)) {
        return Status::Busy;
    }
    i2c->ICR = kH7IcrAll;
    if (data.empty()) {
        i2c->CR2 = (static_cast<uint32_t>(address) << 1) | I2C_CR2_START | I2C_CR2_AUTOEND;
        Status st = h7_wait_isr(i2c, I2C_ISR_STOPF | I2C_ISR_TC);
        if (st != Status::Ok) {
            return st;
        }
        if ((i2c->ISR & I2C_ISR_STOPF) == 0u) {
            i2c->CR2 |= I2C_CR2_STOP;
            st = h7_wait_isr(i2c, I2C_ISR_STOPF);
            if (st != Status::Ok) {
                return st;
            }
        }
        i2c->ICR = I2C_ICR_STOPCF | I2C_ICR_NACKCF;
        return Status::Ok;
    }

    size_t offset = 0;
    bool first = true;
    while (offset < data.size()) {
        const size_t remaining = data.size() - offset;
        const uint32_t chunk = remaining > 255u ? 255u : static_cast<uint32_t>(remaining);
        const bool last = (offset + chunk) == data.size();
        uint32_t cr2 = (static_cast<uint32_t>(address) << 1) |
                       (chunk << I2C_CR2_NBYTES_Pos);
        if (first) {
            cr2 |= I2C_CR2_START;
        }
        if (last) {
            cr2 |= I2C_CR2_AUTOEND;
        } else {
            cr2 |= I2C_CR2_RELOAD;
        }
        i2c->CR2 = cr2;
        for (uint32_t i = 0; i < chunk; ++i) {
            const Status st = h7_wait_isr(i2c, I2C_ISR_TXIS);
            if (st != Status::Ok) {
                return st;
            }
            i2c->TXDR = data[offset + i];
        }
        offset += chunk;
        first = false;
        if (!last) {
            const Status st = h7_wait_isr(i2c, I2C_ISR_TCR);
            if (st != Status::Ok) {
                return st;
            }
        }
    }
    Status st = h7_wait_isr(i2c, I2C_ISR_STOPF);
    if (st != Status::Ok) {
        return st;
    }
    i2c->ICR = I2C_ICR_STOPCF | I2C_ICR_NACKCF;
    return Status::Ok;
}

Status h7_read(I2C_TypeDef* i2c, uint8_t address, std::span<uint8_t> dst)
{
    if (dst.empty()) {
        return Status::Ok;
    }
    if (!h7_wait_idle(i2c)) {
        return Status::Busy;
    }
    i2c->ICR = kH7IcrAll;

    size_t offset = 0;
    bool first = true;
    while (offset < dst.size()) {
        const size_t remaining = dst.size() - offset;
        const uint32_t chunk = remaining > 255u ? 255u : static_cast<uint32_t>(remaining);
        const bool last = (offset + chunk) == dst.size();
        uint32_t cr2 = (static_cast<uint32_t>(address) << 1) | I2C_CR2_RD_WRN |
                       (chunk << I2C_CR2_NBYTES_Pos);
        if (first) {
            cr2 |= I2C_CR2_START;
        }
        if (last) {
            cr2 |= I2C_CR2_AUTOEND;
        } else {
            cr2 |= I2C_CR2_RELOAD;
        }
        i2c->CR2 = cr2;
        for (uint32_t i = 0; i < chunk; ++i) {
            const Status st = h7_wait_isr(i2c, I2C_ISR_RXNE);
            if (st != Status::Ok) {
                return st;
            }
            dst[offset + i] = static_cast<uint8_t>(i2c->RXDR);
        }
        offset += chunk;
        first = false;
        if (!last) {
            const Status st = h7_wait_isr(i2c, I2C_ISR_TCR);
            if (st != Status::Ok) {
                return st;
            }
        }
    }
    Status st = h7_wait_isr(i2c, I2C_ISR_STOPF);
    if (st != Status::Ok) {
        return st;
    }
    i2c->ICR = I2C_ICR_STOPCF | I2C_ICR_NACKCF;
    return Status::Ok;
}

Status h7_write_read(I2C_TypeDef* i2c, uint8_t address, std::span<const uint8_t> tx,
                     std::span<uint8_t> rx)
{
    if (!h7_wait_idle(i2c)) {
        return Status::Busy;
    }
    i2c->ICR = kH7IcrAll;

    size_t offset = 0;
    bool first = true;
    while (offset < tx.size()) {
        const size_t remaining = tx.size() - offset;
        const uint32_t chunk = remaining > 255u ? 255u : static_cast<uint32_t>(remaining);
        const bool last = (offset + chunk) == tx.size();
        uint32_t cr2 = (static_cast<uint32_t>(address) << 1) |
                       (chunk << I2C_CR2_NBYTES_Pos);
        if (first) {
            cr2 |= I2C_CR2_START;
        }
        if (!last) {
            cr2 |= I2C_CR2_RELOAD;
        }
        i2c->CR2 = cr2;
        for (uint32_t i = 0; i < chunk; ++i) {
            const Status st = h7_wait_isr(i2c, I2C_ISR_TXIS);
            if (st != Status::Ok) {
                return st;
            }
            i2c->TXDR = tx[offset + i];
        }
        offset += chunk;
        first = false;
        if (!last) {
            const Status st = h7_wait_isr(i2c, I2C_ISR_TCR);
            if (st != Status::Ok) {
                return st;
            }
        }
    }
    Status st = h7_wait_isr(i2c, I2C_ISR_TC);
    if (st != Status::Ok) {
        return st;
    }

    offset = 0;
    first = true;
    while (offset < rx.size()) {
        const size_t remaining = rx.size() - offset;
        const uint32_t chunk = remaining > 255u ? 255u : static_cast<uint32_t>(remaining);
        const bool last = (offset + chunk) == rx.size();
        uint32_t cr2 = (static_cast<uint32_t>(address) << 1) | I2C_CR2_RD_WRN |
                       (chunk << I2C_CR2_NBYTES_Pos);
        if (first) {
            cr2 |= I2C_CR2_START;
        }
        if (last) {
            cr2 |= I2C_CR2_AUTOEND;
        } else {
            cr2 |= I2C_CR2_RELOAD;
        }
        i2c->CR2 = cr2;
        for (uint32_t i = 0; i < chunk; ++i) {
            const Status s = h7_wait_isr(i2c, I2C_ISR_RXNE);
            if (s != Status::Ok) {
                return s;
            }
            rx[offset + i] = static_cast<uint8_t>(i2c->RXDR);
        }
        offset += chunk;
        first = false;
        if (!last) {
            const Status s = h7_wait_isr(i2c, I2C_ISR_TCR);
            if (s != Status::Ok) {
                return s;
            }
        }
    }
    st = h7_wait_isr(i2c, I2C_ISR_STOPF);
    if (st != Status::Ok) {
        return st;
    }
    i2c->ICR = I2C_ICR_STOPCF | I2C_ICR_NACKCF;
    return Status::Ok;
}

#else

constexpr uint16_t kF4ErrorMask = static_cast<uint16_t>(I2C_SR1_AF | I2C_SR1_BERR |
                                                         I2C_SR1_ARLO | I2C_SR1_OVR);
constexpr uint16_t kF4DataErrors = static_cast<uint16_t>(I2C_SR1_BERR | I2C_SR1_ARLO |
                                                         I2C_SR1_OVR);

I2C_TypeDef* resolve_i2c(I2c::Instance inst) noexcept
{
    switch (inst) {
    case I2c::Instance::I2c1:
        RCC->APB1ENR |= RCC_APB1ENR_I2C1EN;
        (void)RCC->APB1ENR;
        return I2C1;
    case I2c::Instance::I2c2:
        RCC->APB1ENR |= RCC_APB1ENR_I2C2EN;
        (void)RCC->APB1ENR;
        return I2C2;
    case I2c::Instance::I2c3:
        RCC->APB1ENR |= RCC_APB1ENR_I2C3EN;
        (void)RCC->APB1ENR;
        return I2C3;
    case I2c::Instance::I2c4:
        return nullptr;
    }
    return nullptr;
}

void f4_clear_errors(I2C_TypeDef* i2c) noexcept
{
    i2c->SR1 = static_cast<uint16_t>(i2c->SR1 & static_cast<uint16_t>(~kF4ErrorMask));
    (void)i2c->SR1;
    (void)i2c->SR2;
}

Status f4_wait_sr1(I2C_TypeDef* i2c, uint16_t want, uint16_t errors) noexcept
{
    uint32_t spins = kI2cSpinLimit;
    for (;;) {
        const uint16_t sr1 = i2c->SR1;
        if ((sr1 & errors) != 0u) {
            if ((sr1 & I2C_SR1_AF) != 0u) {
                i2c->SR1 = static_cast<uint16_t>(sr1 & static_cast<uint16_t>(~I2C_SR1_AF));
                i2c->CR1 |= I2C_CR1_STOP;
                return Status::NotFound;
            }
            i2c->SR1 = static_cast<uint16_t>(sr1 & static_cast<uint16_t>(~kF4DataErrors));
            i2c->CR1 |= I2C_CR1_STOP;
            return Status::IoError;
        }
        if ((sr1 & want) != 0u) {
            return Status::Ok;
        }
        if (--spins == 0u) {
            i2c->CR1 |= I2C_CR1_STOP;
            return Status::Timeout;
        }
    }
}

Status f4_wait_not_busy(I2C_TypeDef* i2c) noexcept
{
    uint32_t spins = kI2cSpinLimit;
    while ((i2c->SR2 & I2C_SR2_BUSY) != 0u) {
        if (--spins == 0u) {
            return Status::Busy;
        }
    }
    return Status::Ok;
}

Status f4_start_addr(I2C_TypeDef* i2c, uint8_t address, bool read) noexcept
{
    uint32_t spins = kI2cSpinLimit;
    while ((i2c->SR2 & I2C_SR2_BUSY) != 0u) {
        if (--spins == 0u) {
            return Status::Busy;
        }
    }
    f4_clear_errors(i2c);
    i2c->CR1 |= I2C_CR1_START;
    Status st = f4_wait_sr1(i2c, I2C_SR1_SB, static_cast<uint16_t>(I2C_SR1_BERR | I2C_SR1_ARLO));
    if (st != Status::Ok) {
        return st;
    }
    const uint16_t addr_byte = static_cast<uint16_t>(
        (static_cast<uint16_t>(address) << 1) | (read ? 1u : 0u));
    i2c->DR = addr_byte;
    return f4_wait_sr1(i2c, I2C_SR1_ADDR,
                       static_cast<uint16_t>(I2C_SR1_AF | I2C_SR1_BERR | I2C_SR1_ARLO));
}

Status f4_read_after_addr(I2C_TypeDef* i2c, std::span<uint8_t> dst) noexcept
{
    const size_t n = dst.size();
    if (n == 0) {
        (void)i2c->SR1;
        (void)i2c->SR2;
        i2c->CR1 |= I2C_CR1_STOP;
        return f4_wait_not_busy(i2c);
    }
    if (n == 1) {
        i2c->CR1 &= static_cast<uint16_t>(~static_cast<uint16_t>(I2C_CR1_ACK | I2C_CR1_POS));
        (void)i2c->SR1;
        (void)i2c->SR2;
        i2c->CR1 |= I2C_CR1_STOP;
        Status st = f4_wait_sr1(i2c, I2C_SR1_RXNE, kF4DataErrors);
        if (st != Status::Ok) {
            return st;
        }
        dst[0] = static_cast<uint8_t>(i2c->DR);
        return f4_wait_not_busy(i2c);
    }
    if (n == 2) {
        i2c->CR1 |= I2C_CR1_POS;
        i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_ACK);
        (void)i2c->SR1;
        (void)i2c->SR2;
        Status st = f4_wait_sr1(i2c, I2C_SR1_BTF, kF4DataErrors);
        if (st != Status::Ok) {
            i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_POS);
            return st;
        }
        i2c->CR1 |= I2C_CR1_STOP;
        st = f4_wait_sr1(i2c, I2C_SR1_RXNE, kF4DataErrors);
        if (st != Status::Ok) {
            i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_POS);
            return st;
        }
        dst[0] = static_cast<uint8_t>(i2c->DR);
        st = f4_wait_sr1(i2c, I2C_SR1_RXNE, kF4DataErrors);
        if (st != Status::Ok) {
            i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_POS);
            return st;
        }
        dst[1] = static_cast<uint8_t>(i2c->DR);
        i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_POS);
        return f4_wait_not_busy(i2c);
    }

    (void)i2c->SR1;
    (void)i2c->SR2;
    size_t remaining = n;
    while (remaining > 3u) {
        const Status st = f4_wait_sr1(i2c, I2C_SR1_RXNE, kF4DataErrors);
        if (st != Status::Ok) {
            return st;
        }
        dst[n - remaining] = static_cast<uint8_t>(i2c->DR);
        --remaining;
    }
    Status st = f4_wait_sr1(i2c, I2C_SR1_BTF, kF4DataErrors);
    if (st != Status::Ok) {
        return st;
    }
    i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_ACK);
    i2c->CR1 |= I2C_CR1_STOP;
    while (remaining > 0u) {
        st = f4_wait_sr1(i2c, I2C_SR1_RXNE, kF4DataErrors);
        if (st != Status::Ok) {
            return st;
        }
        dst[n - remaining] = static_cast<uint8_t>(i2c->DR);
        --remaining;
    }
    return f4_wait_not_busy(i2c);
}

Status f4_begin(I2C_TypeDef* i2c, uint32_t pclk_hz, uint32_t clock_hz)
{
    if (i2c == nullptr) {
        return Status::Unsupported;
    }
    if (pclk_hz < 2000000u || pclk_hz > 42000000u || clock_hz == 0u) {
        return Status::InvalidArg;
    }
    if (clock_hz > 400000u) {
        return Status::Unsupported;
    }
    const uint32_t freq = pclk_hz / 1000000u;
    const bool fast = clock_hz > 100000u;
    uint32_t ccr = 0;
    uint32_t trise = 0;
    if (fast) {
        ccr = pclk_hz / (clock_hz * 3u);
        if (ccr == 0u) {
            ccr = 1u;
        }
        if (ccr > 0x0FFFu) {
            return Status::Unsupported;
        }
        trise = (freq * 3u) / 10u + 1u;
    } else {
        ccr = pclk_hz / (clock_hz * 2u);
        if (ccr < 4u) {
            ccr = 4u;
        }
        if (ccr > 0x0FFFu) {
            return Status::Unsupported;
        }
        trise = freq + 1u;
    }
    i2c->CR1 |= I2C_CR1_SWRST;
    i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_SWRST);
    i2c->CR2 = static_cast<uint16_t>(freq & I2C_CR2_FREQ);
    i2c->CCR = static_cast<uint16_t>((fast ? I2C_CCR_FS : 0u) | ccr);
    i2c->TRISE = static_cast<uint8_t>(trise & I2C_TRISE_TRISE);
    i2c->CR1 |= I2C_CR1_PE;
    return Status::Ok;
}

Status f4_write(I2C_TypeDef* i2c, uint8_t address, std::span<const uint8_t> data)
{
    i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_POS);
    Status st = f4_start_addr(i2c, address, false);
    if (st != Status::Ok) {
        return st;
    }
    (void)i2c->SR1;
    (void)i2c->SR2;
    if (data.empty()) {
        i2c->CR1 |= I2C_CR1_STOP;
        return f4_wait_not_busy(i2c);
    }
    for (size_t i = 0; i < data.size(); ++i) {
        st = f4_wait_sr1(i2c, I2C_SR1_TXE, kF4ErrorMask);
        if (st != Status::Ok) {
            return st;
        }
        i2c->DR = data[i];
    }
    st = f4_wait_sr1(i2c, I2C_SR1_BTF, kF4ErrorMask);
    if (st != Status::Ok) {
        return st;
    }
    i2c->CR1 |= I2C_CR1_STOP;
    return f4_wait_not_busy(i2c);
}

Status f4_read(I2C_TypeDef* i2c, uint8_t address, std::span<uint8_t> dst)
{
    i2c->CR1 |= I2C_CR1_ACK;
    i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_POS);
    Status st = f4_start_addr(i2c, address, true);
    if (st != Status::Ok) {
        return st;
    }
    return f4_read_after_addr(i2c, dst);
}

Status f4_write_read(I2C_TypeDef* i2c, uint8_t address, std::span<const uint8_t> tx,
                     std::span<uint8_t> rx)
{
    i2c->CR1 |= I2C_CR1_ACK;
    i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_POS);
    Status st = f4_start_addr(i2c, address, false);
    if (st != Status::Ok) {
        return st;
    }
    (void)i2c->SR1;
    (void)i2c->SR2;
    for (size_t i = 0; i < tx.size(); ++i) {
        st = f4_wait_sr1(i2c, I2C_SR1_TXE, kF4ErrorMask);
        if (st != Status::Ok) {
            return st;
        }
        i2c->DR = tx[i];
    }
    st = f4_wait_sr1(i2c, I2C_SR1_BTF, kF4ErrorMask);
    if (st != Status::Ok) {
        return st;
    }
    i2c->CR1 |= I2C_CR1_ACK;
    i2c->CR1 &= static_cast<uint16_t>(~I2C_CR1_POS);
    i2c->CR1 |= I2C_CR1_START;
    st = f4_wait_sr1(i2c, I2C_SR1_SB, static_cast<uint16_t>(I2C_SR1_BERR | I2C_SR1_ARLO));
    if (st != Status::Ok) {
        return st;
    }
    i2c->DR = static_cast<uint16_t>((static_cast<uint16_t>(address) << 1) | 1u);
    st = f4_wait_sr1(i2c, I2C_SR1_ADDR,
                     static_cast<uint16_t>(I2C_SR1_AF | I2C_SR1_BERR | I2C_SR1_ARLO));
    if (st != Status::Ok) {
        return st;
    }
    return f4_read_after_addr(i2c, rx);
}

#endif

} // namespace

Status I2c::begin(const I2cConfig& cfg)
{
    started_ = false;
    if (cfg.clock_hz == 0u || pclk_hz_ == 0u) {
        return Status::InvalidArg;
    }
    I2C_TypeDef* i2c = resolve_i2c(instance_);
#if defined(STM32H743xx)
    const Status st = h7_begin(i2c, pclk_hz_, cfg.clock_hz);
#else
    const Status st = f4_begin(i2c, pclk_hz_, cfg.clock_hz);
#endif
    if (st != Status::Ok) {
        return st;
    }
    started_ = true;
    return Status::Ok;
}

Status I2c::write(uint8_t address, std::span<const uint8_t> data)
{
    if (!started_) {
        return Status::Closed;
    }
    if (address > 0x7Fu) {
        return Status::InvalidArg;
    }
    I2C_TypeDef* i2c = resolve_i2c(instance_);
#if defined(STM32H743xx)
    return h7_write(i2c, address, data);
#else
    return f4_write(i2c, address, data);
#endif
}

Status I2c::read(uint8_t address, std::span<uint8_t> dst)
{
    if (!started_) {
        return Status::Closed;
    }
    if (address > 0x7Fu) {
        return Status::InvalidArg;
    }
    if (dst.empty()) {
        return Status::Ok;
    }
    I2C_TypeDef* i2c = resolve_i2c(instance_);
#if defined(STM32H743xx)
    return h7_read(i2c, address, dst);
#else
    return f4_read(i2c, address, dst);
#endif
}

Status I2c::write_read(uint8_t address, std::span<const uint8_t> tx,
                      std::span<uint8_t> rx)
{
    if (!started_) {
        return Status::Closed;
    }
    if (address > 0x7Fu) {
        return Status::InvalidArg;
    }
    if (tx.empty() && rx.empty()) {
        return write(address, {});
    }
    if (rx.empty()) {
        return write(address, tx);
    }
    if (tx.empty()) {
        return read(address, rx);
    }
    I2C_TypeDef* i2c = resolve_i2c(instance_);
#if defined(STM32H743xx)
    return h7_write_read(i2c, address, tx, rx);
#else
    return f4_write_read(i2c, address, tx, rx);
#endif
}

} // namespace cogitor::hal::stm32
