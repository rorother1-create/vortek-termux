#include <stdbool.h>
#include <string.h>

#include "wsi_extensions.h"

/* X11 only (Xlib and XCB windows). get_surface_capabilities2 is built by the client on top of the 1.0 queries. */
const WsiExtension wsiInstanceExtensions[WSI_INSTANCE_EXTENSION_COUNT] = {
    {"VK_KHR_surface", 25},
    {"VK_KHR_xlib_surface", 6},
    {"VK_KHR_xcb_surface", 6},
    {"VK_KHR_get_surface_capabilities2", 1},
};

const WsiExtension wsiDeviceExtensions[WSI_DEVICE_EXTENSION_COUNT] = {
    {"VK_KHR_swapchain", 70},
};

/* Everything here would need client entry points or presentation behaviour that Vortek does not have. */
static const char* const hiddenExtensions[] = {
    /* instance */
    "VK_KHR_android_surface", "VK_KHR_wayland_surface", "VK_KHR_win32_surface", "VK_KHR_display",
    "VK_KHR_get_display_properties2", "VK_KHR_surface_protected_capabilities", "VK_KHR_surface_maintenance1",
    "VK_EXT_surface_maintenance1", "VK_EXT_swapchain_colorspace", "VK_EXT_headless_surface",
    "VK_GOOGLE_surfaceless_query", "VK_EXT_direct_mode_display", "VK_EXT_display_surface_counter",
    "VK_EXT_acquire_xlib_display", "VK_EXT_acquire_drm_display",
    /* device */
    "VK_KHR_display_swapchain", "VK_KHR_swapchain_mutable_format", "VK_KHR_incremental_present",
    "VK_KHR_shared_presentable_image", "VK_KHR_present_id", "VK_KHR_present_id2", "VK_KHR_present_wait",
    "VK_KHR_present_wait2", "VK_KHR_present_mode_fifo_latest_ready", "VK_EXT_present_mode_fifo_latest_ready",
    "VK_EXT_present_timing", "VK_KHR_swapchain_maintenance1", "VK_EXT_swapchain_maintenance1",
    "VK_EXT_hdr_metadata", "VK_EXT_display_control", "VK_GOOGLE_display_timing", "VK_AMD_display_native_hdr",
    "VK_ANDROID_native_buffer", "VK_NV_present_barrier",
};

static bool isReplaced(const char* name, const WsiExtension* wsi, uint32_t wsiCount) {
    for (size_t i = 0; i < sizeof(hiddenExtensions) / sizeof(hiddenExtensions[0]); i++) {
        if (strcmp(name, hiddenExtensions[i]) == 0) return true;
    }
    for (uint32_t i = 0; i < wsiCount; i++) {
        if (strcmp(name, wsi[i].name) == 0) return true;   /* listed below, with Vortek's revision */
    }
    return false;
}

uint32_t Wsi_filterExtensions(const VkExtensionProperties* driver, uint32_t driverCount,
                              const WsiExtension* wsi, uint32_t wsiCount, VkExtensionProperties* out) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < driverCount; i++) {
        if (!isReplaced(driver[i].extensionName, wsi, wsiCount)) out[count++] = driver[i];
    }
    for (uint32_t i = 0; i < wsiCount; i++, count++) {
        memset(&out[count], 0, sizeof(VkExtensionProperties));
        strcpy(out[count].extensionName, wsi[i].name);
        out[count].specVersion = wsi[i].specVersion;
    }
    return count;
}
