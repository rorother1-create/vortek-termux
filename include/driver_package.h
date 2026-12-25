#ifndef VORTEK_DRIVER_PACKAGE_H
#define VORTEK_DRIVER_PACKAGE_H

#include <limits.h>
#include <stdbool.h>

/*
 * A custom GPU driver package: a directory holding the driver library and a meta.json that describes it, the format used by
 * libadrenotools driver packages:
 *
 *     my-driver/
 *         meta.json            {"schemaVersion":1, "name":"...", "vendor":"Mesa", "driverVersion":"...", "minApi":28,
 *                               "libraryName":"libvulkan_freedreno.so", ...}
 *         libvulkan_freedreno.so
 *
 * The library to load is `libraryName` from meta.json. Without it the directory is searched for libvulkan_*.so, then vulkan*.so.
 */

typedef struct DriverPackage {
    char directory[PATH_MAX];     /* absolute, ends with '/' */
    char libraryName[256];        /* plain file name inside `directory` */
    char name[128];
    char vendor[64];
    char driverVersion[64];
    char author[128];
    char packageVersion[64];
    long schemaVersion;           /* 0 when meta.json does not say */
    long minApi;                  /* 0 when meta.json does not say */
} DriverPackage;

typedef enum DriverPackageStatus {
    DRIVER_PACKAGE_OK = 0,
    DRIVER_PACKAGE_NOT_FOUND,         /* no such directory / name */
    DRIVER_PACKAGE_NO_META_JSON,      /* directory without meta.json (and no library given directly) */
    DRIVER_PACKAGE_BAD_META_JSON,     /* meta.json is not a valid JSON object */
    DRIVER_PACKAGE_NO_LIBRARY,        /* the library named by meta.json (or any libvulkan_*.so) is not there */
    DRIVER_PACKAGE_UNSAFE_LIBRARY_NAME, /* libraryName is not a plain file name (path separators, "..") */
    DRIVER_PACKAGE_UNSAFE_PERMISSIONS,  /* the directory or library is writable by everyone */
    DRIVER_PACKAGE_API_TOO_OLD,       /* meta.json minApi is above this device's Android API level */
} DriverPackageStatus;

/*
 * `nameOrPath`: a directory, the path of its meta.json, or the path of the driver library itself; or a bare name that is looked
 * up as <dir>/<name> in each directory of `searchPath` (colon separated).
 * `deviceApiLevel`: Android API level of this device, 0 = unknown (the minApi check is skipped).
 */
extern DriverPackageStatus DriverPackage_load(const char* nameOrPath, const char* searchPath, int deviceApiLevel, DriverPackage* out);

extern const char* DriverPackage_statusText(DriverPackageStatus status);

#endif
