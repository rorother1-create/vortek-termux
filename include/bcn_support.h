#ifndef VORTEK_BCN_SUPPORT_H
#define VORTEK_BCN_SUPPORT_H

#include "adrenotools_bridge.h"

/*
 * BC1-7 ("BCn") textures on Adreno. Most desktop games need them; many Adreno blob drivers hide the support. adrenotools'
 * BCeNabler patches the loaded driver so it reports them natively. When that is not possible Vortek still emulates BCn by
 * decoding on the CPU (texture_decoder.c), which happens by itself whenever the driver does not report textureCompressionBC.
 */

typedef enum BcnMode { BCN_MODE_AUTO = 0, BCN_MODE_OFF } BcnMode;

typedef enum BcnResult {
    BCN_NATIVE = 0,              /* the driver already supports BCn */
    BCN_PATCHED,                 /* patched: now native */
    BCN_NOT_SUPPORTED_DRIVER,    /* BCeNabler does not handle this driver (not a Qualcomm blob): CPU emulation if needed */
    BCN_PATCH_FAILED,            /* the patch failed; the driver may be in an undefined state */
    BCN_DISABLED,                /* --bcn off */
    BCN_UNAVAILABLE,             /* no libadrenotools in this build */
} BcnResult;

/* `driverVersion` is the raw VkPhysicalDeviceProperties::driverVersion; `getFormatPropertiesFn` is the pointer returned by
 * vkGetInstanceProcAddr for vkGetPhysicalDeviceFormatProperties. Patches at most what the caller asks: call it ONCE per
 * process (patching an already patched driver is not safe). */
extern BcnResult Bcn_apply(BcnMode mode, const AdrenotoolsApi* adrenotools, uint32_t vendorId, uint32_t driverVersion, void* getFormatPropertiesFn);

extern const char* Bcn_describe(BcnResult result);

#endif
