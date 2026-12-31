#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common.h"
#include "vulkan_loader.h"

/*
 * System libraries are always absolute paths. A bare "libvulkan.so" would resolve to the Khronos loader that Termux installs
 * in $PREFIX/lib, which would enumerate Vortek's own ICD again and loop back into this server.
 */
static const char* const defaultSystemLibraries[] = {LIBVULKAN_PATH, "/system/lib/libvulkan.so", NULL};

static void* openSystemDriver(const DriverOptions* options, DriverLoadInfo* info) {
    const char* const* candidates = options->systemLibraries ? options->systemLibraries : defaultSystemLibraries;
    for (int i = 0; candidates[i]; i++) {
        void* handle = dlopen(candidates[i], RTLD_NOW | RTLD_LOCAL);
        if (handle) {
            snprintf(info->description, sizeof(info->description), "system GPU driver (%s)", candidates[i]);
            return handle;
        }
    }
    println("vortek-server: unable to open the system Vulkan library: %s", dlerror());
    return NULL;
}

static bool fileExistsIn(const char* directory, const char* name) {
    char path[PATH_MAX + 64];
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    return access(path, F_OK) == 0;
}

/* The parent may not exist yet: --check-driver can run before any server has created the socket directory. */
static void makeTmpDir(const char* path) {
    if (mkdir(path, 0700) == 0 || errno != ENOENT) return;

    char parent[PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", path);
    char* slash = strrchr(parent, '/');
    if (!slash || slash == parent) return;
    *slash = '\0';
    mkdir(parent, 0700);
    mkdir(path, 0700);
}

static void* openCustomDriver(const DriverOptions* options, const AdrenotoolsApi* adrenotools, DriverLoadInfo* info) {
    info->packageStatus = DriverPackage_load(options->driver, options->driverSearchPath, options->deviceApiLevel, &info->package);
    if (info->packageStatus != DRIVER_PACKAGE_OK) {
        println("vortek-server: custom driver '%s': %s", options->driver, DriverPackage_statusText(info->packageStatus));
        return NULL;
    }
    if (!adrenotools || !adrenotools->openLibvulkan) {
        println("vortek-server: custom drivers need libadrenotools, which this build does not include (arm64 only)");
        return NULL;
    }
    if (!options->hooksDir || !fileExistsIn(options->hooksDir, "libmain_hook.so") || !fileExistsIn(options->hooksDir, "libhook_impl.so")) {
        println("vortek-server: adrenotools hook libraries (libmain_hook.so, libhook_impl.so) not found in %s",
                options->hooksDir ? options->hooksDir : "(no directory)");
        return NULL;
    }
    if (options->tmpDir) makeTmpDir(options->tmpDir);
    /*
     * Termux's libandroid-stub puts a stand-in libbinder_ndk.so (no SONAME) in $PREFIX/lib, and Android's libui.so
     * cannot use it. Load the system's by full path first: adrenotools' namespaces share what is already loaded, so no
     * search path comes into it. Harmless if it fails.
     */
    dlopen("/system/lib64/libbinder_ndk.so", RTLD_NOW | RTLD_GLOBAL);
    dlerror();   /* so that what is reported below comes from this attempt */

    void* handle = adrenotools->openLibvulkan(RTLD_NOW | RTLD_LOCAL, VORTEK_ADRENOTOOLS_DRIVER_CUSTOM, options->tmpDir, options->hooksDir,
                                              info->package.directory, info->package.libraryName, NULL, NULL);
    if (!handle) {
        const char* reason = dlerror();
        println("vortek-server: adrenotools could not load %s%s: %s", info->package.directory, info->package.libraryName,
                reason ? reason : "no linker error was reported");
        return NULL;
    }

    info->custom = true;
    const char* name = info->package.name[0] ? info->package.name : info->package.libraryName;
    snprintf(info->description, sizeof(info->description), "custom driver \"%s\" (%s%s)%s%s", name, info->package.directory,
             info->package.libraryName, info->package.driverVersion[0] ? ", " : "", info->package.driverVersion);
    return handle;
}

void* VulkanLoader_open(const DriverOptions* options, const AdrenotoolsApi* adrenotools, DriverLoadInfo* info) {
    memset(info, 0, sizeof(*info));

    if (options->libvulkanPath) {
        void* handle = dlopen(options->libvulkanPath, RTLD_NOW | RTLD_LOCAL);
        if (handle) snprintf(info->description, sizeof(info->description), "%s", options->libvulkanPath);
        else println("vortek-server: unable to open %s: %s", options->libvulkanPath, dlerror());
        return handle;
    }

    if (options->driver && *options->driver) {
        void* handle = openCustomDriver(options, adrenotools, info);
        if (handle) return handle;
        if (options->strict) return NULL;
        println("vortek-server: falling back to the system GPU driver");
    }

    return openSystemDriver(options, info);
}
