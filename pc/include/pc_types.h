#ifndef PC_TYPES_H
#define PC_TYPES_H

/**
 * pc_types.h - Common type definitions for the PC port layer.
 * Included automatically via pc_platform.h.
 */

/* 8-byte alignment of 64-bit struct members on 32-bit Linux, as in the game's
 * own headers (see include/dolphin/types.h) */
#ifndef PC_ALIGN64
#if defined(TARGET_PC) && defined(__i386__) && !defined(_WIN32)
#define PC_ALIGN64 __attribute__((aligned(8)))
#else
#define PC_ALIGN64
#endif
#endif

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned long      u32;
typedef unsigned long long u64 PC_ALIGN64;
typedef signed char        s8;
typedef signed short       s16;
typedef signed long        s32;
typedef signed long long   s64 PC_ALIGN64;
typedef float              f32;
typedef double             f64 PC_ALIGN64;
typedef int                BOOL;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

#endif /* PC_TYPES_H */
