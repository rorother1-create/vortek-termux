#ifndef VORTEK_AHB_PRESENT_H
#define VORTEK_AHB_PRESENT_H

#include "vortek.h"

/*
 * Vulkan side of zero-copy presentation: GPU-copies a swapchain image into an AHardwareBuffer that Termux:X11 shows
 * directly (see server_platform.h), so no frame is read back by the CPU or sent through the X socket.
 */
typedef struct AhbPresenter AhbPresenter;

/* NULL when the X server or the driver cannot do it; the caller then uses XPutImage. */
extern AhbPresenter* AhbPresenter_create(VkDevice device, WindowSystem* windowSystem, unsigned long window,
                                         VkCommandPool commandPool, uint32_t queueFamilyIndex, int width, int height);
/* Records the copy of `source` (in TRANSFER_SRC layout) into a free buffer. NULL if none became free. */
extern VkCommandBuffer AhbPresenter_record(AhbPresenter* presenter, VkImage source);
/* Shows the buffer of the last record, once its command buffer has finished on the GPU. */
extern bool AhbPresenter_present(AhbPresenter* presenter);
extern void AhbPresenter_destroy(AhbPresenter* presenter);

#endif
