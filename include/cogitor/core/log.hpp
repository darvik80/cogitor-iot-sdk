#pragma once

#include <string_view>

#include "cogitor/hal/system.hpp"

namespace cogitor {

inline void log(hal::LogLevel level, std::string_view tag, std::string_view msg) noexcept
{
    hal::log_write(level, tag, msg);
}

} // namespace cogitor
