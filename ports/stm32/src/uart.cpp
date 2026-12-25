#include "cogitor/hal/stm32.hpp"

#include "chip.hpp"

namespace cogitor::hal::stm32 {

namespace {

struct UartRegs {
    USART_TypeDef* regs = nullptr;
    uint32_t apb1_bit = 0;
    uint32_t apb2_bit = 0;
};

UartRegs resolve_instance(Uart::Instance inst) noexcept
{
    switch (inst) {
    case Uart::Instance::Usart1: return {USART1, 0u, 1u << 4};
    case Uart::Instance::Usart2: return {USART2, 1u << 17, 0u};
    case Uart::Instance::Usart3: return {USART3, 1u << 18, 0u};
    case Uart::Instance::Uart4:  return {UART4, 1u << 19, 0u};
    case Uart::Instance::Uart5:  return {UART5, 1u << 20, 0u};
    case Uart::Instance::Usart6: return {USART6, 0u, 1u << 5};
#if defined(STM32H743xx)
    case Uart::Instance::Uart7:  return {UART7, 1u << 30, 0u};
    case Uart::Instance::Uart8:  return {UART8, 1u << 31, 0u};
#else
    case Uart::Instance::Uart7:
    case Uart::Instance::Uart8:  return {};
#endif
    }
    return {};
}

void enable_uart_clock(const UartRegs& r) noexcept
{
#if defined(STM32H743xx)
    if (r.apb1_bit != 0u) {
        RCC->APB1LENR |= r.apb1_bit;
        (void)RCC->APB1LENR;
    }
#else
    if (r.apb1_bit != 0u) {
        RCC->APB1ENR |= r.apb1_bit;
        (void)RCC->APB1ENR;
    }
#endif
    if (r.apb2_bit != 0u) {
        RCC->APB2ENR |= r.apb2_bit;
        (void)RCC->APB2ENR;
    }
}

bool tx_empty(USART_TypeDef* u) noexcept
{
#if defined(STM32H743xx)
    return (u->ISR & USART_ISR_TXE_TXFNF) != 0u;
#else
    return (u->SR & USART_SR_TXE) != 0u;
#endif
}

bool tx_complete(USART_TypeDef* u) noexcept
{
#if defined(STM32H743xx)
    return (u->ISR & USART_ISR_TC) != 0u;
#else
    return (u->SR & USART_SR_TC) != 0u;
#endif
}

void tx_byte(USART_TypeDef* u, uint8_t byte) noexcept
{
#if defined(STM32H743xx)
    u->TDR = byte;
#else
    u->DR = byte;
#endif
}

bool rx_byte(USART_TypeDef* u, uint8_t& out) noexcept
{
#if defined(STM32H743xx)
    const uint32_t isr = u->ISR;
    if ((isr & (USART_ISR_RXNE_RXFNE | USART_ISR_ORE)) == 0u) {
        return false;
    }
    const uint8_t data = static_cast<uint8_t>(u->RDR);
    if ((isr & USART_ISR_ORE) != 0u) {
        u->ICR = USART_ICR_ORECF;
    }
    if ((isr & USART_ISR_RXNE_RXFNE) == 0u) {
        return false;
    }
    out = data;
    return true;
#else
    const uint32_t sr = u->SR;
    if ((sr & (USART_SR_RXNE | USART_SR_ORE)) == 0u) {
        return false;
    }
    const uint8_t data = static_cast<uint8_t>(u->DR);
    if ((sr & USART_SR_RXNE) == 0u) {
        return false;
    }
    out = data;
    return true;
#endif
}

} // namespace

Status Uart::begin(uint32_t baud)
{
    started_ = false;
    if (baud == 0u || pclk_hz_ == 0u) {
        return Status::InvalidArg;
    }
    const UartRegs r = resolve_instance(instance_);
    if (r.regs == nullptr) {
        return Status::Unsupported;
    }

    const uint64_t div = (static_cast<uint64_t>(pclk_hz_) + baud / 2u) / baud;
    if (div == 0u) {
        return Status::InvalidArg;
    }
    const bool over8 = div < 16u;
    if (!over8 && div > 0xFFFFu) {
        return Status::Unsupported;
    }
    const uint32_t brr = over8
        ? ((static_cast<uint32_t>(div) / 8u) << 4u) | (static_cast<uint32_t>(div) % 8u)
        : static_cast<uint32_t>(div);

    enable_uart_clock(r);
    USART_TypeDef* const u = r.regs;
    u->CR1 = 0;
    u->CR2 = 0;
    u->CR3 = 0;
#if defined(STM32H743xx)
    u->ICR = USART_ICR_ORECF;
    u->BRR = brr;
    u->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_UE |
             (over8 ? USART_CR1_OVER8 : 0u);
#else
    u->BRR = brr;
    u->CR1 = static_cast<uint16_t>(USART_CR1_TE | USART_CR1_RE | USART_CR1_UE |
                                   (over8 ? USART_CR1_OVER8 : 0u));
#endif
    started_ = true;
    return Status::Ok;
}

bool Uart::write(std::span<const uint8_t> data)
{
    if (!started_) {
        return false;
    }
    const UartRegs r = resolve_instance(instance_);
    if (r.regs == nullptr) {
        return false;
    }
    USART_TypeDef* const u = r.regs;
    for (size_t i = 0; i < data.size(); ++i) {
        uint32_t spins = 0;
        while (!tx_empty(u)) {
            if (++spins > 1000000u) {
                return false;
            }
        }
        tx_byte(u, data[i]);
    }
    uint32_t spins = 0;
    while (!tx_complete(u)) {
        if (++spins > 1000000u) {
            return false;
        }
    }
    return true;
}

Result<size_t> Uart::read(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    if (!started_) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return size_t{0};
    }
    const UartRegs r = resolve_instance(instance_);
    if (r.regs == nullptr) {
        return Status::Closed;
    }
    USART_TypeDef* const u = r.regs;
    const uint32_t start = clock_now_ms();
    size_t count = 0;
    for (;;) {
        uint8_t byte = 0;
        while (count < dst.size() && rx_byte(u, byte)) {
            dst[count++] = byte;
        }
        if (count > 0u) {
            return count;
        }
        if (timeout_ms == 0u ||
            static_cast<uint32_t>(clock_now_ms() - start) >= timeout_ms) {
            return size_t{0};
        }
    }
}

} // namespace cogitor::hal::stm32
