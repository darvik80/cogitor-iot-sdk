/* Board support for the STM32H743 netbridge example.
 *
 * Register-level only: this repository ships no STM32 HAL, and ports/stm32 is
 * written the same way against CMSIS. */

#pragma once

#include <cstdint>

extern "C" {

/// Clock tree, LEDs and the console UART. Call before any SDK or lwIP call.
void board_init(void);

/// SYSCLK in Hz, 400 MHz after board_init().
uint32_t board_sysclk_hz(void);

/// APB1/APB2 kernel clock in Hz for the peripherals hanging off them (SPI2, USART1).
uint32_t board_apb1_hz(void);
uint32_t board_apb2_hz(void);

/// AHB (AXI) clock in Hz, which is what DMA and the SDMMC block see.
uint32_t board_ahb_hz(void);

/// Heartbeat LED (PE1) and web/activity LED (PA1).
void board_led_heartbeat(bool on);
void board_led_web(bool on);

/// Polled console on USART1 (PA9/PA10, 115200 8N1).
void board_console_write(const char* data, uint32_t len);

/// FreeRTOS heap watermark, for the status page.
uint32_t board_free_heap(void);

/// Lowest free bytes the FreeRTOS heap has ever had. Telemetry reports both: a
/// node that is fine now but has grazed zero is a different problem from one with
/// plenty of margin. This is the ceiling of `pvPortMalloc()`, not the RAM of the
/// part - the size of the pool is a build choice, and the numbers below are the
/// silicon.
uint32_t board_min_heap(void);

/* RAM of the chip, in the platform's key family (totalDram/freeDram/minFreeDram),
 * which is what the ESP32 HAL and the stm32-appcore firmware publish for the same
 * node. The AXI and DTCM terms come from the linker script; the D2/D3 banks are
 * the parts of the H743 this image does not map, so `freeDram` counts them and
 * `freeHeap` remains the amount an allocator can actually serve. */
uint32_t board_total_dram(void);
uint32_t board_free_dram(void);

/// Low watermark of the `board_free_dram()` samples taken so far. Sampled, unlike
/// the heap counter, which heap_4 maintains exactly.
uint32_t board_min_free_dram(void);

/// DTCM (labelled CCMRAM in the map): the lwIP pools live there and DMA cannot see
/// it, so its pressure is a different fact from the AXI one.
uint32_t board_ccm_total(void);
uint32_t board_ccm_used(void);

/// Internal flash, kept apart from the RAM numbers above: total is the whole array,
/// used is what this built image occupies of it (code, rodata, the .data
/// initializer). A node whose flash has no room left cannot accept an OTA image,
/// which has nothing to do with how much RAM it has.
uint32_t board_flash_total(void);
uint32_t board_flash_used(void);

/* mbedTLS glue: hands the library a static pool (no heap on this target) and
 * feeds its DRBG from the on-chip RNG. */
bool mbedtls_port_init(void);

} // extern "C"
