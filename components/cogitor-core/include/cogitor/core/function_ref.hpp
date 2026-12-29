#pragma once

#include <type_traits>

namespace cogitor {

template <class Sig>
class function_ref;

namespace detail {

template <class F>
struct member_fn_traits;

template <class R, class T, class... Args>
struct member_fn_traits<R (T::*)(Args...)> {
    using signature = R(Args...);
};
template <class R, class T, class... Args>
struct member_fn_traits<R (T::*)(Args...) const> {
    using signature = R(Args...);
};
template <class R, class T, class... Args>
struct member_fn_traits<R (T::*)(Args...) noexcept> {
    using signature = R(Args...);
};
template <class R, class T, class... Args>
struct member_fn_traits<R (T::*)(Args...) const noexcept> {
    using signature = R(Args...);
};

template <class F>
struct free_fn_traits;

template <class R, class... Args>
struct free_fn_traits<R (*)(Args...)> {
    using signature = R(Args...);
};
template <class R, class... Args>
struct free_fn_traits<R (*)(Args...) noexcept> {
    using signature = R(Args...);
};

} // namespace detail

/// Non-owning callable: function pointer, or object pointer + member thunk.
/// Never references a temporary lambda, so it is safe to copy into Loop slots.
template <class R, class... Args>
class function_ref<R(Args...)> {
public:
    constexpr function_ref() noexcept = default;

    constexpr function_ref(R (*fn)(Args...)) noexcept : fn_(fn) {}

    explicit constexpr operator bool() const noexcept
    {
        return invoke_ != nullptr || fn_ != nullptr;
    }

    R operator()(Args... args) const noexcept
    {
        if (invoke_ != nullptr) {
            return invoke_(obj_, static_cast<Args>(args)...);
        }
        return fn_(static_cast<Args>(args)...);
    }

    template <auto Fn, class T>
    static constexpr function_ref bind(T* obj) noexcept
    {
        function_ref ref;
        ref.obj_ = obj;
        ref.invoke_ = &invoke_member<Fn, T>;
        return ref;
    }

private:
    template <auto Fn, class T>
    static R invoke_member(void* obj, Args... args) noexcept
    {
        return (static_cast<T*>(obj)->*Fn)(static_cast<Args>(args)...);
    }

    void* obj_ = nullptr;
    R (*fn_)(Args...) = nullptr;
    R (*invoke_)(void*, Args...) = nullptr;
};

static_assert(std::is_trivially_copyable_v<function_ref<void()>>);

/// function_ref to a free function: fn<&my_fn>().
template <auto Fn>
constexpr auto fn() noexcept
{
    using Sig = typename detail::free_fn_traits<decltype(Fn)>::signature;
    return function_ref<Sig>(Fn);
}

/// function_ref to a member function: bind<&MyClass::method>(this).
template <auto Fn, class T>
constexpr auto bind(T* obj) noexcept
{
    using Sig = typename detail::member_fn_traits<decltype(Fn)>::signature;
    return function_ref<Sig>::template bind<Fn>(obj);
}

} // namespace cogitor
