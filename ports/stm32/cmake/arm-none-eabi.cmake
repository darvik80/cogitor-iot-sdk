# Cross-compilation toolchain for the STM32 HAL port (Arm GNU Toolchain).
# Select the MCU family with -DCOGITOR_STM32_MCU=H743 (default) or F407.

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ARM_GNU_TOOLCHAIN_PATH COGITOR_STM32_MCU)

set(_arm_toolchain_bin_hints "")
if(ARM_GNU_TOOLCHAIN_PATH)
  list(APPEND _arm_toolchain_bin_hints "${ARM_GNU_TOOLCHAIN_PATH}/bin")
endif()
if(DEFINED ENV{ARM_GNU_TOOLCHAIN_PATH})
  list(APPEND _arm_toolchain_bin_hints "$ENV{ARM_GNU_TOOLCHAIN_PATH}/bin")
endif()

find_program(CMAKE_C_COMPILER   NAMES arm-none-eabi-gcc     HINTS ${_arm_toolchain_bin_hints})
find_program(CMAKE_CXX_COMPILER NAMES arm-none-eabi-g++     HINTS ${_arm_toolchain_bin_hints})
find_program(CMAKE_ASM_COMPILER NAMES arm-none-eabi-gcc     HINTS ${_arm_toolchain_bin_hints})
find_program(CMAKE_AR           NAMES arm-none-eabi-ar      HINTS ${_arm_toolchain_bin_hints})
find_program(CMAKE_OBJCOPY      NAMES arm-none-eabi-objcopy HINTS ${_arm_toolchain_bin_hints})
find_program(CMAKE_SIZE         NAMES arm-none-eabi-size    HINTS ${_arm_toolchain_bin_hints})

if(NOT CMAKE_C_COMPILER OR NOT CMAKE_CXX_COMPILER)
  message(FATAL_ERROR "arm-none-eabi-gcc/g++ were not found. Set ARM_GNU_TOOLCHAIN_PATH.")
endif()

if(NOT COGITOR_STM32_MCU)
  set(COGITOR_STM32_MCU "H743")
endif()

if(COGITOR_STM32_MCU STREQUAL "H743")
  set(_stm32_cpu_flags "-mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard")
elseif(COGITOR_STM32_MCU STREQUAL "F407")
  set(_stm32_cpu_flags "-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard")
else()
  message(FATAL_ERROR "Unsupported COGITOR_STM32_MCU='${COGITOR_STM32_MCU}' (expected H743 or F407)")
endif()

set(CMAKE_C_FLAGS_INIT   "${_stm32_cpu_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_stm32_cpu_flags}")
set(CMAKE_ASM_FLAGS_INIT "${_stm32_cpu_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_stm32_cpu_flags}")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE NEVER)
