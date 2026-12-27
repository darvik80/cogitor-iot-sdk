/* FreeRTOS configuration for the STM32H743 netbridge example.
 *
 * The kernel in third_party is the plain V11 distribution, so this file is the
 * only place where the example states what it needs: recursive mutexes and
 * binary semaphores (lwIP's sys_arch), a heap large enough for four tasks, and
 * the tick/PendSV/SVC names bound to the vector table. */

#pragma once

#include <stdint.h>

#define configUSE_PREEMPTION         1
#define configUSE_IDLE_HOOK          0
#define configUSE_TICK_HOOK          0
#define configCPU_CLOCK_HZ           400000000u
#define configTICK_RATE_HZ           1000
#define configMAX_PRIORITIES         7
#define configMINIMAL_STACK_SIZE     256u
#define configTOTAL_HEAP_SIZE        (64u * 1024u)
#define configMAX_TASK_NAME_LEN      12u
#define configUSE_16_BIT_TICKS       0
#define configIDLE_SHOULD_YIELD      1

/* lwIP's contrib/ports/freertos/sys_arch.c needs all three: recursive mutexes for
 * core locking, binary semaphores for the netconn event queue, counting
 * semaphores for the socket accept path. */
#define configUSE_MUTEXES             1
#define configUSE_RECURSIVE_MUTEXES   1
#define configUSE_COUNTING_SEMAPHORES 1
#define configQUEUE_REGISTRY_SIZE     4u

/* Timers stay off: lwIP runs its own timeout walk inside the tcpip thread, and an
 * extra task with its own stack buys nothing here. */
#define configUSE_TIMERS             0
#define configUSE_TRACE_FACILITY     1
#define configUSE_STATS_FORMATTING_FUNCTIONS 0
#define configCHECK_FOR_STACK_OVERFLOW 2u
#define configUSE_MALLOC_FAILED_HOOK   1u
#define configSUPPORT_DYNAMIC_ALLOCATION 1
#define configSUPPORT_STATIC_ALLOCATION  0
#define configUSE_APPLICATION_TASK_TAG   0

#define configPRIO_BITS              4u
#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY            15u
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY      5u
#define configKERNEL_INTERRUPT_PRIORITY \
    (configLIBRARY_LOWEST_INTERRUPT_PRIORITY << (8u - configPRIO_BITS))
#define configMAX_SYSCALL_INTERRUPT_PRIORITY \
    (configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << (8u - configPRIO_BITS))

#define INCLUDE_vTaskDelay           1
#define INCLUDE_vTaskSuspend         1
#define INCLUDE_vTaskDelete          1
#define INCLUDE_vTaskPrioritySet     1
#define INCLUDE_uxTaskPriorityGet    1
#define INCLUDE_eTaskGetState        1
#define INCLUDE_pcTaskGetTaskName    1

/* The naked handlers in portable/GCC/ARM_CM4F/port.c must *be* the vector-table
 * entries. A C wrapper that calls them only works while the compiler emits a
 * tail branch; renaming through this header is exact, and the weak defaults in
 * startup_h743.c stay as the fallback for a build without the kernel. */
#define vPortSVCHandler              SVC_Handler
#define xPortPendSVHandler           PendSV_Handler
#define xPortSysTickHandler          SysTick_Handler

void vAssertCalled(const char* file, int line);
#define configASSERT(x)              do { if ((x) == 0) { vAssertCalled(__FILE__, __LINE__); } } while (0)
