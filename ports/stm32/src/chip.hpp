#pragma once

#include "cogitor/hal/stm32.hpp"

#if defined(STM32H743xx)
#include "stm32h743xx.h"
#elif defined(STM32F4XX)
#include "stm32f4xx.h"
#else
#error "Define STM32H743xx or STM32F4XX for the STM32 HAL port"
#endif
