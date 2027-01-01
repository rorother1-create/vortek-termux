#ifndef VORTEK_AHB_COMPAT_H
#define VORTEK_AHB_COMPAT_H

/*
 * Minimal AHardwareBuffer shim, resolved with dlopen at runtime.
 *
 * Termux builds against an old API level where <android/hardware_buffer.h> hides
 * these functions, and libnativewindow/libandroid may not be linkable. The server
 * only needs three calls (allocate / release / native handle) for the fallback
 * path of ResourceMemory_allocate, so they are looked up lazily instead.
 */

#include <stdint.h>
#include "native_handle.h"

typedef struct AHardwareBuffer AHardwareBuffer;

typedef struct AHardwareBuffer_Desc {
    uint32_t width;
    uint32_t height;
    uint32_t layers;
    uint32_t format;
    uint64_t usage;
    uint32_t stride;
    uint32_t rfu0;
    uint64_t rfu1;
} AHardwareBuffer_Desc;

enum {
    AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM = 1,
    AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM = 5,   /* not in the NDK headers, supported by gralloc */
    AHARDWAREBUFFER_FORMAT_BLOB = 0x21,
};

enum {
    AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN = 3UL,
    AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN = 3UL << 4,
    AHARDWAREBUFFER_USAGE_CPU_READ_RARELY = 2UL,
    AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY = 1UL << 11,
    AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE = 1UL << 8,
    AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER = 1UL << 9,
};

extern int AHardwareBuffer_allocate(const AHardwareBuffer_Desc* desc, AHardwareBuffer** outBuffer);
extern void AHardwareBuffer_release(AHardwareBuffer* buffer);
extern int AHardwareBuffer_getFd(AHardwareBuffer* buffer);   /* first fd of the native handle, or -1 */

/* Android 8.0+ (API 26). On older systems describe() zeroes `outDesc` and send returns non-zero. */
extern void AHardwareBuffer_describe(const AHardwareBuffer* buffer, AHardwareBuffer_Desc* outDesc);
extern int AHardwareBuffer_sendHandleToUnixSocket(const AHardwareBuffer* buffer, int socketFd);

#endif
