/* STM32H743 board support for the netbridge example: 400 MHz clock tree,
 * two LEDs, a polled console, newlib glue and the FreeRTOS failure hooks.
 *
 * Deliberately register-level. The SDK port (ports/stm32) is written the same
 * way, so the example doubles as the reference for what a port expects from a
 * board: SystemCoreClock, an APB clock that matches the real tree, and a console
 * strong enough to show a panic. */

#include "board/board.h"

#include <cstdint>
#include <string_view>

#include "stm32h743xx.h"

#include "FreeRTOS.h"
#include "task.h"

#include "board/log_ring.hpp"

#include "cogitor/hal/stm32.hpp"

/* The bare-metal port build ships a weak SystemCoreClock; with FreeRTOS enabled
 * the SDK leaves it to the board, which is the only thing that knows the tree. */
extern "C" uint32_t SystemCoreClock;
uint32_t SystemCoreClock = 64000000u;

/* Global scope on purpose: the symbol stays unmangled, so `nm`, GDB and
 * `dump_image` can find the console tail on a bench with no USB-UART. */
cogitor_example::board::LogRing g_log_ring;

namespace {

constexpr uint32_t kSysclkHz = 400000000u;
constexpr uint32_t kAhbHz = 200000000u;
constexpr uint32_t kApbHz = 100000000u;
constexpr uint32_t kConsoleBaud = 115200u;
constexpr const char kBanner[] = "\r\n[cogitor] stm32 h743 netbridge\r\n";

using cogitor::hal::LogLevel;
using cogitor_example::board::log_ring_append;
using cogitor::hal::stm32::GpioPin;
using cogitor::hal::stm32::Port;
using cogitor::hal::stm32::Uart;

Uart g_console{Uart::Instance::Usart1, kApbHz};
GpioPin g_led_heartbeat{Port::E, 1};
GpioPin g_led_web{Port::A, 1};

/* PA9/PA10 need alternate function 7. No SDK driver owns pin muxing, so the
 * board does it; every other peripheral in this example configures its own pins. */
void set_af(GPIO_TypeDef* gpio, uint8_t pin, uint8_t af)
{
    const uint32_t pos = 2u * pin;
    gpio->MODER = (gpio->MODER & ~(3u << pos)) | (2u /* alternate */ << pos);
    gpio->OSPEEDR = (gpio->OSPEEDR & ~(3u << pos)) | (3u /* very high */ << pos);
    gpio->PUPDR = (gpio->PUPDR & ~(3u << pos)) | (1u /* pull-up */ << pos);
    gpio->OTYPER &= ~(1u << pin);
    const uint32_t af_pos = 4u * (pin % 8u);
    gpio->AFR[pin / 8u] = (gpio->AFR[pin / 8u] & ~(0xFu << af_pos)) | ((af & 0xFu) << af_pos);
}

void wait_mask(volatile uint32_t& reg, uint32_t mask)
{
    while ((reg & mask) == 0u) {
    }
}

/* HSE 25 MHz / 5 = 5 MHz reference, * 160 = 800 MHz VCO, / 2 = 400 MHz SYSCLK.
 * The field values below are RCC encodings, not dividers: 8 in HPRE and 4 in any
 * PPRE both mean /2. A wrong divider leaves the core at the 64 MHz reset clock,
 * which still boots and still blinks - it just makes every timeout ten times
 * longer than the log claims. */
void init_clocks()
{
    PWR->CR3 |= PWR_CR3_LDOEN;
    PWR->D3CR = (PWR->D3CR & ~PWR_D3CR_VOS) | PWR_D3CR_VOS;
    wait_mask(PWR->D3CR, PWR_D3CR_VOSRDY);

    FLASH->ACR = (FLASH->ACR & ~(FLASH_ACR_LATENCY | FLASH_ACR_WRHIGHFREQ)) | FLASH_ACR_LATENCY_4WS
               | FLASH_ACR_WRHIGHFREQ_1;
    while ((FLASH->ACR & FLASH_ACR_LATENCY) != FLASH_ACR_LATENCY_4WS) {
    }

    RCC->CR |= RCC_CR_HSEON;
    wait_mask(RCC->CR, RCC_CR_HSERDY);

    RCC->CR &= ~RCC_CR_PLL1ON;
    while (RCC->CR & RCC_CR_PLL1RDY) {
    }

    RCC->PLLCKSELR = (5u << RCC_PLLCKSELR_DIVM1_Pos) | RCC_PLLCKSELR_PLLSRC_HSE;
    RCC->PLLCFGR = (2u << RCC_PLLCFGR_PLL1RGE_Pos) | RCC_PLLCFGR_DIVP1EN | RCC_PLLCFGR_DIVQ1EN
                 | RCC_PLLCFGR_DIVR1EN;
    RCC->PLL1DIVR = 159u | ((2u - 1u) << RCC_PLL1DIVR_P1_Pos) | ((4u - 1u) << RCC_PLL1DIVR_Q1_Pos)
                  | ((2u - 1u) << RCC_PLL1DIVR_R1_Pos);

    RCC->CR |= RCC_CR_PLL1ON;
    wait_mask(RCC->CR, RCC_CR_PLL1RDY);

    RCC->D1CFGR = (0u << RCC_D1CFGR_D1CPRE_Pos) | (8u << RCC_D1CFGR_HPRE_Pos)
                | (4u << RCC_D1CFGR_D1PPRE_Pos);
    RCC->D2CFGR = (4u << RCC_D2CFGR_D2PPRE1_Pos) | (4u << RCC_D2CFGR_D2PPRE2_Pos);
    RCC->D3CFGR = (4u << RCC_D3CFGR_D3PPRE_Pos);

    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL1;
    while ((RCC->CFGR & RCC_CFGR_SWS) != (RCC_CFGR_SW_PLL1 << RCC_CFGR_SWS_Pos)) {
    }

    SystemCoreClock = kSysclkHz;

    /* HSI48 is the RNG kernel clock on H7 and it is off after reset, so entropy
     * - hal::random(), the TLS DRBG, and lwIP's LWIP_RAND() - stays dead until
     * somebody turns it on. Better here than deep inside a handshake. */
    RCC->CR |= RCC_CR_HSI48ON;
    wait_mask(RCC->CR, RCC_CR_HSI48RDY);
}

void init_leds()
{
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOAEN | RCC_AHB4ENR_GPIOEEN;
    (void)RCC->AHB4ENR;
    g_led_heartbeat.begin(true, false);
    g_led_web.begin(true, false);
}

void init_console()
{
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOAEN;
    (void)RCC->AHB4ENR;
    set_af(GPIOA, 9, 7);
    set_af(GPIOA, 10, 7);
    if (g_console.begin(kConsoleBaud) == cogitor::Status::Ok) {
        board_console_write(kBanner, sizeof(kBanner) - 1u);
    }
}

void console_sink(LogLevel level, std::string_view tag, std::string_view msg) noexcept
{
    static constexpr char kLevelChars[] = "DiWE";
    /* One buffer for both destinations: what the probe reads is what the UART
     * sent, so a log line cannot differ between the two views of the boot. */
    char line[128];
    std::size_t n = 0u;
    const auto put = [&](const char* p, std::size_t len) {
        while (len != 0u && n < sizeof(line)) {
            line[n++] = *p++;
            --len;
        }
    };

    put("[cog ", 5u);
    const char level_char = kLevelChars[static_cast<uint8_t>(level) & 3u];
    put(&level_char, 1u);
    put(" ", 1u);
    put(tag.data(), tag.size());
    if (!tag.empty()) {
        put(" ", 1u);
    }
    put(msg.data(), msg.size());
    put("\r\n", 2u);

    board_console_write(line, static_cast<uint32_t>(n));
    log_ring_append(g_log_ring, std::string_view{line, n});
}

} // namespace

extern "C" void board_init(void)
{
    SCB->CPACR |= (3UL << (10 * 2)) | (3UL << (11 * 2));
    __DSB();
    SCB->VTOR = 0x08000000u;

    init_clocks();
    init_leds();
    init_console();
    cogitor::hal::stm32::log_set_sink(&console_sink);
}

extern "C" uint32_t board_sysclk_hz(void)
{
    return kSysclkHz;
}

extern "C" uint32_t board_apb1_hz(void)
{
    return kApbHz;
}

extern "C" uint32_t board_apb2_hz(void)
{
    return kApbHz;
}

extern "C" uint32_t board_ahb_hz(void)
{
    return kAhbHz;
}

extern "C" void board_led_heartbeat(bool on)
{
    g_led_heartbeat.write(on);
}

extern "C" void board_led_web(bool on)
{
    g_led_web.write(on);
}

extern "C" void board_console_write(const char* data, uint32_t len)
{
    if (data == nullptr || len == 0u) {
        return;
    }
    (void)g_console.write(std::span<const uint8_t>{reinterpret_cast<const uint8_t*>(data), len});
}

extern "C" uint32_t board_free_heap(void)
{
    return static_cast<uint32_t>(xPortGetFreeHeapSize());
}

extern "C" uint32_t board_min_heap(void)
{
    return static_cast<uint32_t>(xPortGetMinimumEverFreeHeapSize());
}

/* ---- RAM of the chip ------------------------------------------------------ */

/* Linker-provided symbols of STM32H743VI.ld, all at global scope on purpose: inside
 * an anonymous namespace a block-scope `extern char x;` declares a *new* internal
 * symbol, and the link fails with `undefined reference to (anonymous namespace)::x`.
 * Their numeric address is the value the linker gave them. */
extern "C" {
extern char end;            /* start of the RAM reservation `_sbrk` walks up from */
extern char __heap_end;     /* its ceiling */
extern char __spare_base;   /* first byte no owner in the map claims */
extern char __ram_size;
extern char __ccmram_size;
extern char _sccmram;
extern char _eccmram;
extern char __flash_origin;
extern char __flash_size;
extern char _config_flash_size;
extern char _sidata;        /* load address of .data: everything the image costs flash */
extern char _sdata;
extern char _edata;
}

namespace {

/* The D2 banks SRAM1/2/3 (0x30000000) and the D3 bank SRAM4 (0x38000000) are part
 * of the 1 MB of SRAM this part has, and this image maps neither: reaching them
 * needs a linker region plus RCC_AHB2ENR SRAM1/2/3EN (bit 29 of AHB4ENR for SRAM4,
 * which the CMSIS revision in CI has no name for). They are therefore spare, which
 * is what freeDram means - not what an allocator would serve. DTCM is the ccm* pair
 * and ITCM is not data memory, so neither enters the count; the 4 KiB backup SRAM
 * sits behind another power domain. Same accounting as stm32-appcore, whose card
 * for this board reads totalDram 884736. */
constexpr uint32_t kD2SramBytes = (128u + 128u + 32u) * 1024u;
constexpr uint32_t kD3SramBytes = 64u * 1024u;

uintptr_t linker_sym(const char& sym) noexcept
{
    return reinterpret_cast<uintptr_t>(&sym);
}

/// Current top of the newlib heap, written by `_sbrk` below. The reservation it
/// walks inside is deliberately small, so the unused part is a real number.
uintptr_t g_newlib_break = linker_sym(end);

volatile uint32_t g_min_free_dram = 0u;
bool g_min_free_dram_set = false;

uint32_t measure_free_dram()
{
    /* Above `__spare_base` the map has no owner: the ISR/main stack grows down from
     * _estack, and while tasks run on the PSP the current MSP marks how far it got.
     * Below it, the unused tail of the newlib reservation is still unwritten. */
    const uintptr_t msp = static_cast<uintptr_t>(__get_MSP());
    const uintptr_t spare_base = linker_sym(__spare_base);
    const uintptr_t heap_end = linker_sym(__heap_end);

    const uint32_t gap = msp > spare_base ? static_cast<uint32_t>(msp - spare_base) : 0u;
    const uint32_t newlib = g_newlib_break < heap_end
                              ? static_cast<uint32_t>(heap_end - g_newlib_break)
                              : 0u;
    /* The heap_4 pool is a .bss array, so the gap above does not include it; its
     * free blocks are free RAM in the same sense the banks are. */
    const uint32_t pool = static_cast<uint32_t>(xPortGetFreeHeapSize());
    return kD2SramBytes + kD3SramBytes + gap + newlib + pool;
}

} // namespace

extern "C" uint32_t board_total_dram(void)
{
    return static_cast<uint32_t>(linker_sym(__ram_size)) + kD2SramBytes + kD3SramBytes;
}

extern "C" uint32_t board_free_dram(void)
{
    const uint32_t free_now = measure_free_dram();
    if (!g_min_free_dram_set || free_now < g_min_free_dram) {
        g_min_free_dram = free_now;
        g_min_free_dram_set = true;
    }
    return free_now;
}

extern "C" uint32_t board_min_free_dram(void)
{
    if (!g_min_free_dram_set) {
        return board_free_dram();
    }
    return g_min_free_dram;
}

extern "C" uint32_t board_ccm_total(void)
{
    return static_cast<uint32_t>(linker_sym(__ccmram_size));
}

extern "C" uint32_t board_ccm_used(void)
{
    return static_cast<uint32_t>(linker_sym(_eccmram) - linker_sym(_sccmram));
}

/* ---- internal flash ------------------------------------------------------- */

extern "C" uint32_t board_flash_total(void)
{
    /* The array is 2 MiB even though the last 128 KiB belongs to DeviceSecrets:
     * reporting only the writable part would make two boards with different
     * reservations look like different parts. */
    return static_cast<uint32_t>(linker_sym(__flash_size)) +
           static_cast<uint32_t>(linker_sym(_config_flash_size));
}

extern "C" uint32_t board_flash_used(void)
{
    /* Code and rodata run in place, so they count as used at their own length: that
     * is everything up to where the .data image starts. The .data initializer is the
     * only other flash cost - .bss and the stacks are RAM. */
    return static_cast<uint32_t>(linker_sym(_sidata) - linker_sym(__flash_origin)) +
           static_cast<uint32_t>(linker_sym(_edata) - linker_sym(_sdata));
}

/* ---- newlib / FreeRTOS failure paths -------------------------------------- */

extern "C" {

/* The linker script reserves the tail of AXI SRAM between `end` and `__heap_end`.
 * Nothing in this example allocates from it on purpose; it exists so a stray
 * `new` fails at runtime instead of scribbling over the stack. */
void* _sbrk(int incr)
{
    static char* break_ptr = &end;
    char* const next = break_ptr + incr;
    if (next > &__heap_end) {
        return reinterpret_cast<void*>(-1);
    }
    break_ptr = next;
    g_newlib_break = reinterpret_cast<uintptr_t>(break_ptr);
    return break_ptr - incr;
}

void vApplicationStackOverflowHook(TaskHandle_t task, char* name)
{
    (void)task;
    (void)name;
    static constexpr char kMsg[] = "[cogitor] stack overflow\r\n";
    board_console_write(kMsg, sizeof(kMsg) - 1u);
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

void vApplicationMallocFailedHook(void)
{
    static constexpr char kMsg[] = "[cogitor] FreeRTOS heap exhausted\r\n";
    board_console_write(kMsg, sizeof(kMsg) - 1u);
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

void vAssertCalled(const char* file, int line)
{
    (void)file;
    (void)line;
    static constexpr char kMsg[] = "[cogitor] FreeRTOS assertion\r\n";
    board_console_write(kMsg, sizeof(kMsg) - 1u);
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

/* arch/cc.h points LWIP_RAND() and LWIP_PLATFORM_ASSERT() here: the stack gets its
 * ephemeral ports and ISN jitter from the same RNG the TLS DRBG uses, and an
 * internal lwIP assertion reaches the console instead of vanishing. */
unsigned int lwip_port_rand(void)
{
    uint8_t word[4] = {0, 0, 0, 0};
    (void)cogitor::hal::random(word);
    return (static_cast<unsigned int>(word[0]) << 24) |
           (static_cast<unsigned int>(word[1]) << 16) |
           (static_cast<unsigned int>(word[2]) << 8) | static_cast<unsigned int>(word[3]);
}

void lwip_port_panic(const char* msg)
{
    static constexpr char kHead[] = "[cogitor] lwIP assert: ";
    board_console_write(kHead, sizeof(kHead) - 1u);
    uint32_t len = 0;
    while (msg != nullptr && msg[len] != '\0' && len < 96u) {
        ++len;
    }
    board_console_write(msg, len);
    board_console_write("\r\n", 2u);
    taskDISABLE_INTERRUPTS();
    for (;;) {
    }
}

} // extern "C"
