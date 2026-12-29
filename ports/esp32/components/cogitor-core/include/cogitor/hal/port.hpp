#pragma once

#include "cogitor/core/loop.hpp"

namespace cogitor::hal {

/// Port-supplied hooks binding Loop to the platform clock, wait/wake and lock.
Loop::Hooks loop_hooks() noexcept;

} // namespace cogitor::hal
