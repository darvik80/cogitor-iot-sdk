#include "cogitor/hal/port.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>

#include "cogitor/hal/linux.hpp"

namespace {

using Clock = std::chrono::steady_clock;

struct LinuxLoopState {
    std::mutex mutex;
    std::condition_variable cv;
    bool signaled = false;
    Clock::time_point start = Clock::now();
};

LinuxLoopState& loop_state() noexcept
{
    static LinuxLoopState state;
    return state;
}

uint32_t hook_now_ms(void* ctx) noexcept
{
    auto& s = *static_cast<LinuxLoopState*>(ctx);
    return static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - s.start).count());
}

void hook_wait(void* ctx, uint32_t timeout_ms) noexcept
{
    auto& s = *static_cast<LinuxLoopState*>(ctx);
    std::unique_lock<std::mutex> lk(s.mutex);
    if (timeout_ms == cogitor::Loop::kWaitForever) {
        s.cv.wait(lk, [&s] { return s.signaled; });
    } else {
        s.cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&s] { return s.signaled; });
    }
    s.signaled = false;
}

void hook_wake(void* ctx) noexcept
{
    auto& s = *static_cast<LinuxLoopState*>(ctx);
    {
        std::lock_guard<std::mutex> lk(s.mutex);
        s.signaled = true;
    }
    s.cv.notify_all();
}

void hook_lock(void* ctx) noexcept
{
    static_cast<LinuxLoopState*>(ctx)->mutex.lock();
}

void hook_unlock(void* ctx) noexcept
{
    static_cast<LinuxLoopState*>(ctx)->mutex.unlock();
}

} // namespace

namespace cogitor::hal {

uint32_t linux::clock_now_ms() noexcept
{
    return hook_now_ms(&loop_state());
}

Loop::Hooks loop_hooks() noexcept
{
    Loop::Hooks hooks{};
    hooks.now_ms = &hook_now_ms;
    hooks.wait = &hook_wait;
    hooks.wake = &hook_wake;
    hooks.lock = &hook_lock;
    hooks.unlock = &hook_unlock;
    hooks.ctx = &loop_state();
    return hooks;
}

} // namespace cogitor::hal
