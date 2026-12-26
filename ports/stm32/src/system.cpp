#include "cogitor/hal/system.hpp"

#include "chip.hpp"
#include "cogitor/hal/stm32.hpp"

#ifdef COGITOR_STM32_USE_FREERTOS
#include "FreeRTOS.h"
#include "task.h"
#endif

namespace {

using cogitor::hal::LogLevel;
using cogitor::hal::stm32::LogSink;

LogSink g_log_sink = nullptr;

#ifndef COGITOR_STM32_USE_FREERTOS

volatile uint32_t g_ticks_ms = 0;
bool g_timebase_ready = false;

#endif

} // namespace

#if !defined(COGITOR_STM32_USE_FREERTOS)
extern "C" {

#if defined(STM32H743xx)
__attribute__((weak)) uint32_t SystemCoreClock = 64000000u;
#else
__attribute__((weak)) uint32_t SystemCoreClock = 16000000u;
#endif

void SysTick_Handler(void)
{
    g_ticks_ms = g_ticks_ms + 1u;
}

} // extern "C"
#endif

namespace cogitor::hal {

namespace stm32 {

void timebase_init(uint32_t core_hz) noexcept
{
#ifdef COGITOR_STM32_USE_FREERTOS
    (void)core_hz;
#else
    const uint32_t hz = core_hz != 0u ? core_hz : SystemCoreClock;
    const uint32_t reload = hz / 1000u;
    if (reload == 0u || reload > 0x00FFFFFFu) {
        return;
    }
    if (SysTick_Config(reload) != 0u) {
        return;
    }
    g_timebase_ready = true;
#endif
}

uint32_t clock_now_ms() noexcept
{
#ifdef COGITOR_STM32_USE_FREERTOS
    return static_cast<uint32_t>((static_cast<uint64_t>(xTaskGetTickCount()) * 1000ull) /
                                 static_cast<uint64_t>(configTICK_RATE_HZ));
#else
    if (!g_timebase_ready) {
        timebase_init(0);
    }
    return g_ticks_ms;
#endif
}

void log_set_sink(LogSink sink) noexcept { g_log_sink = sink; }

} // namespace stm32

uint32_t now_ms() noexcept { return stm32::clock_now_ms(); }

uint64_t uptime_s() noexcept { return static_cast<uint64_t>(now_ms()) / 1000u; }

void delay_ms(uint32_t ms) noexcept
{
    if (ms == 0u) {
        return;
    }
    const uint32_t start = stm32::clock_now_ms();
    while (static_cast<uint32_t>(stm32::clock_now_ms() - start) < ms) {
    }
}

void reboot(uint32_t delay_ms) noexcept
{
    if (delay_ms > 0u) {
        const uint32_t start = stm32::clock_now_ms();
        while (static_cast<uint32_t>(stm32::clock_now_ms() - start) < delay_ms) {
        }
    }
    __disable_irq();
    NVIC_SystemReset();
    for (;;) {
    }
}

bool random(std::span<uint8_t> out) noexcept
{
    if (out.empty()) {
        return true;
    }
    RCC->AHB2ENR |= RCC_AHB2ENR_RNGEN;
    (void)RCC->AHB2ENR;

    constexpr uint32_t kRngEn = 0x4u;   // RNG_CR_RNGEN (bit 2 on both H7 and F4)
    constexpr uint32_t kReady = 0x1u;   // RNG_SR_DRDY
    constexpr uint32_t kErrors = 0x1Eu; // CECS, SECS, CEIS, SEIS

    RNG->CR |= kRngEn;
    for (size_t i = 0; i < out.size(); ++i) {
        bool ok = false;
        for (int attempt = 0; attempt < 3 && !ok; ++attempt) {
            uint32_t spins = 0;
            for (;;) {
                const uint32_t sr = RNG->SR;
                if ((sr & kReady) != 0u) {
                    out[i] = static_cast<uint8_t>(RNG->DR & 0xFFu);
                    ok = true;
                    break;
                }
                if ((sr & kErrors) != 0u || ++spins > 200000u) {
                    RNG->SR = 0u;
                    RNG->CR &= ~kRngEn;
                    RNG->CR |= kRngEn;
                    break;
                }
            }
        }
        if (!ok) {
            return false;
        }
    }
    return true;
}

void log_write(LogLevel level, std::string_view tag, std::string_view msg) noexcept
{
    if (g_log_sink != nullptr) {
        g_log_sink(level, tag, msg);
    }
}

} // namespace cogitor::hal
