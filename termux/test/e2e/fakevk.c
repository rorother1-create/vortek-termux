/*
 * Fake "libvulkan" for the GPU-free end-to-end test: enough of a Vulkan driver for vortek-server to create an instance
 * and enumerate physical devices.
 *
 * FAKEVK_DEVICES="name:type;name:type;..." chooses the devices it reports (type: gpu | cpu | discrete | other).
 * Default: a software renderer first, the real GPU second, another software renderer third - the case that used to
 * make apps pick llvmpipe.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vulkan/vulkan.h"

#define MAX_FAKE_DEVICES 8

typedef struct { char name[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE]; VkPhysicalDeviceType type; uint32_t vendorId; } FakeDevice;

static FakeDevice devices[MAX_FAKE_DEVICES];
static int deviceCount = -1;
static char fakeInstance[16];
static char deviceHandles[MAX_FAKE_DEVICES];   /* their addresses are the VkPhysicalDevice handles */

static void loadDevices(void) {
    if (deviceCount >= 0) return;
    deviceCount = 0;

    const char* spec = getenv("FAKEVK_DEVICES");
    if (!spec || !*spec) spec = "llvmpipe (LLVM 15.0.7, 256 bits):cpu;Adreno (TM) 740:gpu;lavapipe:cpu";

    char* copy = strdup(spec);
    char* save = NULL;
    for (char* item = strtok_r(copy, ";", &save); item && deviceCount < MAX_FAKE_DEVICES; item = strtok_r(NULL, ";", &save)) {
        char* colon = strrchr(item, ':');
        const char* type = colon ? colon + 1 : "gpu";
        if (colon) *colon = 0;

        FakeDevice* d = &devices[deviceCount++];
        snprintf(d->name, sizeof(d->name), "%s", item);
        d->type = !strcmp(type, "cpu") ? VK_PHYSICAL_DEVICE_TYPE_CPU : !strcmp(type, "discrete") ? VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU :
                  !strcmp(type, "other") ? VK_PHYSICAL_DEVICE_TYPE_OTHER : VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
        d->vendorId = d->type == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0x10005 : 0x5143;
    }
    free(copy);
}

static const FakeDevice* deviceOf(VkPhysicalDevice handle) {
    loadDevices();
    for (int i = 0; i < deviceCount; i++) if ((void*)handle == (void*)&deviceHandles[i]) return &devices[i];
    return NULL;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* a, VkInstance* instance) {
    *instance = (VkInstance)fakeInstance;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks* a) {}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(VkInstance instance, uint32_t* count, VkPhysicalDevice* out) {
    loadDevices();
    if (!out) { *count = deviceCount; return VK_SUCCESS; }
    uint32_t n = *count < (uint32_t)deviceCount ? *count : (uint32_t)deviceCount;
    for (uint32_t i = 0; i < n; i++) out[i] = (VkPhysicalDevice)&deviceHandles[i];
    *count = n;
    return n < (uint32_t)deviceCount ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice handle, VkPhysicalDeviceProperties* p) {
    memset(p, 0, sizeof(*p));
    const FakeDevice* d = deviceOf(handle);
    if (!d) return;
    p->apiVersion = VK_MAKE_API_VERSION(0, 1, 3, 0);
    p->driverVersion = VK_MAKE_API_VERSION(0, 512, 615, 0);
    p->vendorID = d->vendorId;
    p->deviceType = d->type;
    snprintf(p->deviceName, sizeof(p->deviceName), "%s", d->name);
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice handle, VkPhysicalDeviceProperties2* p2) {
    vkGetPhysicalDeviceProperties(handle, &p2->properties);
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice handle, VkPhysicalDeviceMemoryProperties* m) {
    memset(m, 0, sizeof(*m));
    m->memoryTypeCount = 1; m->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    m->memoryHeapCount = 1; m->memoryHeaps[0].size = 1ull << 30; m->memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceExternalBufferProperties(VkPhysicalDevice handle, const VkPhysicalDeviceExternalBufferInfo* info, VkExternalBufferProperties* p) {
    memset(&p->externalMemoryProperties, 0, sizeof(p->externalMemoryProperties));
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t* v) { *v = VK_MAKE_API_VERSION(0, 1, 3, 0); return VK_SUCCESS; }

typedef struct { char extensionName[256]; uint32_t specVersion; } FakeExtension;

/* One extension the server must hide (Android surface) and one it must pass through. */
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char* layer, uint32_t* count, VkExtensionProperties* props) {
    static const char* names[] = {"VK_KHR_android_surface", "VK_EXT_debug_utils"};
    const uint32_t total = 2;
    if (!props) { *count = total; return VK_SUCCESS; }
    uint32_t n = *count < total ? *count : total;
    for (uint32_t i = 0; i < n; i++) {
        memset(&props[i], 0, sizeof(props[i]));
        strcpy(props[i].extensionName, names[i]);
        props[i].specVersion = 1;
    }
    *count = n;
    return n < total ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    static const struct { const char* name; PFN_vkVoidFunction fn; } table[] = {
        {"vkDestroyInstance", (PFN_vkVoidFunction)vkDestroyInstance},
        {"vkEnumeratePhysicalDevices", (PFN_vkVoidFunction)vkEnumeratePhysicalDevices},
        {"vkGetPhysicalDeviceProperties", (PFN_vkVoidFunction)vkGetPhysicalDeviceProperties},
        {"vkGetPhysicalDeviceProperties2", (PFN_vkVoidFunction)vkGetPhysicalDeviceProperties2},
        {"vkGetPhysicalDeviceMemoryProperties", (PFN_vkVoidFunction)vkGetPhysicalDeviceMemoryProperties},
        {"vkGetPhysicalDeviceExternalBufferProperties", (PFN_vkVoidFunction)vkGetPhysicalDeviceExternalBufferProperties},
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) if (!strcmp(name, table[i].name)) return table[i].fn;
    return NULL;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char* n) { return NULL; }
