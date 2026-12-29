/*
 * X11 window-system test: drives the Vortek ICD directly (no Khronos loader, so nothing is emulated or filtered for
 * us) against a running vortek-server with a real Vulkan driver and a real X display. See x11_wsi.sh.
 *
 *   x11_wsi_test <libvulkan_vortek.so>
 */
#include <X11/Xlib.h>
#include <X11/Xlib-xcb.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "vulkan/vulkan.h"

typedef PFN_vkVoidFunction (*GetProc)(VkInstance, const char*);
static GetProc gpa;
static int failures;

#define FN(name) PFN_##name name = (PFN_##name)gpa(NULL, #name)
#define CHECK(cond, ...) do { \
        if (!(cond)) { failures++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } \
    } while (0)
#define MUST(cond, ...) do { \
        if (!(cond)) { printf("FATAL: "); printf(__VA_ARGS__); printf("\n"); exit(1); } \
    } while (0)

#define MAX_EXT 512

static const VkExtensionProperties* findExtension(const VkExtensionProperties* list, uint32_t count, const char* name) {
    for (uint32_t i = 0; i < count; i++) if (!strcmp(list[i].extensionName, name)) return &list[i];
    return NULL;
}

static void checkExtensionList(const char* label, const VkExtensionProperties* list, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        CHECK(list[i].extensionName[0] != '\0', "%s: entry %u is empty", label, i);
        CHECK(!findExtension(list, i, list[i].extensionName), "%s: %s listed twice", label, list[i].extensionName);
    }
}

static void expectExtension(const VkExtensionProperties* list, uint32_t count, const char* name, uint32_t specVersion) {
    const VkExtensionProperties* found = findExtension(list, count, name);
    CHECK(found, "%s is not advertised", name);
    if (found) CHECK(found->specVersion == specVersion, "%s: specVersion %u, expected %u", name, found->specVersion, specVersion);
}

static void expectHidden(const VkExtensionProperties* list, uint32_t count, const char* const* names, size_t n) {
    for (size_t i = 0; i < n; i++) CHECK(!findExtension(list, count, names[i]), "%s is advertised but not implemented", names[i]);
}

static void testInstanceExtensions(void) {
    FN(vkEnumerateInstanceExtensionProperties);
    static VkExtensionProperties list[MAX_EXT];
    uint32_t total = 0;
    MUST(vkEnumerateInstanceExtensionProperties(NULL, &total, NULL) == VK_SUCCESS && total > 0 && total < MAX_EXT, "instance extension count");

    uint32_t count = total;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, list) == VK_SUCCESS && count == total,
          "instance extensions: asked for %u, got %u", total, count);
    checkExtensionList("instance", list, count);
    expectExtension(list, count, "VK_KHR_surface", 25);
    expectExtension(list, count, "VK_KHR_xlib_surface", 6);
    expectExtension(list, count, "VK_KHR_xcb_surface", 6);
    expectExtension(list, count, "VK_KHR_get_surface_capabilities2", 1);
    static const char* const hidden[] = {"VK_KHR_android_surface", "VK_KHR_wayland_surface", "VK_EXT_headless_surface",
        "VK_EXT_swapchain_colorspace", "VK_EXT_surface_maintenance1", "VK_KHR_surface_protected_capabilities"};
    expectHidden(list, count, hidden, sizeof(hidden) / sizeof(hidden[0]));

    VkExtensionProperties two[3];
    memset(two, 0x5A, sizeof(two));
    count = 2;
    VkResult result = vkEnumerateInstanceExtensionProperties(NULL, &count, two);
    CHECK(result == VK_INCOMPLETE && count == 2, "short instance extension array: result %d count %u", result, count);
    CHECK((unsigned char)two[2].extensionName[0] == 0x5A, "short instance extension array was overrun");
}

static void testDeviceExtensions(VkPhysicalDevice gpu) {
    FN(vkEnumerateDeviceExtensionProperties);
    static VkExtensionProperties list[MAX_EXT];
    uint32_t total = 0;
    MUST(vkEnumerateDeviceExtensionProperties(gpu, NULL, &total, NULL) == VK_SUCCESS && total > 1 && total < MAX_EXT, "device extension count");

    uint32_t count = total;
    CHECK(vkEnumerateDeviceExtensionProperties(gpu, NULL, &count, list) == VK_SUCCESS && count == total,
          "device extensions: asked for %u, got %u", total, count);
    checkExtensionList("device", list, count);
    expectExtension(list, count, "VK_KHR_swapchain", 70);
    static const char* const hidden[] = {"VK_KHR_swapchain_mutable_format", "VK_KHR_incremental_present",
        "VK_EXT_hdr_metadata", "VK_EXT_swapchain_maintenance1", "VK_KHR_swapchain_maintenance1", "VK_GOOGLE_display_timing",
        "VK_KHR_shared_presentable_image", "VK_KHR_present_id", "VK_KHR_present_wait"};
    expectHidden(list, count, hidden, sizeof(hidden) / sizeof(hidden[0]));

    VkExtensionProperties one[2];
    memset(one, 0x5A, sizeof(one));
    count = 1;
    VkResult result = vkEnumerateDeviceExtensionProperties(gpu, NULL, &count, one);
    CHECK(result == VK_INCOMPLETE && count == 1, "short device extension array: result %d count %u", result, count);
    CHECK((unsigned char)one[1].extensionName[0] == 0x5A, "short device extension array was overrun");
}

static void testSurfaceQueries(VkPhysicalDevice gpu, VkSurfaceKHR surface, int depth) {
    FN(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    FN(vkGetPhysicalDeviceSurfaceFormatsKHR);
    FN(vkGetPhysicalDeviceSurfacePresentModesKHR);
    FN(vkGetPhysicalDeviceSurfaceCapabilities2KHR);
    FN(vkGetPhysicalDeviceSurfaceFormats2KHR);
    FN(vkGetPhysicalDevicePresentRectanglesKHR);

    VkSurfaceCapabilitiesKHR caps;
    MUST(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps) == VK_SUCCESS, "surface capabilities");
    VkCompositeAlphaFlagsKHR alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR |
        (depth == 32 ? VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR : VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR);
    CHECK(caps.supportedCompositeAlpha == alpha, "depth %d window: composite alpha 0x%x, expected 0x%x", depth, caps.supportedCompositeAlpha, alpha);

    VkSurfaceFormatKHR formats[3];
    memset(formats, 0x5A, sizeof(formats));
    uint32_t count = 1;
    VkResult result = vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats);
    CHECK(result == VK_INCOMPLETE && count == 1, "short format array: result %d count %u", result, count);
    CHECK(formats[1].format == 0x5A5A5A5A, "short format array was overrun");

    VkPresentModeKHR modes[2] = {(VkPresentModeKHR)1234, (VkPresentModeKHR)1234};
    count = 1;
    result = vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, modes);
    CHECK(result == VK_INCOMPLETE && count == 1 && modes[1] == 1234, "short present mode array: result %d count %u", result, count);

    CHECK(vkGetPhysicalDeviceSurfaceCapabilities2KHR && vkGetPhysicalDeviceSurfaceFormats2KHR, "surface_capabilities2 entry points missing");
    if (vkGetPhysicalDeviceSurfaceCapabilities2KHR && vkGetPhysicalDeviceSurfaceFormats2KHR) {
        VkPhysicalDeviceSurfaceInfo2KHR info = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR, NULL, surface};
        VkSurfaceCapabilities2KHR caps2 = {VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR};
        result = vkGetPhysicalDeviceSurfaceCapabilities2KHR(gpu, &info, &caps2);
        CHECK(result == VK_SUCCESS && !memcmp(&caps, &caps2.surfaceCapabilities, sizeof(caps)), "capabilities2 differs (result %d)", result);
        CHECK(caps2.sType == VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR, "capabilities2 sType overwritten");

        count = 0;
        result = vkGetPhysicalDeviceSurfaceFormats2KHR(gpu, &info, &count, NULL);
        CHECK(result == VK_SUCCESS && count == 2, "formats2 count: result %d count %u", result, count);
        VkSurfaceFormat2KHR formats2[2] = {{VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR}, {VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR}};
        count = 2;
        result = vkGetPhysicalDeviceSurfaceFormats2KHR(gpu, &info, &count, formats2);
        CHECK(result == VK_SUCCESS && count == 2 && formats2[0].surfaceFormat.format == VK_FORMAT_B8G8R8A8_UNORM &&
              formats2[1].sType == VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR, "formats2 contents (result %d count %u)", result, count);
        count = 1;
        result = vkGetPhysicalDeviceSurfaceFormats2KHR(gpu, &info, &count, formats2);
        CHECK(result == VK_INCOMPLETE && count == 1, "short formats2 array: result %d count %u", result, count);
    }

    VkRect2D rect = {{0, 0}, {0, 0}};
    count = 1;
    result = vkGetPhysicalDevicePresentRectanglesKHR(gpu, surface, &count, &rect);
    CHECK(result == VK_SUCCESS && count == 1 && rect.extent.width == caps.currentExtent.width, "present rectangles");
}

typedef struct App {
    VkDevice device;
    VkQueue queue;
    VkCommandPool pool;
} App;

static VkResult createSwapchain(App* app, VkSurfaceKHR surface, VkExtent2D extent, VkSwapchainKHR old, VkSwapchainKHR* out) {
    FN(vkCreateSwapchainKHR);
    VkSwapchainCreateInfoKHR info = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface;
    info.minImageCount = 2;
    info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = VK_TRUE;
    info.oldSwapchain = old;
    return vkCreateSwapchainKHR(app->device, &info, NULL, out);
}

/* Clears one swapchain image to a colour and presents it. Returns the worst of the acquire/present results. */
static VkResult drawFrame(App* app, VkSwapchainKHR swapchain, float red, float green, float blue) {
    FN(vkGetSwapchainImagesKHR); FN(vkCreateFence); FN(vkWaitForFences); FN(vkDestroyFence);
    FN(vkAcquireNextImageKHR); FN(vkAllocateCommandBuffers); FN(vkBeginCommandBuffer); FN(vkCmdPipelineBarrier);
    FN(vkCmdClearColorImage); FN(vkEndCommandBuffer); FN(vkQueueSubmit); FN(vkQueueWaitIdle); FN(vkQueuePresentKHR);
    FN(vkFreeCommandBuffers);

    VkImage images[8];
    uint32_t imageCount = 8, index = 0;
    MUST(vkGetSwapchainImagesKHR(app->device, swapchain, &imageCount, images) == VK_SUCCESS, "swapchain images");

    VkFenceCreateInfo fenceInfo = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    MUST(vkCreateFence(app->device, &fenceInfo, NULL, &fence) == VK_SUCCESS, "fence");
    VkResult acquired = vkAcquireNextImageKHR(app->device, swapchain, 2000000000ull, VK_NULL_HANDLE, fence, &index);
    MUST(acquired == VK_SUCCESS || acquired == VK_SUBOPTIMAL_KHR, "acquire: %d", acquired);
    MUST(index < imageCount, "acquire returned image %u", index);
    MUST(vkWaitForFences(app->device, 1, &fence, VK_TRUE, 2000000000ull) == VK_SUCCESS, "acquire fence");
    vkDestroyFence(app->device, fence, NULL);

    VkCommandBufferAllocateInfo allocate = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, app->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer cmd;
    MUST(vkAllocateCommandBuffers(app->device, &allocate, &cmd) == VK_SUCCESS, "command buffer");
    VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(cmd, &begin);

    VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = images[index];
    barrier.subresourceRange = range;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
    VkClearColorValue color = {{red, green, blue, 1.0f}};
    vkCmdClearColorImage(cmd, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
    vkEndCommandBuffer(cmd);

    VkSubmitInfo submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    MUST(vkQueueSubmit(app->queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS, "submit");
    vkQueueWaitIdle(app->queue);

    VkPresentInfoKHR present = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain;
    present.pImageIndices = &index;
    VkResult presented = vkQueuePresentKHR(app->queue, &present);
    vkQueueWaitIdle(app->queue);
    vkFreeCommandBuffers(app->device, app->pool, 1, &cmd);
    return presented != VK_SUCCESS ? presented : acquired;
}

static void expectPixel(Display* display, Window window, int x, int y, unsigned long rgb, const char* label) {
    unsigned long got = 0;
    for (int i = 0; i < 100; i++) {   /* the server presents asynchronously, over its own X connection */
        XImage* image = XGetImage(display, window, x, y, 1, 1, AllPlanes, ZPixmap);
        if (image) {
            got = XGetPixel(image, 0, 0) & 0xFFFFFF;
            XDestroyImage(image);
        }
        if (got == rgb) return;
        usleep(20000);
    }
    CHECK(0, "%s: pixel is %06lx, expected %06lx", label, got, rgb);
}

static Window createWindow(Display* display, int depth) {
    XVisualInfo visual;
    MUST(XMatchVisualInfo(display, DefaultScreen(display), depth, TrueColor, &visual), "no depth %d visual", depth);
    XSetWindowAttributes attributes = {0};
    attributes.colormap = XCreateColormap(display, DefaultRootWindow(display), visual.visual, AllocNone);
    Window window = XCreateWindow(display, DefaultRootWindow(display), 0, 0, 200, 150, 0, depth, InputOutput,
                                  visual.visual, CWColormap | CWBorderPixel | CWBackPixel, &attributes);
    XMapWindow(display, window);
    XSync(display, False);
    return window;
}

static void testSwapchain(App* app, VkPhysicalDevice gpu, Display* display, Window window, VkSurfaceKHR surface) {
    FN(vkDestroySwapchainKHR);
    FN(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    VkSwapchainKHR swapchain = VK_NULL_HANDLE, next = VK_NULL_HANDLE;
    VkExtent2D extent = {200, 150};

    MUST(createSwapchain(app, surface, extent, VK_NULL_HANDLE, &swapchain) == VK_SUCCESS, "create swapchain");
    CHECK(drawFrame(app, swapchain, 1, 0, 0) == VK_SUCCESS, "first frame");
    expectPixel(display, window, 100, 75, 0xFF0000, "red frame");
    CHECK(drawFrame(app, swapchain, 0, 0, 1) == VK_SUCCESS, "second frame");
    expectPixel(display, window, 100, 75, 0x0000FF, "blue frame");

    /* resize: the app must be told the swapchain no longer matches */
    XResizeWindow(display, window, 320, 240);
    XSync(display, False);
    VkResult result = VK_SUCCESS;
    for (int i = 0; i < 10 && result == VK_SUCCESS; i++) {
        usleep(60000);
        result = drawFrame(app, swapchain, 0, 1, 0);
    }
    CHECK(result == VK_SUBOPTIMAL_KHR, "after a resize: result %d, expected VK_SUBOPTIMAL_KHR", result);

    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps);
    CHECK(caps.currentExtent.width == 320 && caps.currentExtent.height == 240, "extent after resize");

    /* the window can change between the capabilities query and swapchain creation: that must not lose the surface */
    result = createSwapchain(app, surface, extent, swapchain, &next);
    CHECK(result == VK_SUCCESS, "swapchain with a stale extent: result %d", result);
    vkDestroySwapchainKHR(app->device, swapchain, NULL);
    if (result == VK_SUCCESS) {
        result = drawFrame(app, next, 0, 1, 0);
        CHECK(result == VK_SUBOPTIMAL_KHR, "stale extent frame: result %d, expected VK_SUBOPTIMAL_KHR", result);
        vkDestroySwapchainKHR(app->device, next, NULL);
    }

    MUST(createSwapchain(app, surface, caps.currentExtent, VK_NULL_HANDLE, &swapchain) == VK_SUCCESS, "recreate swapchain");
    CHECK(drawFrame(app, swapchain, 1, 1, 0) == VK_SUCCESS, "frame after recreation");
    expectPixel(display, window, 300, 220, 0xFFFF00, "frame after recreation");
    vkDestroySwapchainKHR(app->device, swapchain, NULL);
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    MUST(argc == 2, "usage: %s <libvulkan_vortek.so>", argv[0]);
    void* lib = dlopen(argv[1], RTLD_NOW);
    MUST(lib, "%s", dlerror());
    gpa = (GetProc)dlsym(lib, "vk_icdGetInstanceProcAddr");
    MUST(gpa, "no vk_icdGetInstanceProcAddr");

    Display* display = XOpenDisplay(NULL);
    MUST(display, "cannot open the X display");

    testInstanceExtensions();

    FN(vkCreateInstance); FN(vkEnumeratePhysicalDevices); FN(vkCreateDevice); FN(vkGetDeviceQueue);
    FN(vkCreateCommandPool); FN(vkDestroyCommandPool); FN(vkDestroyDevice); FN(vkDestroyInstance);
    FN(vkCreateXlibSurfaceKHR); FN(vkCreateXcbSurfaceKHR); FN(vkDestroySurfaceKHR);

    const char* instanceExtensions[] = {"VK_KHR_surface", "VK_KHR_xlib_surface", "VK_KHR_xcb_surface", "VK_KHR_get_surface_capabilities2"};
    VkApplicationInfo appInfo = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    appInfo.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instanceInfo = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &appInfo;
    instanceInfo.enabledExtensionCount = 4;
    instanceInfo.ppEnabledExtensionNames = instanceExtensions;
    VkInstance instance;
    MUST(vkCreateInstance(&instanceInfo, NULL, &instance) == VK_SUCCESS, "vkCreateInstance");

    VkPhysicalDevice gpu;
    uint32_t gpuCount = 1;
    VkResult result = vkEnumeratePhysicalDevices(instance, &gpuCount, &gpu);
    MUST((result == VK_SUCCESS || result == VK_INCOMPLETE) && gpuCount == 1, "no physical device");

    testDeviceExtensions(gpu);

    float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &priority};
    const char* deviceExtensions[] = {"VK_KHR_swapchain"};
    VkDeviceCreateInfo deviceInfo = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = 1;
    deviceInfo.ppEnabledExtensionNames = deviceExtensions;
    App app = {0};
    MUST(vkCreateDevice(gpu, &deviceInfo, NULL, &app.device) == VK_SUCCESS, "vkCreateDevice");
    vkGetDeviceQueue(app.device, 0, 0, &app.queue);
    VkCommandPoolCreateInfo poolInfo = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    MUST(vkCreateCommandPool(app.device, &poolInfo, NULL, &app.pool) == VK_SUCCESS, "command pool");

    for (int xcb = 0; xcb < 2; xcb++) {
        printf("-- %s surface\n", xcb ? "XCB" : "Xlib");
        Window window = createWindow(display, 24);
        VkSurfaceKHR surface;
        if (xcb) {
            VkXcbSurfaceCreateInfoKHR info = {VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR, NULL, 0,
                                              XGetXCBConnection(display), (xcb_window_t)window};
            MUST(vkCreateXcbSurfaceKHR(instance, &info, NULL, &surface) == VK_SUCCESS, "xcb surface");
        }
        else {
            VkXlibSurfaceCreateInfoKHR info = {VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR, NULL, 0, display, window};
            MUST(vkCreateXlibSurfaceKHR(instance, &info, NULL, &surface) == VK_SUCCESS, "xlib surface");
        }
        testSurfaceQueries(gpu, surface, 24);
        testSwapchain(&app, gpu, display, window, surface);

        XDestroyWindow(display, window);
        XSync(display, False);
        FN(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
        VkSurfaceCapabilitiesKHR caps;
        result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps);
        CHECK(result == VK_ERROR_SURFACE_LOST_KHR, "destroyed window: capabilities result %d", result);
        VkSwapchainKHR swapchain = (VkSwapchainKHR)1;
        result = createSwapchain(&app, surface, (VkExtent2D){200, 150}, VK_NULL_HANDLE, &swapchain);
        CHECK(result == VK_ERROR_SURFACE_LOST_KHR && swapchain == VK_NULL_HANDLE, "destroyed window: swapchain result %d", result);
        vkDestroySurfaceKHR(instance, surface, NULL);
    }

    XVisualInfo argb;
    if (XMatchVisualInfo(display, DefaultScreen(display), 32, TrueColor, &argb)) {
        printf("-- 32-bit window\n");
        Window window = createWindow(display, 32);
        VkXlibSurfaceCreateInfoKHR info = {VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR, NULL, 0, display, window};
        VkSurfaceKHR surface;
        MUST(vkCreateXlibSurfaceKHR(instance, &info, NULL, &surface) == VK_SUCCESS, "xlib surface");
        testSurfaceQueries(gpu, surface, 32);
        vkDestroySurfaceKHR(instance, surface, NULL);
    }
    else printf("-- 32-bit window: skipped, the display has no 32-bit visual\n");

    vkDestroyCommandPool(app.device, app.pool, NULL);
    vkDestroyDevice(app.device, NULL);
    vkDestroyInstance(instance, NULL);
    XCloseDisplay(display);

    if (failures) printf("%d X11 check(s) failed\n", failures);
    else printf("x11 wsi OK\n");
    return failures ? 1 : 0;
}
