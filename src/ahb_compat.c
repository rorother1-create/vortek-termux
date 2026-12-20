#include <dlfcn.h>
#include <pthread.h>
#include <stddef.h>

#include "ahb_compat.h"

typedef int (*PFN_allocate)(const AHardwareBuffer_Desc*, AHardwareBuffer**);
typedef void (*PFN_release)(AHardwareBuffer*);
typedef const native_handle_t* (*PFN_getNativeHandle)(const AHardwareBuffer*);

static PFN_allocate pfnAllocate;
static PFN_release pfnRelease;
static PFN_getNativeHandle pfnGetNativeHandle;
static pthread_once_t loadOnce = PTHREAD_ONCE_INIT;

static void loadFunctions(void) {
    static const char* libs[] = {"libnativewindow.so", "libandroid.so"};
    for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]) && !pfnAllocate; i++) {
        void* lib = dlopen(libs[i], RTLD_NOW | RTLD_LOCAL);
        if (!lib) continue;
        pfnAllocate = (PFN_allocate)dlsym(lib, "AHardwareBuffer_allocate");
        pfnRelease = (PFN_release)dlsym(lib, "AHardwareBuffer_release");
        pfnGetNativeHandle = (PFN_getNativeHandle)dlsym(lib, "AHardwareBuffer_getNativeHandle");
    }
}

int AHardwareBuffer_allocate(const AHardwareBuffer_Desc* desc, AHardwareBuffer** outBuffer) {
    pthread_once(&loadOnce, loadFunctions);
    if (!pfnAllocate) return -1;
    return pfnAllocate(desc, outBuffer);
}

void AHardwareBuffer_release(AHardwareBuffer* buffer) {
    pthread_once(&loadOnce, loadFunctions);
    if (pfnRelease && buffer) pfnRelease(buffer);
}

int AHardwareBuffer_getFd(AHardwareBuffer* buffer) {
    pthread_once(&loadOnce, loadFunctions);
    if (!pfnGetNativeHandle || !buffer) return -1;
    const native_handle_t* nativeHandle = pfnGetNativeHandle(buffer);
    return (nativeHandle && nativeHandle->numFds > 0) ? nativeHandle->data[0] : -1;
}
