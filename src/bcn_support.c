#include <stddef.h>

#include "bcn_support.h"

BcnResult Bcn_apply(BcnMode mode, const AdrenotoolsApi* adrenotools, uint32_t vendorId, uint32_t driverVersion, void* getFormatPropertiesFn) {
    if (mode == BCN_MODE_OFF) return BCN_DISABLED;
    if (!adrenotools || !adrenotools->getBcnType || !adrenotools->patchBcn) return BCN_UNAVAILABLE;

    // Deliberately not VK_API_VERSION_MAJOR: Qualcomm's blob uses major version 512, which the 7-bit macro would cut to 0.
    uint32_t major = driverVersion >> 22;
    uint32_t minor = (driverVersion >> 12) & 0x3FF;

    switch (adrenotools->getBcnType(major, minor, vendorId)) {
        case VORTEK_BCN_BLOB:
            return BCN_NATIVE;
        case VORTEK_BCN_PATCH:
            if (!getFormatPropertiesFn) return BCN_PATCH_FAILED;
            return adrenotools->patchBcn(getFormatPropertiesFn) ? BCN_PATCHED : BCN_PATCH_FAILED;
        default:
            return BCN_NOT_SUPPORTED_DRIVER;
    }
}

const char* Bcn_describe(BcnResult result) {
    switch (result) {
        case BCN_NATIVE: return "native (the driver supports BCn textures)";
        case BCN_PATCHED: return "enabled by patching the Adreno driver (BCeNabler)";
        case BCN_NOT_SUPPORTED_DRIVER: return "BCeNabler does not apply to this driver (decoded on the CPU if the driver lacks BCn)";
        case BCN_PATCH_FAILED: return "BCeNabler patch FAILED, the driver may be unstable (try --bcn off)";
        case BCN_DISABLED: return "BCeNabler off (decoded on the CPU if the driver lacks BCn)";
        case BCN_UNAVAILABLE: return "BCeNabler not built in (decoded on the CPU if the driver lacks BCn)";
    }
    return "unknown";
}
