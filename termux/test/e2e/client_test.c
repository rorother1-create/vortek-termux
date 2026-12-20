/*
 * Loads the built client library the way the Vulkan loader does and talks to the real server.
 * Needs no GPU: the server runs with termux/test/e2e/fakevk.c as its "libvulkan".
 *
 *   client_test /path/to/libvulkan_vortek.so [rounds]
 *
 * Checks: vkEnumerateInstanceVersion round trips, the instance extension list (Xlib + XCB surfaces
 * present, Android surface hidden, driver extensions kept) and creation of Xlib and XCB surfaces.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

typedef void* (*PFN_gipa)(void*, const char*);
typedef int (*PFN_ver)(uint32_t*);
typedef struct { char extensionName[256]; uint32_t specVersion; } Ext;
typedef int (*PFN_enumExt)(const char*, uint32_t*, Ext*);
typedef struct { int sType; const void* pNext; uint32_t flags; void* dpy; unsigned long window; } XlibInfo;
typedef struct { int sType; const void* pNext; uint32_t flags; void* connection; uint32_t window; } XcbInfo;
typedef int (*PFN_createXlib)(void*, const XlibInfo*, const void*, uint64_t*);
typedef int (*PFN_createXcb)(void*, const XcbInfo*, const void*, uint64_t*);
typedef uint32_t (*PFN_xcbSupport)(void*, uint32_t, void*, uint32_t);

static int fail(const char* msg) { printf("FAIL: %s\n", msg); return 1; }

static int hasExt(Ext* list, uint32_t n, const char* name) {
    for (uint32_t i = 0; i < n; i++) if (strcmp(list[i].extensionName, name) == 0) return 1;
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s libvulkan_vortek.so [rounds]\n", argv[0]); return 2; }
    int rounds = argc > 2 ? atoi(argv[2]) : 1;

    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) { printf("FAIL dlopen: %s\n", dlerror()); return 1; }
    PFN_gipa gipa = (PFN_gipa)dlsym(lib, "vk_icdGetInstanceProcAddr");
    if (!gipa) return fail("vk_icdGetInstanceProcAddr not exported");

    PFN_ver ver = (PFN_ver)gipa(NULL, "vkEnumerateInstanceVersion");
    if (!ver) return fail("client could not reach the server (entry point not resolved)");
    for (int i = 0; i < rounds; i++) {
        uint32_t v = 0;
        int r = ver(&v);
        if (r != 0 || v != ((1u << 22) | (3u << 12))) { printf("FAIL: round %d result=%d version=0x%x\n", i, r, v); return 1; }
    }

    if (rounds == 1) {   /* the extension / surface checks run once */
        PFN_enumExt enumExt = (PFN_enumExt)gipa(NULL, "vkEnumerateInstanceExtensionProperties");
        if (!enumExt) return fail("vkEnumerateInstanceExtensionProperties not resolved");
        uint32_t count = 0;
        if (enumExt(NULL, &count, NULL) != 0) return fail("extension count query failed");
        Ext* exts = calloc(count + 8, sizeof(Ext));
        uint32_t n = count;
        if (enumExt(NULL, &n, exts) != 0 || n != count) return fail("extension list query failed");

        if (!hasExt(exts, n, "VK_KHR_surface")) return fail("VK_KHR_surface missing");
        if (!hasExt(exts, n, "VK_KHR_xlib_surface")) return fail("VK_KHR_xlib_surface missing");
        if (!hasExt(exts, n, "VK_KHR_xcb_surface")) return fail("VK_KHR_xcb_surface missing");
        if (hasExt(exts, n, "VK_KHR_android_surface")) return fail("VK_KHR_android_surface must be hidden");
        if (!hasExt(exts, n, "VK_EXT_debug_utils")) return fail("driver extension VK_EXT_debug_utils was dropped");

        PFN_createXlib createXlib = (PFN_createXlib)gipa(NULL, "vkCreateXlibSurfaceKHR");
        PFN_createXcb createXcb = (PFN_createXcb)gipa(NULL, "vkCreateXcbSurfaceKHR");
        PFN_xcbSupport xcbSupport = (PFN_xcbSupport)gipa(NULL, "vkGetPhysicalDeviceXcbPresentationSupportKHR");
        if (!createXlib || !createXcb || !xcbSupport) return fail("surface entry points not resolved");

        uint64_t xlibSurface = 0, xcbSurface = 0;
        XlibInfo xlibInfo = {.window = 0x600003};
        XcbInfo xcbInfo = {.window = 0x600004};
        if (createXlib(NULL, &xlibInfo, NULL, &xlibSurface) != 0 || !xlibSurface) return fail("Xlib surface creation failed");
        if (createXcb(NULL, &xcbInfo, NULL, &xcbSurface) != 0 || !xcbSurface) return fail("XCB surface creation failed");
        if (xlibSurface == xcbSurface) return fail("surfaces must be distinct objects");
        if (!xcbSupport(NULL, 0, NULL, 0)) return fail("XCB presentation support must be reported");
        free(exts);
        printf("PASS: extensions (xlib+xcb surfaces, android hidden) and Xlib/XCB surface creation\n");
    }

    printf("PASS: %d round trip(s) through vortek-server\n", rounds);
    return 0;
}
