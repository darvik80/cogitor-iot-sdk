#include "driver/uart.h"

#include <cstdarg>
#include <cstdio>
#include <string_view>

#include "cogitor/hal/system.hpp"
#include "FreeRTOS.h"
#include "task.h"
#include "kernel/rtos.h"
#include "log.h"
#include "net/net_link.h"

namespace kernel::rtos {

uint32_t ticks_ms() noexcept
{
    return cogitor::hal::now_ms();
}

void sleep_ms(uint32_t ms) noexcept
{
    if (ms == 0u) {
        taskYIELD();
        return;
    }
    TickType_t ticks = pdMS_TO_TICKS(ms);
    if (ticks == 0) {
        ticks = 1;
    }
    vTaskDelay(ticks);
}

} // namespace kernel::rtos

namespace nb_shim {

void log_write(LogLevel level, const char* module, const char* fmt, ...) noexcept
{
    char buf[160] = {};
    va_list args;
    va_start(args, fmt);
    (void)vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    cogitor::hal::LogLevel mapped = cogitor::hal::LogLevel::Info;
    switch (level) {
    case LogLevel::Trace:
    case LogLevel::Debug: mapped = cogitor::hal::LogLevel::Debug; break;
    case LogLevel::Info:  mapped = cogitor::hal::LogLevel::Info; break;
    case LogLevel::Warn:  mapped = cogitor::hal::LogLevel::Warn; break;
    case LogLevel::Crit:  mapped = cogitor::hal::LogLevel::Error; break;
    }
    cogitor::hal::log_write(mapped, module != nullptr ? module : "net",
                            std::string_view(buf));
}

} // namespace nb_shim

USART_TypeDef* Uart::regs(Instance i) noexcept
{
    switch (i) {
    case Instance::Usart1: return USART1;
    case Instance::Usart2: return USART2;
    case Instance::Usart3: return USART3;
    case Instance::Uart4:  return UART4;
    case Instance::Uart5:  return UART5;
    case Instance::Usart6: return USART6;
    }
    return nullptr;
}

uint32_t Uart::div_for(uint32_t pclk_hz, uint32_t baud) noexcept
{
    if (pclk_hz == 0u || baud == 0u) {
        return 0;
    }
    const uint64_t div = (static_cast<uint64_t>(pclk_hz) + baud / 2u) / baud;
    if (div == 0u || div > 0xFFFFu) {
        return 0;
    }
    return static_cast<uint32_t>(div);
}

void Uart::begin(uint32_t baud, RxMode rx) const noexcept
{
    USART_TypeDef* const u = regs(instance_);
    const uint32_t div = div_for(pclk_hz_, baud);
    if (u == nullptr || div == 0u) {
        return;
    }
    const bool over8 = div < 16u;
    const uint32_t brr = over8 ? (((div / 8u) << 4u) | (div % 8u)) : div;
    const bool dma = rx == RxMode::Dma;
    const bool irq = rx == RxMode::Interrupt;
#if defined(STM32H743xx)
    const uint32_t rx_enable = irq ? USART_CR1_RXNEIE_RXFNEIE
                                   : (dma ? USART_CR1_IDLEIE : 0u);
    u->CR1 = 0;
    u->CR2 = 0;
    u->CR3 = dma ? USART_CR3_DMAR : 0u;
    u->ICR = USART_ICR_ORECF;
    u->BRR = brr;
    u->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_UE | rx_enable |
             (over8 ? USART_CR1_OVER8 : 0u);
#else
    const uint32_t rx_enable = irq ? USART_CR1_RXNEIE
                                   : (dma ? USART_CR1_IDLEIE : 0u);
    u->CR1 = 0;
    u->CR2 = 0;
    u->CR3 = static_cast<uint16_t>(dma ? USART_CR3_DMAR : 0u);
    u->BRR = static_cast<uint16_t>(brr);
    u->CR1 = static_cast<uint16_t>(USART_CR1_TE | USART_CR1_RE | USART_CR1_UE |
                                   rx_enable | (over8 ? USART_CR1_OVER8 : 0u));
#endif
}

void Uart::set_baud(uint32_t baud) const noexcept
{
    USART_TypeDef* const u = regs(instance_);
    const uint32_t div = div_for(pclk_hz_, baud);
    if (u == nullptr || div == 0u) {
        return;
    }
    const bool over8 = div < 16u;
    const uint32_t brr = over8 ? (((div / 8u) << 4u) | (div % 8u)) : div;
#if defined(STM32H743xx)
    const uint32_t cr1 = u->CR1;
    u->CR1 = cr1 & ~USART_CR1_UE;
    u->BRR = brr;
    u->CR1 = (cr1 & ~(USART_CR1_OVER8 | USART_CR1_UE)) |
             (over8 ? USART_CR1_OVER8 : 0u) |
             (cr1 & USART_CR1_UE);
#else
    const uint32_t cr1 = u->CR1;
    u->CR1 = static_cast<uint16_t>(cr1 & ~USART_CR1_UE);
    u->BRR = static_cast<uint16_t>(brr);
    u->CR1 = static_cast<uint16_t>((cr1 & ~(USART_CR1_OVER8 | USART_CR1_UE)) |
                                   (over8 ? USART_CR1_OVER8 : 0u) |
                                   (cr1 & USART_CR1_UE));
#endif
}

#if !NETLINK_TRANSPORT_SPI
extern "C" {
void USART3_IRQHandler(void);
__attribute__((weak)) void USART3_IRQHandler(void)
{
    net::NetLink::uart_isr();
}
}
#endif
