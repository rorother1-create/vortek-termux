/* Unit tests for choosing the Vulkan library (custom driver vs system) and for the BCeNabler policy, with a fake libadrenotools. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bcn_support.h"
#include "vulkan_loader.h"

static int failures = 0, checks = 0;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL (line %d): ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------------------------------------------------------------- fake libadrenotools */
static int openCalls = 0, typeCalls = 0, patchCalls = 0;
static int lastMode, lastFlags, fakeType = VORTEK_BCN_PATCH;
static char lastTmp[PATH_MAX], lastHooks[PATH_MAX], lastDir[PATH_MAX], lastName[256];
static const char* lastRedirect; static void** lastMapping;
static uint32_t lastMajor, lastMinor, lastVendor;
static void* lastPatchFn;
static bool openFails = false, patchFails = false;
static void* const FAKE_HANDLE = (void*)0x1234;

static void* fakeOpen(int mode, int flags, const char* tmp, const char* hooks, const char* dir, const char* name, const char* redirect, void** mapping) {
    openCalls++;
    lastMode = mode; lastFlags = flags; lastRedirect = redirect; lastMapping = mapping;
    snprintf(lastTmp, sizeof(lastTmp), "%s", tmp ? tmp : "(null)");
    snprintf(lastHooks, sizeof(lastHooks), "%s", hooks ? hooks : "(null)");
    snprintf(lastDir, sizeof(lastDir), "%s", dir ? dir : "(null)");
    snprintf(lastName, sizeof(lastName), "%s", name ? name : "(null)");
    return openFails ? NULL : FAKE_HANDLE;
}
static int fakeGetType(uint32_t major, uint32_t minor, uint32_t vendor) { typeCalls++; lastMajor = major; lastMinor = minor; lastVendor = vendor; return fakeType; }
static bool fakePatch(void* fn) { patchCalls++; lastPatchFn = fn; return !patchFails; }
static const AdrenotoolsApi fakeApi = {fakeOpen, fakeGetType, fakePatch};

/* ---------------------------------------------------------------- helpers */
static char root[PATH_MAX];
static const char* const systemLibs[] = {"/nonexistent/libvulkan.so", "libc.so.6", "libc.so", NULL};   /* stand-ins for /system/... */

static void writeFile(const char* dir, const char* name, const char* content, mode_t mode) {
    char path[PATH_MAX + 256]; snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE* f = fopen(path, "wb"); if (!f) { perror(path); exit(2); }
    fputs(content, f); fclose(f); chmod(path, mode);
}

static DriverOptions baseOptions(const char* hooks, const char* tmp) {
    DriverOptions o = {0};
    o.hooksDir = hooks; o.tmpDir = tmp; o.systemLibraries = systemLibs; o.driverSearchPath = root;
    return o;
}

static bool isSystem(void* handle, const DriverLoadInfo* info) {
    return handle && handle != FAKE_HANDLE && !info->custom && strstr(info->description, "system GPU driver");
}

int main(void) {
    snprintf(root, sizeof(root), "%s/vortek-loadtest-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(root)) { perror("mkdtemp"); return 2; }
    chmod(root, 0755);
    char pkg[PATH_MAX + 32], hooks[PATH_MAX + 32], emptyHooks[PATH_MAX + 32], tmpDir[PATH_MAX + 32];
    snprintf(pkg, sizeof(pkg), "%s/turnip", root); mkdir(pkg, 0755); chmod(pkg, 0755);
    snprintf(hooks, sizeof(hooks), "%s/hooks", root); mkdir(hooks, 0755);
    snprintf(emptyHooks, sizeof(emptyHooks), "%s/nohooks", root); mkdir(emptyHooks, 0755);
    snprintf(tmpDir, sizeof(tmpDir), "%s/tmp", root);
    writeFile(pkg, "meta.json", "{\"schemaVersion\":1,\"name\":\"Turnip\",\"driverVersion\":\"24.1\",\"libraryName\":\"libvulkan_freedreno.so\",\"minApi\":28}", 0644);
    writeFile(pkg, "libvulkan_freedreno.so", "ELF", 0755);
    writeFile(hooks, "libmain_hook.so", "ELF", 0755);
    writeFile(hooks, "libhook_impl.so", "ELF", 0755);
    DriverLoadInfo info;

    /* no custom driver: the system one, skipping candidates that do not exist */
    { DriverOptions o = baseOptions(hooks, tmpDir);
      void* h = VulkanLoader_open(&o, &fakeApi, &info);
      CHECK(isSystem(h, &info) && openCalls == 0, "no --driver -> system driver (%s)", info.description); }

    /* a valid package goes through adrenotools with the right arguments */
    { DriverOptions o = baseOptions(hooks, tmpDir); o.driver = "turnip";
      void* h = VulkanLoader_open(&o, &fakeApi, &info);
      CHECK(h == FAKE_HANDLE && info.custom && openCalls == 1, "custom driver loaded");
      CHECK(lastMode == (RTLD_NOW | RTLD_LOCAL) && lastFlags == VORTEK_ADRENOTOOLS_DRIVER_CUSTOM, "dlopen mode/flags");
      CHECK(!strcmp(lastName, "libvulkan_freedreno.so"), "library name from meta.json: %s", lastName);
      CHECK(lastDir[0] == '/' && lastDir[strlen(lastDir) - 1] == '/' && strstr(lastDir, "/turnip/"), "driver dir with trailing slash: %s", lastDir);
      CHECK(!strcmp(lastHooks, hooks) && !strcmp(lastTmp, tmpDir), "hooks/tmp dirs");
      CHECK(lastRedirect == NULL && lastMapping == NULL, "no redirect / mapping");
      struct stat st; CHECK(stat(tmpDir, &st) == 0 && S_ISDIR(st.st_mode), "tmp dir created");
      CHECK(strstr(info.description, "Turnip") && strstr(info.description, "24.1"), "description: %s", info.description); }

    /* the temporary directory is created even when its parent does not exist yet */
    { char nested[PATH_MAX + 64]; snprintf(nested, sizeof(nested), "%s/not-yet/driver-tmp", root);
      DriverOptions o = baseOptions(hooks, nested); o.driver = "turnip";
      VulkanLoader_open(&o, &fakeApi, &info);
      struct stat st; CHECK(stat(nested, &st) == 0 && S_ISDIR(st.st_mode), "tmp dir and parent created"); }
    openCalls = 1;

    /* every failure: fall back to the system driver, or fail with --driver-strict */
    struct { const char* label; const char* driver; const AdrenotoolsApi* api; const char* hooksDir; bool failOpen; int api_level; int expectOpenCalls; } cases[] = {
        {"unknown package",        "nope",   &fakeApi, hooks,      false, 33, 0},
        {"Android too old for it", "turnip", &fakeApi, hooks,      false, 27, 0},
        {"no adrenotools in build", "turnip", NULL,    hooks,      false, 33, 0},
        {"hook libraries missing", "turnip", &fakeApi, emptyHooks, false, 33, 0},
        {"adrenotools cannot load", "turnip", &fakeApi, hooks,     true,  33, 1},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (int strict = 0; strict <= 1; strict++) {
            openCalls = 0; openFails = cases[i].failOpen;
            DriverOptions o = baseOptions(cases[i].hooksDir, tmpDir);
            o.driver = cases[i].driver; o.strict = strict; o.deviceApiLevel = cases[i].api_level;
            void* h = VulkanLoader_open(&o, cases[i].api, &info);
            if (strict) CHECK(h == NULL && openCalls == cases[i].expectOpenCalls, "%s, strict -> nothing loaded", cases[i].label);
            else CHECK(isSystem(h, &info) && openCalls == cases[i].expectOpenCalls, "%s -> system driver (%s, calls %d)", cases[i].label, info.description, openCalls);
        }
    }
    openFails = false;

    /* --libvulkan wins over everything and never touches adrenotools */
    { openCalls = 0; DriverOptions o = baseOptions(hooks, tmpDir); o.driver = "turnip"; o.libvulkanPath = "libc.so.6";
      void* h = VulkanLoader_open(&o, &fakeApi, &info);
      CHECK(h && h != FAKE_HANDLE && !info.custom && openCalls == 0, "--libvulkan override");
      o.libvulkanPath = "/nonexistent.so";
      CHECK(VulkanLoader_open(&o, &fakeApi, &info) == NULL, "--libvulkan that cannot be opened does not fall back"); }

    /* no system library at all */
    { const char* const none[] = {"/nonexistent/a.so", NULL}; DriverOptions o = baseOptions(hooks, tmpDir); o.systemLibraries = none;
      CHECK(VulkanLoader_open(&o, &fakeApi, &info) == NULL, "no system library -> NULL"); }

    /* ---- BCeNabler policy */
    uint32_t blob = (512u << 22) | (490u << 12) | 5;   /* Qualcomm blob 512.490 */
    void* fn = (void*)0xABCD;

    CHECK(Bcn_apply(BCN_MODE_OFF, &fakeApi, 0x5143, blob, fn) == BCN_DISABLED && typeCalls == 0 && patchCalls == 0, "--bcn off touches nothing");
    CHECK(Bcn_apply(BCN_MODE_AUTO, NULL, 0x5143, blob, fn) == BCN_UNAVAILABLE, "no adrenotools");

    fakeType = VORTEK_BCN_PATCH;
    CHECK(Bcn_apply(BCN_MODE_AUTO, &fakeApi, 0x5143, blob, fn) == BCN_PATCHED && patchCalls == 1 && lastPatchFn == fn, "patchable driver gets patched with the right pointer");
    CHECK(lastMajor == 512 && lastMinor == 490 && lastVendor == 0x5143, "version decoded as %u.%u (the 7-bit API macro would give 0)", lastMajor, lastMinor);

    patchFails = true;
    CHECK(Bcn_apply(BCN_MODE_AUTO, &fakeApi, 0x5143, blob, fn) == BCN_PATCH_FAILED, "failed patch is reported");
    patchFails = false;

    patchCalls = 0;
    CHECK(Bcn_apply(BCN_MODE_AUTO, &fakeApi, 0x5143, blob, NULL) == BCN_PATCH_FAILED && patchCalls == 0, "no function pointer -> never patch");
    fakeType = VORTEK_BCN_BLOB;
    CHECK(Bcn_apply(BCN_MODE_AUTO, &fakeApi, 0x5143, blob, fn) == BCN_NATIVE && patchCalls == 0, "driver with native BCn is left alone");
    fakeType = VORTEK_BCN_INCOMPATIBLE;
    CHECK(Bcn_apply(BCN_MODE_AUTO, &fakeApi, 0x13B5, blob, fn) == BCN_NOT_SUPPORTED_DRIVER && patchCalls == 0, "other vendors are never patched");
    for (int r = 0; r <= BCN_UNAVAILABLE; r++) CHECK(Bcn_describe((BcnResult)r)[0] != '\0', "description %d", r);

    char cmd[PATH_MAX + 32]; snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root); if (system(cmd)) {}
    printf("%s: %d checks, %d failure(s)\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
