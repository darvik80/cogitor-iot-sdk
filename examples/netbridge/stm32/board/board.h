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

/// Lowest free bytes the FreeRTOS heap has ever had, and its configured size.
/// Telemetry reports all three: a node that is fine now but has grazed zero is
/// a different problem from one with plenty of margin.
uint32_t board_min_heap(void);
uint32_t board_total_heap(void);

/* mbedTLS glue: hands the library a static pool (no heap on this target) and
 * feeds its DRBG from the on-chip RNG. */
bool mbedtls_port_init(void);

} // extern "C"
