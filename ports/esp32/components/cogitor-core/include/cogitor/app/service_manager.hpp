#pragma once

#include <concepts>
#include <cstdint>
#include <type_traits>

#include "cogitor/app/service.hpp"
#include "cogitor/core/config.hpp"

namespace cogitor::app {

namespace detail {

/// Address unique to T: a function-local static of an inline function template
/// is shared across translation units, so equality needs no RTTI.
template <typename T>
const void* service_type_token() noexcept
{
    static const char token = 0;
    return &token;
}

} // namespace detail

/// Static lifecycle table. depends_mask may reference only earlier slots,
/// so the dependency graph is acyclic by construction.
class ServiceManager {
public:
    static constexpr uint8_t kMaxServices = COGITOR_APP_MAX_SERVICES;

    /// Adds a service without type information: get<T>() will not find it.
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
        slots_[count_].type = nullptr;
        slots_[count_].depends = depends_mask;
        slots_[count_].state = State::Added;
        ++count_;
        return true;
    }

    /// Adds a service and records its concrete type for get<T>().
    template <typename T>
        requires std::derived_from<T, Service> && (!std::is_const_v<T>)
    bool add(T& service, uint32_t depends_mask = 0) noexcept
    {
        if (!add(static_cast<Service&>(service), depends_mask)) {
            return false;
        }
        slots_[count_ - 1].type = detail::service_type_token<T>();
        return true;
    }

    /// First service registered as concrete type T, or nullptr. Services added
    /// through the Service& overload carry no type and are never returned.
    template <typename T>
        requires std::derived_from<T, Service> && (!std::is_const_v<T>)
    T* get() noexcept
    {
        const void* const token = detail::service_type_token<T>();
        for (uint8_t i = 0; i < count_; ++i) {
            if (slots_[i].type == token) {
                return static_cast<T*>(slots_[i].service);
            }
        }
        return nullptr;
    }

    template <typename T>
        requires std::derived_from<T, Service> && (!std::is_const_v<T>)
    const T* get() const noexcept
    {
        return const_cast<ServiceManager*>(this)->get<T>();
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
        const void* type = nullptr;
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
