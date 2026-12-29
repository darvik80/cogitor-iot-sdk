#pragma once

#include <cstdint>

#include "cogitor/core/config.hpp"
#include "cogitor/core/function_ref.hpp"

namespace cogitor {

enum class SystemEvent : uint8_t { NetUp = 1, NetDown = 2 };

struct SystemEventData {
    const char* ip = nullptr;
};

using TimerId = uint32_t;
using SubId = uint32_t;

/// Cooperative run-to-completion loop. All services execute on its owner thread;
/// post() is the only thread/ISR-safe entry point.
class Loop {
public:
    static constexpr uint8_t kMaxTimers = COGITOR_LOOP_MAX_TIMERS;
    static constexpr uint8_t kMaxPosts = COGITOR_LOOP_MAX_POSTS;
    static constexpr uint8_t kMaxListeners = COGITOR_LOOP_MAX_LISTENERS;
    static constexpr uint32_t kWaitForever = 0xFFFFFFFFu;

    struct Hooks {
        uint32_t (*now_ms)(void*) = nullptr;
        void (*wait)(void*, uint32_t timeout_ms) = nullptr;
        void (*wake)(void*) = nullptr;
        void (*lock)(void*) = nullptr;
        void (*unlock)(void*) = nullptr;
        void* ctx = nullptr;
    };

    explicit Loop(const Hooks& hooks) noexcept;
    Loop(const Loop&) = delete;
    Loop& operator=(const Loop&) = delete;

    TimerId add_timer(uint32_t delay_ms, bool repeat, function_ref<void()> cb) noexcept;
    void cancel_timer(TimerId id) noexcept;

    bool post(function_ref<void()> cb) noexcept;

    SubId subscribe(SystemEvent ev, function_ref<void(const SystemEventData&)> cb) noexcept;
    void unsubscribe(SubId id) noexcept;
    void emit(SystemEvent ev, const SystemEventData& data) noexcept;

    uint32_t step(uint32_t now_ms) noexcept;
    [[noreturn]] void run() noexcept;

    uint32_t active_timers() const noexcept;
    uint32_t pending_posts() const noexcept;

private:
    struct TimerSlot {
        TimerId id = 0;
        uint32_t due_ms = 0;
        uint32_t period_ms = 0;
        bool active = false;
        bool repeat = false;
        function_ref<void()> cb{};
    };
    struct PostSlot {
        function_ref<void()> cb{};
    };
    struct ListenerSlot {
        SubId id = 0;
        SystemEvent ev = SystemEvent::NetUp;
        bool active = false;
        function_ref<void(const SystemEventData&)> cb{};
    };

    TimerId alloc_id() noexcept;
    uint32_t next_wait_ms(uint32_t now_ms) const noexcept;

    Hooks hooks_{};
    TimerSlot timers_[kMaxTimers]{};
    PostSlot posts_[kMaxPosts]{};
    uint8_t post_head_ = 0;
    uint8_t post_tail_ = 0;
    uint8_t post_count_ = 0;
    ListenerSlot listeners_[kMaxListeners]{};
    TimerId next_id_ = 1;
};

} // namespace cogitor
