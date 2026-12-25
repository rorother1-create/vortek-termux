#include <stddef.h>

#include "adrenotools_bridge.h"

#ifdef VORTEK_HAVE_ADRENOTOOLS
#include <adrenotools/bcenabler.h>
#include <adrenotools/driver.h>

_Static_assert((int)ADRENOTOOLS_DRIVER_CUSTOM == VORTEK_ADRENOTOOLS_DRIVER_CUSTOM, "driver flag changed");
_Static_assert((int)ADRENOTOOLS_BCN_INCOMPATIBLE == VORTEK_BCN_INCOMPATIBLE && (int)ADRENOTOOLS_BCN_BLOB == VORTEK_BCN_BLOB &&
               (int)ADRENOTOOLS_BCN_PATCH == VORTEK_BCN_PATCH, "BCn enum changed");

static int getBcnType(uint32_t major, uint32_t minor, uint32_t vendorId) {
    return (int)adrenotools_get_bcn_type(major, minor, vendorId);
}

const AdrenotoolsApi* AdrenotoolsApi_get(void) {
    static const AdrenotoolsApi api = {
        .openLibvulkan = adrenotools_open_libvulkan,
        .getBcnType = getBcnType,
        .patchBcn = adrenotools_patch_bcn,
    };
    return &api;
}
#else
const AdrenotoolsApi* AdrenotoolsApi_get(void) { return NULL; }
#endif
