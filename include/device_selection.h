#ifndef VORTEK_DEVICE_SELECTION_H
#define VORTEK_DEVICE_SELECTION_H

#include <stdbool.h>
#include <stdint.h>
#include "vulkan/vulkan.h"

/*
 * Which Vulkan devices the app gets to see, and in which order.
 *
 * The driver can report several devices; besides the system GPU there may be a software renderer (llvmpipe, lavapipe,
 * SwiftShader, ...). Apps usually take the first device they like, so Vortek puts the real GPU first and by default
 * does not show software renderers at all. This is pure policy (no Vulkan calls) so it can be unit-tested.
 */

typedef struct DeviceSelectionOptions {
    /* NULL or "" = automatic. A number picks that device (index in the driver's own order); any other text picks the
     * first device whose name contains it (case-insensitive), software renderers included: it is an explicit choice. */
    const char* selector;
    /* Keep software renderers in the list (ranked last) instead of hiding them. */
    bool allowSoftware;
} DeviceSelectionOptions;

typedef struct DeviceCandidate {
    VkPhysicalDeviceType type;
    const char* name;
} DeviceCandidate;

typedef enum DeviceSelectionStatus {
    DEVICE_SELECTION_OK = 0,
    DEVICE_SELECTION_SELECTOR_NOT_FOUND,   /* the selector matched nothing: automatic ranking was used instead */
    DEVICE_SELECTION_ONLY_SOFTWARE,        /* there is no real GPU: the software renderers were kept so the app has a device */
} DeviceSelectionStatus;

extern bool DeviceSelection_isSoftware(VkPhysicalDeviceType type, const char* name);

/*
 * Orders the candidates. Writes the indices of the devices to show, best first, to outOrder (room for `count` entries) and
 * returns how many there are. Hidden devices are not listed. `outStatus` may be NULL.
 */
extern uint32_t DeviceSelection_rank(const DeviceCandidate* candidates, uint32_t count, const DeviceSelectionOptions* options,
                                     uint32_t* outOrder, DeviceSelectionStatus* outStatus);

#endif
