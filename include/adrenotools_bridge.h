#ifndef VORTEK_ADRENOTOOLS_BRIDGE_H
#define VORTEK_ADRENOTOOLS_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

/*
 * The parts of libadrenotools (third_party/libadrenotools) that Vortek uses, behind a table of function pointers: the
 * library is arm64/Android only, the logic around it is not, and it can be tested with fakes.
 */

#define VORTEK_ADRENOTOOLS_DRIVER_CUSTOM (1 << 0)    /* ADRENOTOOLS_DRIVER_CUSTOM */

enum {   /* enum adrenotools_bcn_type */
    VORTEK_BCN_INCOMPATIBLE = 0,
    VORTEK_BCN_BLOB = 1,
    VORTEK_BCN_PATCH = 2,
};

typedef struct AdrenotoolsApi {
    void* (*openLibvulkan)(int dlopenMode, int featureFlags, const char* tmpLibDir, const char* hookLibDir,
                           const char* customDriverDir, const char* customDriverName, const char* fileRedirectDir, void** userMappingHandle);
    int (*getBcnType)(uint32_t major, uint32_t minor, uint32_t vendorId);
    bool (*patchBcn)(void* vkGetPhysicalDeviceFormatPropertiesFn);
} AdrenotoolsApi;

/* NULL when the build has no libadrenotools (not arm64). */
extern const AdrenotoolsApi* AdrenotoolsApi_get(void);

#endif
