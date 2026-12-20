/*
 * Fake "libvulkan" for the GPU-free end-to-end test. Exports just enough for vortek-server to start
 * and answer vkEnumerateInstanceVersion / vkEnumerateInstanceExtensionProperties.
 */
#include <stdint.h>
#include <string.h>

typedef struct { char extensionName[256]; uint32_t specVersion; } FakeExtension;

int vkCreateInstance(void* a, void* b, void* c) { return -3; }
void* vkGetInstanceProcAddr(void* i, const char* n) { return 0; }
void* vkGetDeviceProcAddr(void* d, const char* n) { return 0; }
int vkEnumerateInstanceVersion(uint32_t* v) { *v = (1u << 22) | (3u << 12); return 0; }

/* One extension the server must hide (Android surface) and one it must pass through. */
int vkEnumerateInstanceExtensionProperties(const char* layer, uint32_t* count, FakeExtension* props) {
    static const char* names[] = {"VK_KHR_android_surface", "VK_EXT_debug_utils"};
    const uint32_t total = 2;
    if (!props) { *count = total; return 0; }
    uint32_t n = *count < total ? *count : total;
    for (uint32_t i = 0; i < n; i++) {
        memset(&props[i], 0, sizeof(FakeExtension));
        strcpy(props[i].extensionName, names[i]);
        props[i].specVersion = 1;
    }
    *count = n;
    return n < total ? 5 : 0;   /* VK_INCOMPLETE */
}
