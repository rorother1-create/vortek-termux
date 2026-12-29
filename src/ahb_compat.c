#include <dlfcn.h>
#include <pthread.h>
#include <stddef.h>
#include <string.h>

#include "ahb_compat.h"

typedef int (*PFN_allocate)(const AHardwareBuffer_Desc*, AHardwareBuffer**);
typedef void (*PFN_release)(AHardwareBuffer*);
typedef const native_handle_t* (*PFN_getNativeHandle)(const AHardwareBuffer*);
typedef void (*PFN_describe)(const AHardwareBuffer*, AHardwareBuffer_Desc*);
typedef int (*PFN_send)(const AHardwareBuffer*, int);

static PFN_allocate pfnAllocate;
static PFN_release pfnRelease;
static PFN_getNativeHandle pfnGetNativeHandle;
static PFN_describe pfnDescribe;
static PFN_send pfnSend;
static pthread_once_t loadOnce = PTHREAD_ONCE_INIT;

static void loadFunctions(void) {
    static const char* libs[] = {"libnativewindow.so", "libandroid.so"};
    for (size_t i = 0; i < sizeof(libs) / sizeof(libs[0]) && !pfnAllocate; i++) {
        void* lib = dlopen(libs[i], RTLD_NOW | RTLD_LOCAL);
        if (!lib) continue;
        pfnAllocate = (PFN_allocate)dlsym(lib, "AHardwareBuffer_allocate");
        pfnRelease = (PFN_release)dlsym(lib, "AHardwareBuffer_release");
        pfnGetNativeHandle = (PFN_getNativeHandle)dlsym(lib, "AHardwareBuffer_getNativeHandle");
        pfnDescribe = (PFN_describe)dlsym(lib, "AHardwareBuffer_describe");
        pfnSend = (PFN_send)dlsym(lib, "AHardwareBuffer_sendHandleToUnixSocket");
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

void AHardwareBuffer_describe(const AHardwareBuffer* buffer, AHardwareBuffer_Desc* outDesc) {
    pthread_once(&loadOnce, loadFunctions);
    memset(outDesc, 0, sizeof(*outDesc));
    if (pfnDescribe && buffer) pfnDescribe(buffer, outDesc);
}

int AHardwareBuffer_sendHandleToUnixSocket(const AHardwareBuffer* buffer, int socketFd) {
    pthread_once(&loadOnce, loadFunctions);
    if (!pfnSend || !buffer) return -1;
    return pfnSend(buffer, socketFd);
}
