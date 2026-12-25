#pragma once

#include <cstdint>
#include <type_traits>

namespace cogitor {

enum class Status : uint8_t {
    Ok = 0,
    InvalidArg,
    Timeout,
    NoMem,
    Busy,
    Unsupported,
    NotFound,
    ParseError,
    IoError,
    Closed,
    Full,
    AlreadyExists,
    NotEmpty,
};

constexpr const char* status_name(Status s) noexcept
{
    switch (s) {
    case Status::Ok:          return "Ok";
    case Status::InvalidArg:  return "InvalidArg";
    case Status::Timeout:     return "Timeout";
    case Status::NoMem:       return "NoMem";
    case Status::Busy:        return "Busy";
    case Status::Unsupported: return "Unsupported";
    case Status::NotFound:    return "NotFound";
    case Status::ParseError:  return "ParseError";
    case Status::IoError:     return "IoError";
    case Status::Closed:      return "Closed";
    case Status::Full:        return "Full";
    case Status::AlreadyExists: return "AlreadyExists";
    case Status::NotEmpty:    return "NotEmpty";
    }
    return "?";
}

/// Value-or-status container without exceptions or heap. T must be trivially copyable.
template <class T>
class Result {
    static_assert(std::is_trivially_copyable_v<T>, "Result<T> stores T in a union");

public:
    constexpr Result(T value) noexcept : value_(value), ok_(true) {}
    constexpr Result(Status status) noexcept : status_(status), ok_(false) {}

    constexpr bool ok() const noexcept { return ok_; }
    constexpr explicit operator bool() const noexcept { return ok_; }
    constexpr Status status() const noexcept { return ok_ ? Status::Ok : status_; }
    constexpr const T& value() const noexcept { return value_; }
    constexpr T& value() noexcept { return value_; }
    constexpr T value_or(T fallback) const noexcept { return ok_ ? value_ : fallback; }

private:
    union {
        T value_;
        Status status_;
    };
    bool ok_;
};

} // namespace cogitor
