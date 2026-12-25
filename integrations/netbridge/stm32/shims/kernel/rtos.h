#pragma once

#include <cstdint>

namespace kernel::rtos {

uint32_t ticks_ms() noexcept;
void sleep_ms(uint32_t ms) noexcept;

} // namespace kernel::rtos
