#pragma once

#include <cstdint>

namespace nb_shim {

enum class LogLevel : uint8_t { Trace = 0, Debug = 1, Info = 2, Warn = 3, Crit = 4 };

void log_write(LogLevel level, const char* module, const char* fmt, ...) noexcept;

} // namespace nb_shim

#define NB_LOG(level, mod, fmt, ...) \
    ::nb_shim::log_write(::nb_shim::LogLevel::level, (mod), (fmt), ##__VA_ARGS__)

#define LOG_TRACE(mod, fmt, ...) NB_LOG(Trace, mod, fmt, ##__VA_ARGS__)
#define LOG_DEBUG(mod, fmt, ...) NB_LOG(Debug, mod, fmt, ##__VA_ARGS__)
#define LOG_INFO(mod, fmt, ...) NB_LOG(Info, mod, fmt, ##__VA_ARGS__)
#define LOG_WARN(mod, fmt, ...) NB_LOG(Warn, mod, fmt, ##__VA_ARGS__)
#define LOG_CRIT(mod, fmt, ...) NB_LOG(Crit, mod, fmt, ##__VA_ARGS__)
