#include "cogitor/hal/port.hpp"

#include "cogitor/hal/esp32.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"

namespace {

using cogitor::Loop;

portMUX_TYPE g_lock = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t g_loop_task = nullptr;

void remember_loop_task() noexcept
{
    if (!xPortInIsrContext()) {
        g_loop_task = xTaskGetCurrentTaskHandle();
    }
}

TickType_t ms_to_ticks(uint32_t timeout_ms) noexcept
{
    const uint64_t ticks =
        (static_cast<uint64_t>(timeout_ms) * static_cast<uint64_t>(configTICK_RATE_HZ)) / 1000ull;
    if (ticks == 0ull) {
        return 1;
    }
    if (ticks > static_cast<uint64_t>(portMAX_DELAY)) {
        return portMAX_DELAY;
    }
    return static_cast<TickType_t>(ticks);
}

uint32_t hook_now_ms(void*) noexcept
{
    remember_loop_task();
    return cogitor::hal::esp32::clock_now_ms();
}

void hook_wait(void*, uint32_t timeout_ms) noexcept
{
    remember_loop_task();
    TickType_t ticks = portMAX_DELAY;
    if (timeout_ms != Loop::kWaitForever) {
        ticks = ms_to_ticks(timeout_ms);
    }
    ulTaskNotifyTake(pdTRUE, ticks);
}

void hook_wake(void*) noexcept
{
    const TaskHandle_t task = g_loop_task;
    if (task == nullptr) {
        return;
    }
    if (xPortInIsrContext()) {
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
    portENTER_CRITICAL_SAFE(&g_lock);
}

void hook_unlock(void*) noexcept
{
    portEXIT_CRITICAL_SAFE(&g_lock);
}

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
