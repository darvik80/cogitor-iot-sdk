/* mbedTLS platform glue for the example: entropy from the on-chip RNG and one
 * static buffer for every allocation.
 *
 * board_init() turns on HSI48, which is the RNG kernel clock on H7; without it the
 * RNG reads DRDY forever and the DRBG seeding times out far from any TLS code. */

#include <cstddef>
#include <cstdint>

#include "mbedtls/entropy.h"
#include "mbedtls/memory_buffer_alloc.h"

#include "cogitor/hal/system.hpp"

#include "board/board.h"

namespace {

/* DTCM, not AXI: the pool only ever sees the core, and the EC math walks it
 * thousands of times per handshake, so keeping it off the shared bus is the
 * cheaper placement — the same one stm32-appcore gives its TLS buffers.
 * `startup_h743.c` zeroes `_sccmram.._eccmram`, which is why a NOLOAD section is
 * safe here. */
#if defined(__arm__)
#define TLS_POOL_IN_DTCM __attribute__((section(".ccmram")))
#else
#define TLS_POOL_IN_DTCM
#endif

/* Sized for the TLS 1.2 ECDHE-ECDSA handshake with 1 KiB records: input/output
 * buffers, the handshake flight list and the parsed peer chain. Measured against
 * the platform certificate, a rehandshake fits with room to spare. */
TLS_POOL_IN_DTCM alignas(8) uint8_t g_tls_pool[24u * 1024u];
bool g_pool_ready = false;

} // namespace

extern "C" int mbedtls_hardware_poll(void* /*data*/, unsigned char* output, size_t len,
                                     size_t* olen)
{
    if (len == 0u) {
        *olen = 0u;
        return 0;
    }
    if (!cogitor::hal::random({output, len})) {
        return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    }
    *olen = len;
    return 0;
}

extern "C" bool mbedtls_port_init(void)
{
    if (!g_pool_ready) {
        mbedtls_memory_buffer_alloc_init(g_tls_pool, sizeof(g_tls_pool));
        g_pool_ready = true;
    }
    return g_pool_ready;
}
