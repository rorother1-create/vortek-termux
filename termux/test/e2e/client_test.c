/*
 * Loads the built client library the way the Vulkan loader does and talks to the real server. Needs no GPU: the server runs
 * with termux/test/e2e/fakevk.c as its "libvulkan".
 *
 *   client_test /path/to/libvulkan_vortek.so [rounds] [--devices N --first NAME]
 *
 * Without options: vkEnumerateInstanceVersion round trips (rounds > 1), or one pass over the instance extension list and
 * Xlib/XCB surface creation.
 * With --devices: creates an instance, enumerates the physical devices (count query, then fill) and checks how many the app
 * sees and that the first one's name contains NAME.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define VK_NO_PROTOTYPES
#include "vulkan/vulkan.h"

typedef PFN_vkVoidFunction (*PFN_gipa)(void*, const char*);

static int fail(const char* msg) { printf("FAIL: %s\n", msg); return 1; }

static int hasExt(VkExtensionProperties* list, uint32_t n, const char* name) {
    for (uint32_t i = 0; i < n; i++) if (strcmp(list[i].extensionName, name) == 0) return 1;
    return 0;
}

static int checkDevices(PFN_gipa gipa, int expectedCount, const char* expectedFirst) {
    PFN_vkCreateInstance createInstance = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    PFN_vkEnumeratePhysicalDevices enumDevices = (PFN_vkEnumeratePhysicalDevices)gipa(NULL, "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties getProps = (PFN_vkGetPhysicalDeviceProperties)gipa(NULL, "vkGetPhysicalDeviceProperties");
    if (!createInstance || !enumDevices || !getProps) return fail("instance/device entry points not resolved");

    VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    VkInstance instance = VK_NULL_HANDLE;
    if (createInstance(&info, NULL, &instance) != VK_SUCCESS || !instance) return fail("vkCreateInstance failed");

    uint32_t count = 0;
    if (enumDevices(instance, &count, NULL) != VK_SUCCESS) return fail("device count query failed");
    if ((int)count != expectedCount) { printf("FAIL: the app sees %u device(s), expected %d\n", count, expectedCount); return 1; }

    VkPhysicalDevice devices[8] = {0};
    uint32_t n = count;
    if (enumDevices(instance, &n, devices) != VK_SUCCESS || n != count) return fail("device list query failed");

    if (count > 1) {   /* a too-small buffer must give VK_INCOMPLETE and still fill what fits */
        uint32_t one = 1; VkPhysicalDevice first[1] = {0};
        if (enumDevices(instance, &one, first) != VK_INCOMPLETE || one != 1 || !first[0]) return fail("a 1-entry buffer must give VK_INCOMPLETE");
    }

    if (expectedFirst) {
        VkPhysicalDeviceProperties props;
        getProps(devices[0], &props);
        if (!strstr(props.deviceName, expectedFirst)) { printf("FAIL: first device is '%s', expected one containing '%s'\n", props.deviceName, expectedFirst); return 1; }
        printf("PASS: app sees %u device(s), first = %s\n", count, props.deviceName);
    }
    else printf("PASS: app sees %u device(s)\n", count);
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s libvulkan_vortek.so [rounds] [--devices N --first NAME]\n", argv[0]); return 2; }
    int rounds = 1, expectedDevices = -1;
    const char* expectedFirst = NULL;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--devices") && i + 1 < argc) expectedDevices = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--first") && i + 1 < argc) expectedFirst = argv[++i];
        else rounds = atoi(argv[i]);
    }

    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) { printf("FAIL dlopen: %s\n", dlerror()); return 1; }
    PFN_gipa gipa = (PFN_gipa)dlsym(lib, "vk_icdGetInstanceProcAddr");
    if (!gipa) return fail("vk_icdGetInstanceProcAddr not exported");

    if (expectedDevices >= 0) return checkDevices(gipa, expectedDevices, expectedFirst);

    PFN_vkEnumerateInstanceVersion ver = (PFN_vkEnumerateInstanceVersion)gipa(NULL, "vkEnumerateInstanceVersion");
    if (!ver) return fail("client could not reach the server (entry point not resolved)");
    for (int i = 0; i < rounds; i++) {
        uint32_t v = 0;
        VkResult r = ver(&v);
        if (r != VK_SUCCESS || v != VK_MAKE_API_VERSION(0, 1, 3, 0)) { printf("FAIL: round %d result=%d version=0x%x\n", i, r, v); return 1; }
    }

    if (rounds == 1) {   /* the extension / surface checks run once */
        PFN_vkEnumerateInstanceExtensionProperties enumExt = (PFN_vkEnumerateInstanceExtensionProperties)gipa(NULL, "vkEnumerateInstanceExtensionProperties");
        if (!enumExt) return fail("vkEnumerateInstanceExtensionProperties not resolved");
        uint32_t count = 0;
        if (enumExt(NULL, &count, NULL) != VK_SUCCESS) return fail("extension count query failed");
        VkExtensionProperties* exts = calloc(count + 8, sizeof(*exts));
        uint32_t n = count;
        if (enumExt(NULL, &n, exts) != VK_SUCCESS || n != count) return fail("extension list query failed");

        if (!hasExt(exts, n, "VK_KHR_surface")) return fail("VK_KHR_surface missing");
        if (!hasExt(exts, n, "VK_KHR_xlib_surface")) return fail("VK_KHR_xlib_surface missing");
        if (!hasExt(exts, n, "VK_KHR_xcb_surface")) return fail("VK_KHR_xcb_surface missing");
        if (hasExt(exts, n, "VK_KHR_android_surface")) return fail("VK_KHR_android_surface must be hidden");
        if (!hasExt(exts, n, "VK_EXT_debug_utils")) return fail("driver extension VK_EXT_debug_utils was dropped");

        PFN_vkCreateXlibSurfaceKHR createXlib = (PFN_vkCreateXlibSurfaceKHR)gipa(NULL, "vkCreateXlibSurfaceKHR");
        PFN_vkCreateXcbSurfaceKHR createXcb = (PFN_vkCreateXcbSurfaceKHR)gipa(NULL, "vkCreateXcbSurfaceKHR");
        PFN_vkGetPhysicalDeviceXcbPresentationSupportKHR xcbSupport = (PFN_vkGetPhysicalDeviceXcbPresentationSupportKHR)gipa(NULL, "vkGetPhysicalDeviceXcbPresentationSupportKHR");
        if (!createXlib || !createXcb || !xcbSupport) return fail("surface entry points not resolved");

        VkSurfaceKHR xlibSurface = VK_NULL_HANDLE, xcbSurface = VK_NULL_HANDLE;
        VkXlibSurfaceCreateInfoKHR xlibInfo = {.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR, .window = 0x600003};
        VkXcbSurfaceCreateInfoKHR xcbInfo = {.sType = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR, .window = 0x600004};
        if (createXlib(NULL, &xlibInfo, NULL, &xlibSurface) != VK_SUCCESS || !xlibSurface) return fail("Xlib surface creation failed");
        if (createXcb(NULL, &xcbInfo, NULL, &xcbSurface) != VK_SUCCESS || !xcbSurface) return fail("XCB surface creation failed");
        if (xlibSurface == xcbSurface) return fail("surfaces must be distinct objects");
        if (!xcbSupport(NULL, 0, NULL, 0)) return fail("XCB presentation support must be reported");
        free(exts);
        printf("PASS: extensions (xlib+xcb surfaces, android hidden) and Xlib/XCB surface creation\n");
    }

    printf("PASS: %d round trip(s) through vortek-server\n", rounds);
    return 0;
}
