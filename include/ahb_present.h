#ifndef VORTEK_AHB_PRESENT_H
#define VORTEK_AHB_PRESENT_H

#include "vortek.h"

/*
 * Zero-copy presentation, the way Mesa's X11 WSI does it in pipetto-crypto's wrapper: the swapchain images themselves
 * are AHardwareBuffers that Termux:X11 holds as DRI3 pixmaps, so presenting a frame copies nothing. A thread per
 * swapchain waits for the GPU and presents, leaving the thread that runs the app's Vulkan commands free.
 */
typedef struct AhbPresenter AhbPresenter;

/* NULL when the X server or the driver cannot do it; the caller then uses XPutImage. */
extern AhbPresenter* AhbPresenter_create(VkDevice device, WindowSystem* windowSystem, unsigned long window,
                                         int maxFramerate, bool async);
/* Creates swapchain image `index` (described by `imageInfo`) in memory that X can show. */
extern bool AhbPresenter_createImage(AhbPresenter* presenter, int index, const VkImageCreateInfo* imageInfo,
                                     VkImage* outImage, VkDeviceMemory* outMemory);
/*
 * Presents image `index` once `fence` signals; *acquired is cleared when the request has been sent. The image may only
 * be reused when AhbPresenter_isIdle() says so.
 */
extern void AhbPresenter_queue(AhbPresenter* presenter, int index, VkFence fence, bool* acquired);
extern bool AhbPresenter_isIdle(AhbPresenter* presenter, int index);
/*
 * For a client that went away without destroying its swapchains: stops their present threads and X objects while the
 * connection in `windowSystem` is still open.
 */
extern void AhbPresenter_shutdownAll(WindowSystem* windowSystem);
/* Stops the thread and drops the X pixmaps. The images and memory belong to the caller. */
extern void AhbPresenter_destroy(AhbPresenter* presenter);

#endif
