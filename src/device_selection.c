#include <ctype.h>
#include <string.h>

#include "device_selection.h"

static bool containsIgnoreCase(const char* haystack, const char* needle) {
    if (!haystack || !needle || !*needle) return false;
    size_t needleLength = strlen(needle);
    for (; *haystack; haystack++) {
        size_t i = 0;
        while (i < needleLength && haystack[i] && tolower((unsigned char)haystack[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == needleLength) return true;
    }
    return false;
}

bool DeviceSelection_isSoftware(VkPhysicalDeviceType type, const char* name) {
    if (type == VK_PHYSICAL_DEVICE_TYPE_CPU) return true;

    // Some software drivers report themselves as OTHER or even INTEGRATED_GPU, so the name counts too.
    static const char* softwareNames[] = {"llvmpipe", "lavapipe", "softpipe", "swrast", "swiftshader", "software"};
    for (size_t i = 0; i < sizeof(softwareNames) / sizeof(softwareNames[0]); i++) {
        if (containsIgnoreCase(name, softwareNames[i])) return true;
    }
    return false;
}

// Lower is better. Real GPUs first; a discrete GPU before an integrated one, then virtual/other, software last.
static int deviceRank(const DeviceCandidate* candidate) {
    if (DeviceSelection_isSoftware(candidate->type, candidate->name)) return 4;
    switch (candidate->type) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 0;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 1;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 2;
        default: return 3;
    }
}

static bool isNumber(const char* text) {
    if (!text || !*text) return false;
    for (; *text; text++) if (!isdigit((unsigned char)*text)) return false;
    return true;
}

uint32_t DeviceSelection_rank(const DeviceCandidate* candidates, uint32_t count, const DeviceSelectionOptions* options,
                              uint32_t* outOrder, DeviceSelectionStatus* outStatus) {
    DeviceSelectionStatus status = DEVICE_SELECTION_OK;
    if (outStatus) *outStatus = status;
    if (count == 0) return 0;

    const char* selector = options ? options->selector : NULL;
    bool allowSoftware = options && options->allowSoftware;

    if (selector && *selector) {
        if (isNumber(selector)) {
            // clamp absurd values instead of overflowing
            unsigned long long index = 0;
            for (const char* p = selector; *p && index < 1000000; p++) index = index * 10 + (unsigned)(*p - '0');
            if (index < count) {
                outOrder[0] = (uint32_t)index;
                return 1;
            }
        }
        else {
            for (uint32_t i = 0; i < count; i++) {
                if (containsIgnoreCase(candidates[i].name, selector)) {
                    outOrder[0] = i;
                    return 1;
                }
            }
        }
        status = DEVICE_SELECTION_SELECTOR_NOT_FOUND;   // fall through to the automatic ranking
    }

    // stable selection sort by rank: devices with equal rank keep the driver's order
    uint32_t order[count];
    for (uint32_t i = 0; i < count; i++) order[i] = i;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t best = i;
        for (uint32_t j = i + 1; j < count; j++) {
            if (deviceRank(&candidates[order[j]]) < deviceRank(&candidates[order[best]])) best = j;
        }
        uint32_t picked = order[best];
        for (uint32_t k = best; k > i; k--) order[k] = order[k - 1];   // shift, not swap: keeps equal ranks stable
        order[i] = picked;
    }

    uint32_t shown = 0;
    for (uint32_t i = 0; i < count; i++) {
        bool software = DeviceSelection_isSoftware(candidates[order[i]].type, candidates[order[i]].name);
        if (!software || allowSoftware) outOrder[shown++] = order[i];
    }

    if (shown == 0) {
        // Nothing but software renderers: show them anyway, an app with no device at all is worse.
        for (uint32_t i = 0; i < count; i++) outOrder[shown++] = order[i];
        status = DEVICE_SELECTION_ONLY_SOFTWARE;
    }

    if (outStatus) *outStatus = status;
    return shown;
}
