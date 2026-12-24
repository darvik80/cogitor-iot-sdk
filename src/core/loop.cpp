#include "cogitor/core/loop.hpp"

namespace cogitor {

Loop::Loop(const Hooks& hooks) noexcept : hooks_(hooks) {}

TimerId Loop::alloc_id() noexcept
{
    TimerId id = next_id_++;
    if (id == 0) {
        next_id_ = 2;
        id = 1;
    }
    return id;
}

TimerId Loop::add_timer(uint32_t delay_ms, bool repeat, function_ref<void()> cb) noexcept
{
    if (!cb) {
        return 0;
    }
    TimerSlot* slot = nullptr;
    for (auto& s : timers_) {
        if (!s.active) {
            slot = &s;
            break;
        }
    }
    if (slot == nullptr) {
        return 0;
    }
    const uint32_t now = hooks_.now_ms != nullptr ? hooks_.now_ms(hooks_.ctx) : 0;
    slot->id = alloc_id();
    slot->period_ms = delay_ms == 0 ? 1 : delay_ms;
    slot->due_ms = now + delay_ms;
    slot->repeat = repeat;
    slot->active = true;
    slot->cb = cb;
    return slot->id;
}

void Loop::cancel_timer(TimerId id) noexcept
{
    if (id == 0) {
        return;
    }
    for (auto& s : timers_) {
        if (s.active && s.id == id) {
            s.active = false;
            s.cb = {};
            return;
        }
    }
}

bool Loop::post(function_ref<void()> cb) noexcept
{
    if (!cb) {
        return false;
    }
    if (hooks_.lock != nullptr) {
        hooks_.lock(hooks_.ctx);
    }
    bool ok = false;
    if (post_count_ < kMaxPosts) {
        posts_[post_tail_].cb = cb;
        post_tail_ = static_cast<uint8_t>((post_tail_ + 1) % kMaxPosts);
        ++post_count_;
        ok = true;
    }
    if (hooks_.unlock != nullptr) {
        hooks_.unlock(hooks_.ctx);
    }
    if (ok && hooks_.wake != nullptr) {
        hooks_.wake(hooks_.ctx);
    }
    return ok;
}

SubId Loop::subscribe(SystemEvent ev, function_ref<void(const SystemEventData&)> cb) noexcept
{
    if (!cb) {
        return 0;
    }
    for (auto& l : listeners_) {
        if (!l.active) {
            l.id = alloc_id();
            l.ev = ev;
            l.active = true;
            l.cb = cb;
            return l.id;
        }
    }
    return 0;
}

void Loop::unsubscribe(SubId id) noexcept
{
    if (id == 0) {
        return;
    }
    for (auto& l : listeners_) {
        if (l.active && l.id == id) {
            l.active = false;
            l.cb = {};
            return;
        }
    }
}

void Loop::emit(SystemEvent ev, const SystemEventData& data) noexcept
{
    for (int i = static_cast<int>(kMaxListeners) - 1; i >= 0; --i) {
        auto& l = listeners_[i];
        if (l.active && l.ev == ev) {
            l.cb(data);
        }
    }
}

uint32_t Loop::next_wait_ms(uint32_t now_ms) const noexcept
{
    uint32_t best = kWaitForever;
    for (const auto& s : timers_) {
        if (!s.active) {
            continue;
        }
        const int32_t diff = static_cast<int32_t>(s.due_ms - now_ms);
        const uint32_t wait = diff <= 0 ? 0 : static_cast<uint32_t>(diff);
        if (wait < best) {
            best = wait;
        }
    }
    return best;
}

uint32_t Loop::step(uint32_t now_ms) noexcept
{
    for (;;) {
        function_ref<void()> cb{};
        if (hooks_.lock != nullptr) {
            hooks_.lock(hooks_.ctx);
        }
        bool have = false;
        if (post_count_ > 0) {
            cb = posts_[post_head_].cb;
            posts_[post_head_].cb = {};
            post_head_ = static_cast<uint8_t>((post_head_ + 1) % kMaxPosts);
            --post_count_;
            have = true;
        }
        if (hooks_.unlock != nullptr) {
            hooks_.unlock(hooks_.ctx);
        }
        if (!have) {
            break;
        }
        cb();
    }

    struct Due {
        function_ref<void()> cb{};
    };
    Due due[kMaxTimers];
    uint8_t due_count = 0;

    for (auto& s : timers_) {
        if (!s.active) {
            continue;
        }
        if (static_cast<int32_t>(now_ms - s.due_ms) < 0) {
            continue;
        }
        due[due_count++].cb = s.cb;
        if (s.repeat) {
            s.due_ms += s.period_ms;
            if (static_cast<int32_t>(now_ms - s.due_ms) >= 0) {
                // Skip missed periods instead of bursting.
                s.due_ms = now_ms + s.period_ms;
            }
        } else {
            s.active = false;
            s.cb = {};
        }
    }

    for (uint8_t i = 0; i < due_count; ++i) {
        due[i].cb();
    }

    if (pending_posts() > 0) {
        return 0;
    }
    return next_wait_ms(now_ms);
}

void Loop::run() noexcept
{
    for (;;) {
        const uint32_t now = hooks_.now_ms != nullptr ? hooks_.now_ms(hooks_.ctx) : 0;
        const uint32_t wait = step(now);
        if (wait == 0) {
            continue;
        }
        if (hooks_.wait != nullptr) {
            hooks_.wait(hooks_.ctx, wait);
        }
    }
}

uint32_t Loop::active_timers() const noexcept
{
    uint32_t n = 0;
    for (const auto& s : timers_) {
        if (s.active) {
            ++n;
        }
    }
    return n;
}

uint32_t Loop::pending_posts() const noexcept
{
    return post_count_;
}

} // namespace cogitor
