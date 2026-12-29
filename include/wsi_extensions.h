#ifndef VORTEK_WSI_EXTENSIONS_H
#define VORTEK_WSI_EXTENSIONS_H

#include "vulkan/vulkan.h"

/*
 * Window-system extensions belong to the ICD, not to the Android driver: the driver only knows Android surfaces, and
 * the client has no entry points for what it would add on top of them. So the server drops all of the driver's window
 * system extensions and lists the ones Vortek implements itself.
 */

typedef struct WsiExtension {
    const char* name;
    uint32_t specVersion;
} WsiExtension;

#define WSI_INSTANCE_EXTENSION_COUNT 4
#define WSI_DEVICE_EXTENSION_COUNT 1

extern const WsiExtension wsiInstanceExtensions[WSI_INSTANCE_EXTENSION_COUNT];
extern const WsiExtension wsiDeviceExtensions[WSI_DEVICE_EXTENSION_COUNT];

/*
 * Writes into `out` (room for driverCount + wsiCount entries) the driver's extensions without its window-system ones,
 * followed by `wsi`. Returns the number written. `out` must not overlap `driver`.
 */
extern uint32_t Wsi_filterExtensions(const VkExtensionProperties* driver, uint32_t driverCount,
                                     const WsiExtension* wsi, uint32_t wsiCount, VkExtensionProperties* out);

#endif
