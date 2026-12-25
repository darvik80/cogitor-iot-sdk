#include "cogitor/hal/port.hpp"

#include "chip.hpp"

#ifdef COGITOR_STM32_USE_FREERTOS
#include "FreeRTOS.h"
#include "task.h"
#endif

namespace {

#ifdef COGITOR_STM32_USE_FREERTOS

TaskHandle_t g_loop_task = nullptr;
uint32_t g_crit_saved = 0;

void remember_loop_task() noexcept { g_loop_task = xTaskGetCurrentTaskHandle(); }

uint32_t hook_now_ms(void*) noexcept
{
    remember_loop_task();
    return static_cast<uint32_t>((static_cast<uint64_t>(xTaskGetTickCount()) * 1000ull) /
                                 static_cast<uint64_t>(configTICK_RATE_HZ));
}

void hook_wait(void*, uint32_t timeout_ms) noexcept
{
    remember_loop_task();
    TickType_t ticks = portMAX_DELAY;
    if (timeout_ms != cogitor::Loop::kWaitForever) {
        ticks = pdMS_TO_TICKS(timeout_ms);
        if (timeout_ms > 0 && ticks == 0) {
            ticks = 1;
        }
    }
    ulTaskNotifyTake(pdTRUE, ticks);
}

void hook_wake(void*) noexcept
{
    const TaskHandle_t task = g_loop_task;
    if (task == nullptr) {
        return;
    }
    if (xPortIsInsideInterrupt() != pdFALSE) {
        BaseType_t woken = pdFALSE;
        vTaskNotifyGiveFromISR(task, &woken);
        portYIELD_FROM_ISR(woken);
    } else {
        xTaskNotifyGive(task);
    }
}

void hook_lock(void*) noexcept
{
    remember_loop_task();
    if (xPortIsInsideInterrupt() != pdFALSE) {
        g_crit_saved = taskENTER_CRITICAL_FROM_ISR();
    } else {
        taskENTER_CRITICAL();
    }
}

void hook_unlock(void*) noexcept
{
    if (xPortIsInsideInterrupt() != pdFALSE) {
        taskEXIT_CRITICAL_FROM_ISR(g_crit_saved);
    } else {
        taskEXIT_CRITICAL();
    }
}

#else

volatile bool g_signaled = false;
uint32_t g_saved_primask = 0;

uint32_t hook_now_ms(void*) noexcept
{
    return cogitor::hal::stm32::clock_now_ms();
}

void hook_wait(void*, uint32_t timeout_ms) noexcept
{
    if (g_signaled) {
        g_signaled = false;
        return;
    }
    const uint32_t start = cogitor::hal::stm32::clock_now_ms();
    for (;;) {
        const uint32_t primask = __get_PRIMASK();
        __disable_irq();
        if (g_signaled) {
            g_signaled = false;
            __set_PRIMASK(primask);
            return;
        }
        if (timeout_ms != cogitor::Loop::kWaitForever &&
            static_cast<uint32_t>(cogitor::hal::stm32::clock_now_ms() - start) >= timeout_ms) {
            __set_PRIMASK(primask);
            return;
        }
        __WFI();
        __set_PRIMASK(primask);
    }
}

void hook_wake(void*) noexcept { g_signaled = true; }

void hook_lock(void*) noexcept
{
    g_saved_primask = __get_PRIMASK();
    __disable_irq();
}

void hook_unlock(void*) noexcept
{
    __set_PRIMASK(g_saved_primask);
}

#endif

} // namespace

namespace cogitor::hal {

Loop::Hooks loop_hooks() noexcept
{
    Loop::Hooks hooks{};
    hooks.now_ms = &hook_now_ms;
    hooks.wait = &hook_wait;
    hooks.wake = &hook_wake;
    hooks.lock = &hook_lock;
    hooks.unlock = &hook_unlock;
    hooks.ctx = nullptr;
    return hooks;
}

} // namespace cogitor::hal
