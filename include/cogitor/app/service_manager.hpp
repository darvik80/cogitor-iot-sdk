#pragma once

#include <cstdint>

#include "cogitor/app/service.hpp"
#include "cogitor/core/config.hpp"

namespace cogitor::app {

/// Static lifecycle table. depends_mask may reference only earlier slots,
/// so the dependency graph is acyclic by construction.
class ServiceManager {
public:
    static constexpr uint8_t kMaxServices = COGITOR_APP_MAX_SERVICES;

    bool add(Service& service, uint32_t depends_mask = 0) noexcept
    {
        if (count_ >= kMaxServices || service.name() == nullptr) {
            return false;
        }
        const uint32_t valid_mask = count_ == 0 ? 0u : ((1u << count_) - 1u);
        if ((depends_mask & ~valid_mask) != 0) {
            return false;
        }
        slots_[count_].service = &service;
        slots_[count_].depends = depends_mask;
        slots_[count_].state = State::Added;
        ++count_;
        return true;
    }

    /// init()+start() in order; on failure stops everything already brought up.
    bool bring_up() noexcept
    {
        for (uint8_t i = 0; i < count_; ++i) {
            Slot& s = slots_[i];
            if (s.state == State::Running) {
                continue;
            }
            if (!deps_running(i) || !s.service->init()) {
                rollback(i);
                return false;
            }
            s.state = State::Initialized;
            if (!s.service->start()) {
                rollback(i);
                return false;
            }
            s.state = State::Running;
        }
        return true;
    }

    void shut_down() noexcept
    {
        for (uint8_t i = count_; i-- > 0;) {
            Slot& s = slots_[i];
            if (s.state == State::Added) {
                continue;
            }
            s.service->stop();
            s.state = State::Added;
        }
    }

    bool healthy() const noexcept
    {
        for (uint8_t i = 0; i < count_; ++i) {
            if (slots_[i].state != State::Running || !slots_[i].service->healthy()) {
                return false;
            }
        }
        return true;
    }

    uint8_t count() const noexcept { return count_; }

private:
    enum class State : uint8_t { Added = 0, Initialized, Running };
    struct Slot {
        Service* service = nullptr;
        uint32_t depends = 0;
        State state = State::Added;
    };

    bool deps_running(uint8_t i) const noexcept
    {
        for (uint8_t d = 0; d < i; ++d) {
            if ((slots_[i].depends & (1u << d)) != 0 && slots_[d].state != State::Running) {
                return false;
            }
        }
        return true;
    }

    void rollback(uint8_t failed) noexcept
    {
        for (uint8_t j = failed + 1; j-- > 0;) {
            Slot& s = slots_[j];
            if (s.state == State::Added) {
                continue;
            }
            s.service->stop();
            s.state = State::Added;
        }
    }

    Slot slots_[kMaxServices]{};
    uint8_t count_ = 0;
};

} // namespace cogitor::app
