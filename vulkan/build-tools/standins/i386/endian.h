/* STAND-IN for Darwin <i386/endian.h>. */
#ifndef _WB_I386_ENDIAN_H_
#define _WB_I386_ENDIAN_H_
#include <stdint.h>
#define LITTLE_ENDIAN 1234
#define BIG_ENDIAN 4321
#define PDP_ENDIAN 3412
#define BYTE_ORDER LITTLE_ENDIAN
#define __DARWIN_LITTLE_ENDIAN 1234
#define __DARWIN_BIG_ENDIAN 4321
#define __DARWIN_PDP_ENDIAN 3412
#define __DARWIN_BYTE_ORDER __DARWIN_LITTLE_ENDIAN
static __inline__ uint16_t __wb_bswap16(uint16_t x) { return __builtin_bswap16(x); }
static __inline__ uint32_t __wb_bswap32(uint32_t x) { return __builtin_bswap32(x); }
static __inline__ uint64_t __wb_bswap64(uint64_t x) { return __builtin_bswap64(x); }
#define ntohl(x) __wb_bswap32(x)
#define ntohs(x) __wb_bswap16(x)
#define htonl(x) __wb_bswap32(x)
#define htons(x) __wb_bswap16(x)
#endif
