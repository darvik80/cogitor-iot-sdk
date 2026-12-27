#ifndef LWIP_ARCH_CC_H
#define LWIP_ARCH_CC_H

/**
 * @file arch/cc.h
 * @brief lwIP compiler glue for arm-none-eabi on this board.
 *
 * Little-endian, GCC packed attributes, and two extern "C" hooks implemented in
 * board.cpp: the hardware RNG behind LWIP_RAND() and the console behind an
 * lwIP assertion. Without this header lwIP falls back to the host assumptions it
 * was written for, which is exactly the kind of failure that shows up as a
 * corrupted TCP option field rather than a compile error.
 */

#include <stddef.h>
#include <stdint.h>

/* lwIP's socket API reports libc error codes; newlib provides them, and including
 * it here keeps lwip/errno.h from defining a second, conflicting set. */
#include <errno.h>

typedef uint8_t  u8_t;
typedef int8_t   s8_t;
typedef uint16_t u16_t;
typedef int16_t  s16_t;
typedef uint32_t u32_t;
typedef int32_t  s32_t;
typedef uintptr_t mem_ptr_t;

#define BYTE_ORDER LITTLE_ENDIAN

#define PACK_STRUCT_BEGIN
#define PACK_STRUCT_STRUCT   __attribute__((packed))
#define PACK_STRUCT_END
#define PACK_STRUCT_FIELD(x) x

#define LWIP_PLATFORM_HTONS(x) __builtin_bswap16(x)
#define LWIP_PLATFORM_HTONL(x) __builtin_bswap32(x)
#define LWIP_PLATFORM_NTOHS(x) __builtin_bswap16(x)
#define LWIP_PLATFORM_NTOHL(x) __builtin_bswap32(x)

#ifdef __cplusplus
extern "C" {
#endif

unsigned int lwip_port_rand(void);
void         lwip_port_panic(const char* msg);

#ifdef __cplusplus
}
#endif

#define LWIP_RAND()             lwip_port_rand()
#define LWIP_PLATFORM_ASSERT(x) lwip_port_panic(x)
#define LWIP_PLATFORM_DIAG(x)   do { } while (0)

#define U16_F "u"
#define S16_F "d"
#define X16_F "x"
#define U32_F "lu"
#define S32_F "ld"
#define X32_F "lx"
#define SZT_F "zu"

#define LWIP_UNUSED_ARG(x) (void)(x)

#endif /* LWIP_ARCH_CC_H */
