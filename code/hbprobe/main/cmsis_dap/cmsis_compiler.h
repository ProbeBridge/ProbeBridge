#pragma once

#include <stdint.h>

#ifndef __ASM
#define __ASM __asm__
#endif

#ifndef __NOP
#define __NOP() __asm__ __volatile__("nop")
#endif

#ifndef __STATIC_INLINE
#define __STATIC_INLINE static inline
#endif

#ifndef __STATIC_FORCEINLINE
#define __STATIC_FORCEINLINE static inline __attribute__((always_inline))
#endif

#ifndef __WEAK
#define __WEAK __attribute__((weak))
#endif

#ifndef __NO_RETURN
#define __NO_RETURN __attribute__((noreturn))
#endif

#ifndef __PACKED
#define __PACKED __attribute__((packed))
#endif

#ifndef __PACKED_STRUCT
#define __PACKED_STRUCT struct __attribute__((packed))
#endif

#ifndef __PACKED_UNION
#define __PACKED_UNION union __attribute__((packed))
#endif

#ifndef __UNALIGNED_UINT32
struct __attribute__((packed)) hbprobe_unaligned_u32 {
    uint32_t v;
};
#define __UNALIGNED_UINT32(x) (((struct hbprobe_unaligned_u32 *)(x))->v)
#endif

#ifndef __UNALIGNED_UINT32_READ
#define __UNALIGNED_UINT32_READ(addr) (__UNALIGNED_UINT32(addr))
#endif

#ifndef __UNALIGNED_UINT32_WRITE
#define __UNALIGNED_UINT32_WRITE(addr, val) (void)(__UNALIGNED_UINT32(addr) = (val))
#endif
