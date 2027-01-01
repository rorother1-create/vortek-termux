#ifndef VORTEK_XWINDOW_SWAPCHAIN_H
#define VORTEK_XWINDOW_SWAPCHAIN_H

#include "vortek.h"
#include "ahb_present.h"

typedef struct XWindowSwapchain_Image {
    VkImage image;
    VkDeviceMemory memory;
    VkFence fence;
    bool acquired;
} XWindowSwapchain_Image;

/*
 * Termux:X11 swapchain. By default the app renders into device-local offscreen
 * images; on present the image is copied by the GPU into a host-visible staging
 * buffer and uploaded to the app's X11 window with XPutImage. With DRI3 the
 * images are shown by the X server directly (ahb_present.h).
 */
typedef struct XWindowSwapchain {
    VkDevice device;
    int windowId;
    VkPresentModeKHR presentMode;
    XWindowSwapchain_Image* images;
    int imageCount;
    short imageSize[2];
    VkQueue queue;
    WindowSystem* windowSystem;
    VkBuffer stagingBuffer;
    VkDeviceMemory stagingMemory;
    void* stagingPixels;
    bool stagingCoherent;
    X11Target* target;
    AhbPresenter* ahbPresenter;   /* zero-copy path; NULL = XPutImage */
    VkCommandPool commandPool;
    VkCommandBuffer* commandBuffers;
    uint64_t lastIdleTime;
    uint64_t lastSizeCheckTime;
} XWindowSwapchain;

extern void getWindowSize(WindowSystem* windowSystem, int windowId, short* outSize);
extern int getMinImageCountForPresentMode(VkPresentModeKHR presentMode);
extern int indexOfPresentMode(VkPresentModeKHR presentMode);
extern VkSurfaceFormatKHR* getSurfaceFormats(uint32_t* formatCount);

extern XWindowSwapchain* XWindowSwapchain_create(VkDevice device, uint32_t graphicsQueueIndex, VkSwapchainCreateInfoKHR* swapchainInfo, WindowSystem* windowSystem, int windowId, bool useDri3, int maxFramerate);
extern void XWindowSwapchain_destroy(VkDevice device, XWindowSwapchain* swapchain);
extern void XWindowSwapchain_acquireNextImage(XWindowSwapchain* swapchain, VkContext* context, uint64_t timeout, VkSemaphore signalSemaphore, VkFence fence, ringid_t ringId);
extern void XWindowSwapchain_presentImage(XWindowSwapchain* swapchain, VkContext* context, uint32_t imageIndex, const VkSemaphore* waitSemaphores, uint32_t waitSemaphoreCount);

extern const VkPresentModeKHR supportedPresentModes[4];

#endif
