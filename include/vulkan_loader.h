#ifndef VORTEK_VULKAN_LOADER_H
#define VORTEK_VULKAN_LOADER_H

#include "adrenotools_bridge.h"
#include "driver_package.h"

/* Which Vulkan library vortek-server runs on: a custom GPU driver package, or the Android system driver. */

typedef struct DriverOptions {
    const char* libvulkanPath;       /* --libvulkan: dlopen exactly this library (development / tests) */
    const char* driver;              /* --driver: package name or path; NULL = the system GPU driver */
    const char* driverSearchPath;    /* colon separated directories searched for a bare package name */
    const char* hooksDir;            /* where libmain_hook.so and libhook_impl.so are installed */
    const char* tmpDir;              /* scratch directory for adrenotools (only used on Android < 10) */
    bool strict;                     /* fail instead of falling back to the system driver */
    int deviceApiLevel;              /* 0 = unknown */
    const char* const* systemLibraries;   /* NULL-terminated list; NULL = the built-in /system paths */
} DriverOptions;

typedef struct DriverLoadInfo {
    bool custom;                     /* a custom driver was loaded */
    DriverPackage package;           /* valid when custom */
    DriverPackageStatus packageStatus;
    char description[PATH_MAX + 512];   /* name + full library path + version */
} DriverLoadInfo;

/* Returns the dlopen/adrenotools handle of the Vulkan library, or NULL. Never uses a bare "libvulkan.so". */
extern void* VulkanLoader_open(const DriverOptions* options, const AdrenotoolsApi* adrenotools, DriverLoadInfo* info);

#endif
