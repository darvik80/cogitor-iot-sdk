#pragma once

#include <cstdint>

#if defined(STM32H743xx)
#include "stm32h743xx.h"
#else
#include "stm32f4xx.h"
#endif

/// Minimal USART shim expected by netbridge's STM32 UART transport.
class Uart {
public:
    enum class Instance : uint8_t { Usart1, Usart2, Usart3, Uart4, Uart5, Usart6 };
    enum class RxMode : uint8_t { Polled, Interrupt, Dma };

    constexpr Uart(Instance instance, uint32_t pclk_hz) noexcept
        : instance_(instance), pclk_hz_(pclk_hz)
    {
    }

    void begin(uint32_t baud, RxMode rx = RxMode::Polled) const noexcept;
    void set_baud(uint32_t baud) const noexcept;

private:
    static USART_TypeDef* regs(Instance i) noexcept;
    static uint32_t div_for(uint32_t pclk_hz, uint32_t baud) noexcept;

    Instance instance_;
    uint32_t pclk_hz_;
};
