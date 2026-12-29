/* Which extensions apps are shown: the driver's window-system ones are replaced by the ones Vortek implements. */
#include <stdio.h>
#include <string.h>

#include "wsi_extensions.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

static int occurrences(const VkExtensionProperties* list, uint32_t count, const char* name, uint32_t* specVersion) {
    int found = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(list[i].extensionName, name)) continue;
        found++;
        if (specVersion) *specVersion = list[i].specVersion;
    }
    return found;
}

int main(void) {
    /* what Android's loader reports, plus one extension that has nothing to do with windows */
    static const VkExtensionProperties instance[] = {
        {"VK_KHR_surface", 25}, {"VK_KHR_android_surface", 6}, {"VK_EXT_swapchain_colorspace", 4},
        {"VK_KHR_get_surface_capabilities2", 1}, {"VK_EXT_surface_maintenance1", 1}, {"VK_EXT_debug_utils", 2},
    };
    VkExtensionProperties out[16];
    uint32_t count = Wsi_filterExtensions(instance, 6, wsiInstanceExtensions, WSI_INSTANCE_EXTENSION_COUNT, out);
    uint32_t version = 0;

    CHECK(count == 1 + WSI_INSTANCE_EXTENSION_COUNT);
    CHECK(occurrences(out, count, "VK_EXT_debug_utils", &version) == 1 && version == 2);
    CHECK(occurrences(out, count, "VK_KHR_surface", &version) == 1 && version == 25);
    CHECK(occurrences(out, count, "VK_KHR_xlib_surface", &version) == 1 && version == 6);
    CHECK(occurrences(out, count, "VK_KHR_xcb_surface", &version) == 1 && version == 6);
    CHECK(occurrences(out, count, "VK_KHR_get_surface_capabilities2", &version) == 1 && version == 1);
    CHECK(occurrences(out, count, "VK_KHR_android_surface", NULL) == 0);
    CHECK(occurrences(out, count, "VK_EXT_swapchain_colorspace", NULL) == 0);
    CHECK(occurrences(out, count, "VK_EXT_surface_maintenance1", NULL) == 0);

    static const VkExtensionProperties device[] = {
        {"VK_KHR_swapchain", 70}, {"VK_KHR_incremental_present", 2}, {"VK_EXT_hdr_metadata", 2},
        {"VK_KHR_swapchain_mutable_format", 1}, {"VK_KHR_maintenance1", 2},
    };
    count = Wsi_filterExtensions(device, 5, wsiDeviceExtensions, WSI_DEVICE_EXTENSION_COUNT, out);
    CHECK(count == 2);
    CHECK(occurrences(out, count, "VK_KHR_maintenance1", NULL) == 1);
    CHECK(occurrences(out, count, "VK_KHR_swapchain", &version) == 1 && version == 70);

    /* a driver with no extensions at all */
    CHECK(Wsi_filterExtensions(NULL, 0, wsiDeviceExtensions, WSI_DEVICE_EXTENSION_COUNT, out) == 1);

    if (!failures) printf("wsi extensions OK\n");
    return failures ? 1 : 0;
}
