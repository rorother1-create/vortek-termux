#include "xwindow_swapchain.h"
#include "vulkan_helper.h"
#include "time_utils.h"

/*
 * Swapchain that presents into an X11 window (Termux:X11).
 *
 * The app renders into device-local offscreen images. On every present the swapchain image is
 * copied by the GPU into a host-visible buffer and the pixels are pushed to the window with
 * XPutImage. Frame pacing follows the present mode (FIFO + frame cap, mailbox, immediate).
 */

#define SIZE_CHECK_INTERVAL_NS 50000000ull   /* poll the window size at most every 50 ms */
#define PRESENT_WAIT_TIMEOUT_NS 1000000000ull

extern DeviceMemoryInfo deviceMemoryInfo;

typedef struct AcquireNextImageRequest {
    RingBuffer* responseRing;
    VkContext* context;
    XWindowSwapchain* swapchain;
    uint64_t timeout;
    VkSemaphore signalSemaphore;
    VkFence fence;
} AcquireNextImageRequest;

typedef struct SetIdleImageRequest {
    XWindowSwapchain* swapchain;
    uint8_t imageIndex;
    uint16_t maxFramerate;
} SetIdleImageRequest;

const VkPresentModeKHR supportedPresentModes[4] = {
    VK_PRESENT_MODE_IMMEDIATE_KHR,
    VK_PRESENT_MODE_MAILBOX_KHR,
    VK_PRESENT_MODE_FIFO_KHR,
    VK_PRESENT_MODE_FIFO_RELAXED_KHR
};

void getWindowSize(WindowSystem* windowSystem, int windowId, short* outSize) {
    WindowSystem_getSize(windowSystem, (unsigned long)(uint32_t)windowId, outSize);
}

/* First memory type that has *all* the required property flags (getMemoryTypeIndex only needs one of them). */
static int findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags required, VkMemoryPropertyFlags* outFlags) {
    for (uint32_t i = 0; i < deviceMemoryInfo.memoryTypeCount; i++) {
        VkMemoryPropertyFlags flags = deviceMemoryInfo.memoryTypes[i].propertyFlags;
        if ((typeBits & (1u << i)) && (flags & required) == required) {
            if (outFlags) *outFlags = flags;
            return (int)i;
        }
    }
    return -1;
}

static VkResult createStagingBuffer(XWindowSwapchain* swapchain) {
    VkDeviceSize size = (VkDeviceSize)swapchain->imageSize[0] * swapchain->imageSize[1] * 4;

    VkBufferCreateInfo bufferInfo = {0};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkResult result = vulkanWrapper.vkCreateBuffer(swapchain->device, &bufferInfo, NULL, &swapchain->stagingBuffer);
    if (result != VK_SUCCESS) return result;

    VkMemoryRequirements memReqs;
    vulkanWrapper.vkGetBufferMemoryRequirements(swapchain->device, swapchain->stagingBuffer, &memReqs);

    /* Prefer cached memory: the CPU reads every frame back, uncached reads are very slow. */
    static const VkMemoryPropertyFlags candidates[] = {
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
    };

    int memoryTypeIndex = -1;
    VkMemoryPropertyFlags memoryFlags = 0;
    for (int i = 0; i < ARRAY_SIZE(candidates) && memoryTypeIndex < 0; i++) {
        memoryTypeIndex = findMemoryType(memReqs.memoryTypeBits, candidates[i], &memoryFlags);
    }
    if (memoryTypeIndex < 0) return VK_ERROR_OUT_OF_DEVICE_MEMORY;

    VkMemoryAllocateInfo memoryInfo = {0};
    memoryInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    memoryInfo.allocationSize = memReqs.size;
    memoryInfo.memoryTypeIndex = memoryTypeIndex;

    result = vulkanWrapper.vkAllocateMemory(swapchain->device, &memoryInfo, NULL, &swapchain->stagingMemory);
    if (result != VK_SUCCESS) return result;

    result = vulkanWrapper.vkBindBufferMemory(swapchain->device, swapchain->stagingBuffer, swapchain->stagingMemory, 0);
    if (result != VK_SUCCESS) return result;

    result = vulkanWrapper.vkMapMemory(swapchain->device, swapchain->stagingMemory, 0, VK_WHOLE_SIZE, 0, &swapchain->stagingPixels);
    if (result != VK_SUCCESS) return result;

    swapchain->stagingCoherent = (memoryFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
    return VK_SUCCESS;
}

static VkImageCreateInfo getImageInfo(XWindowSwapchain* swapchain, VkFormat imageFormat, VkImageUsageFlags imageUsage) {
    BITMASK_SET(imageUsage, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

    VkImageCreateInfo imageInfo = {0};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.flags = VK_IMAGE_CREATE_ALIAS_BIT;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = imageFormat;
    imageInfo.extent.width = swapchain->imageSize[0];
    imageInfo.extent.height = swapchain->imageSize[1];
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = imageUsage;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    return imageInfo;
}

static VkResult createFence(XWindowSwapchain* swapchain, XWindowSwapchain_Image* swapchainImage) {
    VkFenceCreateInfo fenceInfo = {0};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    return vulkanWrapper.vkCreateFence(swapchain->device, &fenceInfo, NULL, &swapchainImage->fence);
}

static VkResult createOffscreenImage(XWindowSwapchain* swapchain, XWindowSwapchain_Image* swapchainImage, VkFormat imageFormat, VkImageUsageFlags imageUsage) {
    VkImageCreateInfo imageInfo = getImageInfo(swapchain, imageFormat, imageUsage);

    VkResult result;
    result = vulkanWrapper.vkCreateImage(swapchain->device, &imageInfo, NULL, &swapchainImage->image);
    if (result != VK_SUCCESS) return result;

    VkMemoryRequirements memReqs;
    vulkanWrapper.vkGetImageMemoryRequirements(swapchain->device, swapchainImage->image, &memReqs);

    VkMemoryAllocateInfo memoryInfo = {0};
    memoryInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    memoryInfo.allocationSize = memReqs.size;
    memoryInfo.memoryTypeIndex = getMemoryTypeIndex(memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    result = vulkanWrapper.vkAllocateMemory(swapchain->device, &memoryInfo, NULL, &swapchainImage->memory);
    if (result != VK_SUCCESS) return result;

    result = vulkanWrapper.vkBindImageMemory(swapchain->device, swapchainImage->image, swapchainImage->memory, 0);
    if (result != VK_SUCCESS) return result;

    return createFence(swapchain, swapchainImage);
}

static void destroyImages(XWindowSwapchain* swapchain) {
    for (int i = 0; i < swapchain->imageCount; i++) {
        XWindowSwapchain_Image* swapchainImage = &swapchain->images[i];

        if (swapchainImage->image) vulkanWrapper.vkDestroyImage(swapchain->device, swapchainImage->image, NULL);
        if (swapchainImage->memory) vulkanWrapper.vkFreeMemory(swapchain->device, swapchainImage->memory, NULL);
        if (swapchainImage->fence) vulkanWrapper.vkDestroyFence(swapchain->device, swapchainImage->fence, NULL);
        memset(swapchainImage, 0, sizeof(*swapchainImage));
    }
}

/* Images that Termux:X11 shows directly. On any failure nothing is left behind and the caller uses XPutImage. */
static bool createDirectImages(XWindowSwapchain* swapchain, const VkSwapchainCreateInfoKHR* swapchainInfo, int maxFramerate) {
    /* The X server keeps the image on screen until the next one replaces it, so two can never be enough. */
    int imageCount = MAX(swapchainInfo->minImageCount, 3);
    if (imageCount > X11_DRI3_BUFFERS) return false;

    swapchain->ahbPresenter = AhbPresenter_create(swapchain->device, swapchain->windowSystem,
        (unsigned long)(uint32_t)swapchain->windowId,
        swapchain->presentMode == VK_PRESENT_MODE_FIFO_KHR ? maxFramerate : 0,
        swapchain->presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR);
    if (!swapchain->ahbPresenter) return false;

    swapchain->imageCount = imageCount;
    swapchain->images = calloc(imageCount, sizeof(XWindowSwapchain_Image));
    VkImageCreateInfo imageInfo = getImageInfo(swapchain, swapchainInfo->imageFormat, swapchainInfo->imageUsage);

    bool ok = swapchain->images != NULL;
    for (int i = 0; ok && i < imageCount; i++) {
        XWindowSwapchain_Image* swapchainImage = &swapchain->images[i];
        ok = AhbPresenter_createImage(swapchain->ahbPresenter, i, &imageInfo, &swapchainImage->image, &swapchainImage->memory) &&
             createFence(swapchain, swapchainImage) == VK_SUCCESS;
    }

    if (!ok) {
        AhbPresenter_destroy(swapchain->ahbPresenter);
        swapchain->ahbPresenter = NULL;
        if (swapchain->images) destroyImages(swapchain);
        MEMFREE(swapchain->images);
        swapchain->imageCount = 0;
    }
    return ok;
}

int getMinImageCountForPresentMode(VkPresentModeKHR presentMode) {
    if (presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR)
        return 1;
    else if (presentMode == VK_PRESENT_MODE_MAILBOX_KHR)
        return 3;
    else
        return 2;
}

int indexOfPresentMode(VkPresentModeKHR presentMode) {
    for (int i = 0; i < ARRAY_SIZE(supportedPresentModes); i++) {
        if (supportedPresentModes[i] == presentMode) return i;
    }
    return -1;
}

static VkResult createCopyCommandBuffers(XWindowSwapchain* swapchain, uint32_t graphicsQueueIndex) {
    VkCommandPoolCreateInfo commandPoolInfo = {0};
    commandPoolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    commandPoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    commandPoolInfo.queueFamilyIndex = graphicsQueueIndex;

    VkResult result = vulkanWrapper.vkCreateCommandPool(swapchain->device, &commandPoolInfo, NULL, &swapchain->commandPool);
    if (result != VK_SUCCESS) return result;

    VkCommandBufferAllocateInfo commandBufferInfo = {0};
    commandBufferInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commandBufferInfo.commandPool = swapchain->commandPool;
    commandBufferInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandBufferInfo.commandBufferCount = swapchain->imageCount;

    swapchain->commandBuffers = calloc(swapchain->imageCount, sizeof(VkCommandBuffer));
    result = vulkanWrapper.vkAllocateCommandBuffers(swapchain->device, &commandBufferInfo, swapchain->commandBuffers);
    return result;
}

static void setIdleImageThread(void* param) {
    SetIdleImageRequest* req = param;

    XWindowSwapchain_Image* swapchainImage = &req->swapchain->images[req->imageIndex];
    const uint64_t timeout = 100000000;
    vulkanWrapper.vkWaitForFences(req->swapchain->device, 1, &swapchainImage->fence, VK_TRUE, timeout);

    uint64_t frameTime = NSEC_PER_SEC / req->maxFramerate;
    uint64_t now = nanoTime();

    uint64_t lastIdleTime = req->swapchain->lastIdleTime > 0 ? req->swapchain->lastIdleTime : now;
    lastIdleTime = lastIdleTime <= (now - frameTime) ? now + frameTime : lastIdleTime + frameTime;
    uint64_t delayNanos = lastIdleTime - now;
    req->swapchain->lastIdleTime = lastIdleTime;

    struct timespec ts = {.tv_sec = 0, .tv_nsec = delayNanos};
    nanosleep(&ts, NULL);

    swapchainImage->acquired = false;
    free(req);
}

VkSurfaceFormatKHR* getSurfaceFormats(uint32_t* formatCount) {
    /* Only BGRA: that is the byte order an X11 ZPixmap expects, so frames need no CPU-side swizzle. */
    static const VkFormat supportedFormats[] = {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB};
    int supportedFormatCount = ARRAY_SIZE(supportedFormats);
    VkSurfaceFormatKHR* surfaceFormats = calloc(supportedFormatCount, sizeof(VkSurfaceFormatKHR));

    if (formatCount) *formatCount = supportedFormatCount;

    for (int i = 0; i < supportedFormatCount; i++) {
        surfaceFormats[i].format = supportedFormats[i];
        surfaceFormats[i].colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    }

    return surfaceFormats;
}

XWindowSwapchain* XWindowSwapchain_create(VkDevice device, uint32_t graphicsQueueIndex, VkSwapchainCreateInfoKHR* swapchainInfo, WindowSystem* windowSystem, int windowId, bool useDri3, int maxFramerate) {
    XWindowSwapchain* swapchain = calloc(1, sizeof(XWindowSwapchain));
    swapchain->device = device;
    swapchain->windowId = windowId;
    swapchain->presentMode = swapchainInfo->presentMode;
    swapchain->windowSystem = windowSystem;
    swapchain->lastSizeCheckTime = 0;   /* compare with the window on the first acquire */

    swapchain->imageSize[0] = (short)swapchainInfo->imageExtent.width;
    swapchain->imageSize[1] = (short)swapchainInfo->imageExtent.height;
    if (swapchain->imageSize[0] <= 0 || swapchain->imageSize[1] <= 0) goto error;

    vulkanWrapper.vkGetDeviceQueue(device, graphicsQueueIndex, 0, &swapchain->queue);

    if (useDri3) {
        bool direct = createDirectImages(swapchain, swapchainInfo, maxFramerate);
        println("vortek-server: %s", direct ? "presenting through DRI3 (zero-copy)" : "DRI3 presentation not available, using XPutImage");
        if (direct) return swapchain;
    }

    swapchain->imageCount = swapchainInfo->minImageCount;
    swapchain->images = calloc(swapchain->imageCount, sizeof(XWindowSwapchain_Image));

    if (createStagingBuffer(swapchain) != VK_SUCCESS) goto error;

    swapchain->target = X11Target_create(windowSystem, (unsigned long)(uint32_t)windowId, swapchain->stagingPixels,
                                         swapchain->imageSize[0], swapchain->imageSize[1]);
    if (!swapchain->target) goto error;

    if (createCopyCommandBuffers(swapchain, graphicsQueueIndex) != VK_SUCCESS) goto error;

    for (int i = 0; i < swapchain->imageCount; i++) {
        VkResult result = createOffscreenImage(swapchain, &swapchain->images[i], swapchainInfo->imageFormat, swapchainInfo->imageUsage);
        if (result != VK_SUCCESS) goto error;
    }
    return swapchain;

error:
    XWindowSwapchain_destroy(device, swapchain);
    return NULL;
}

void XWindowSwapchain_destroy(VkDevice device, XWindowSwapchain* swapchain) {
    if (!swapchain) return;

    AhbPresenter_destroy(swapchain->ahbPresenter);   /* stops the present thread before its images go away */
    swapchain->ahbPresenter = NULL;

    X11Target_destroy(swapchain->target);
    swapchain->target = NULL;

    if (swapchain->stagingPixels) {
        vulkanWrapper.vkUnmapMemory(device, swapchain->stagingMemory);
        swapchain->stagingPixels = NULL;
    }

    if (swapchain->stagingBuffer) {
        vulkanWrapper.vkDestroyBuffer(device, swapchain->stagingBuffer, NULL);
        swapchain->stagingBuffer = VK_NULL_HANDLE;
    }

    if (swapchain->stagingMemory) {
        vulkanWrapper.vkFreeMemory(device, swapchain->stagingMemory, NULL);
        swapchain->stagingMemory = VK_NULL_HANDLE;
    }

    if (swapchain->commandBuffers) {
        vulkanWrapper.vkFreeCommandBuffers(device, swapchain->commandPool, swapchain->imageCount, swapchain->commandBuffers);
        MEMFREE(swapchain->commandBuffers);
    }

    if (swapchain->commandPool) {
        vulkanWrapper.vkDestroyCommandPool(device, swapchain->commandPool, NULL);
        swapchain->commandPool = NULL;
    }

    if (swapchain->images) destroyImages(swapchain);

    MEMFREE(swapchain->images);
    MEMFREE(swapchain);
}

static void acquireNextImageThread(void* param) {
    AcquireNextImageRequest* req = param;
    VkResult result = VK_SUCCESS;
    uint64_t endTime = nanoTime() + req->timeout;

    int imageIndex = -1;
    uint32_t busyWaitIter = 0;
    uint64_t nextWindowCheck = nanoTime() + NSEC_PER_SEC;
    while (req->context->status >= 0) {
        for (int i = 0; i < req->swapchain->imageCount; i++) {
            XWindowSwapchain_Image* swapchainImage = &req->swapchain->images[i];
            if (!swapchainImage->acquired &&
                (!req->swapchain->ahbPresenter || AhbPresenter_isIdle(req->swapchain->ahbPresenter, i))) {
                if (swapchainImage->fence) {
                    VkResult status = vulkanWrapper.vkGetFenceStatus(req->swapchain->device, swapchainImage->fence);
                    if (status == VK_NOT_READY) continue;
                }
                swapchainImage->acquired = true;
                imageIndex = i;
                break;
            }
        }

        /* SUBOPTIMAL is a success code: it may only be returned together with an acquired image. */
        if (imageIndex >= 0) {
            if (RingBuffer_hasStatus(req->context->clientRing, SWAPCHAIN_STATUS_SUBOPTIMAL)) result = VK_SUBOPTIMAL_KHR;
            break;
        }

        if (req->timeout == 0) {
            result = VK_NOT_READY;
            break;
        }
        else if (req->timeout != UINT64_MAX) {
            uint64_t currentTime = nanoTime();
            if (currentTime > endTime) {
                result = VK_TIMEOUT;
                break;
            }
        }

        /* no idle events will ever come for a window that is gone */
        if (req->swapchain->ahbPresenter && nanoTime() > nextWindowCheck) {
            nextWindowCheck = nanoTime() + NSEC_PER_SEC;
            short windowSize[2];
            getWindowSize(req->swapchain->windowSystem, req->swapchain->windowId, windowSize);
            if (windowSize[0] <= 0) {
                result = VK_ERROR_SURFACE_LOST_KHR;
                break;
            }
        }

        busyWaitIter = busyWait(busyWaitIter);
    }

    if (req->context->status < 0) result = req->context->status;

    if ((result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) && (req->signalSemaphore || req->fence)) {
        VkSubmitInfo submitInfo = {0};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        if (req->signalSemaphore) {
            submitInfo.pSignalSemaphores = &req->signalSemaphore;
            submitInfo.signalSemaphoreCount = 1;
        }

        vulkanWrapper.vkQueueSubmit(req->swapchain->queue, 1, &submitInfo, req->fence);
    }

    char outputBuffer[8];
    *(int*)(outputBuffer + 0) = result;
    *(int*)(outputBuffer + 4) = imageIndex;
    RingBuffer_write(req->responseRing, outputBuffer, sizeof(outputBuffer));
    free(req);
}

void XWindowSwapchain_acquireNextImage(XWindowSwapchain* swapchain, VkContext* context, uint64_t timeout, VkSemaphore signalSemaphore, VkFence fence, ringid_t ringId) {
    uint64_t now = nanoTime();
    if ((now - swapchain->lastSizeCheckTime) >= SIZE_CHECK_INTERVAL_NS) {
        swapchain->lastSizeCheckTime = now;

        short windowSize[2];
        getWindowSize(swapchain->windowSystem, swapchain->windowId, windowSize);

        if (swapchain->imageSize[0] != windowSize[0] || swapchain->imageSize[1] != windowSize[1]) {
            RingBuffer_setStatus(context->clientRing, SWAPCHAIN_STATUS_SUBOPTIMAL);
        }
    }

    AcquireNextImageRequest* acquireNextImageRequest = calloc(1, sizeof(AcquireNextImageRequest));
    acquireNextImageRequest->responseRing = context->ringPool[ringId].ring;
    acquireNextImageRequest->context = context;
    acquireNextImageRequest->swapchain = swapchain;
    acquireNextImageRequest->signalSemaphore = signalSemaphore;
    acquireNextImageRequest->fence = fence;
    acquireNextImageRequest->timeout = timeout;

    ThreadPool_run(context->threadPool, acquireNextImageThread, acquireNextImageRequest);
}

/* Zero-copy: only tie the app's semaphores to the image's fence; the present thread does the rest. */
static void queueDirectPresent(XWindowSwapchain* swapchain, uint32_t imageIndex, const VkSemaphore* waitSemaphores, uint32_t waitSemaphoreCount) {
    XWindowSwapchain_Image* swapchainImage = &swapchain->images[imageIndex];

    VkPipelineStageFlags waitDstStageMask[waitSemaphoreCount > 0 ? waitSemaphoreCount : 1];
    for (int i = 0; i < waitSemaphoreCount; i++) waitDstStageMask[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;

    VkSubmitInfo submitInfo = {0};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = waitSemaphoreCount;
    submitInfo.pWaitSemaphores = waitSemaphores;
    submitInfo.pWaitDstStageMask = waitDstStageMask;

    vulkanWrapper.vkResetFences(swapchain->device, 1, &swapchainImage->fence);
    if (vulkanWrapper.vkQueueSubmit(swapchain->queue, 1, &submitInfo, swapchainImage->fence) == VK_SUCCESS) {
        AhbPresenter_queue(swapchain->ahbPresenter, imageIndex, swapchainImage->fence, &swapchainImage->acquired);
    }
    else swapchainImage->acquired = false;
}

void XWindowSwapchain_presentImage(XWindowSwapchain* swapchain, VkContext* context, uint32_t imageIndex, const VkSemaphore* waitSemaphores, uint32_t waitSemaphoreCount) {
    XWindowSwapchain_Image* swapchainImage = &swapchain->images[imageIndex];
    if (swapchain->ahbPresenter) {
        queueDirectPresent(swapchain, imageIndex, waitSemaphores, waitSemaphoreCount);
        return;
    }

    VkCommandBuffer commandBuffer = swapchain->commandBuffers[imageIndex];

    VkCommandBufferBeginInfo beginInfo = {0};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vulkanWrapper.vkBeginCommandBuffer(commandBuffer, &beginInfo);

    VkBufferImageCopy region = {0};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent.width = swapchain->imageSize[0];
    region.imageExtent.height = swapchain->imageSize[1];
    region.imageExtent.depth = 1;

    /* Same layout assumption as the original code (no explicit barrier). */
    vulkanWrapper.vkCmdCopyImageToBuffer(commandBuffer, swapchainImage->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swapchain->stagingBuffer, 1, &region);
    vulkanWrapper.vkEndCommandBuffer(commandBuffer);

    VkSubmitInfo submitInfo = {0};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;
    submitInfo.waitSemaphoreCount = waitSemaphoreCount;
    submitInfo.pWaitSemaphores = waitSemaphores;

    VkPipelineStageFlags waitDstStageMask[waitSemaphoreCount > 0 ? waitSemaphoreCount : 1];
    if (waitSemaphoreCount > 0) {
        for (int i = 0; i < waitSemaphoreCount; i++) waitDstStageMask[i] = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        submitInfo.pWaitDstStageMask = waitDstStageMask;
    }

    /* The fence starts signaled; it must be unsignaled again before every submit. */
    vulkanWrapper.vkResetFences(swapchain->device, 1, &swapchainImage->fence);
    VkResult result = vulkanWrapper.vkQueueSubmit(swapchain->queue, 1, &submitInfo, swapchainImage->fence);

    if (result == VK_SUCCESS) {
        result = vulkanWrapper.vkWaitForFences(swapchain->device, 1, &swapchainImage->fence, VK_TRUE, PRESENT_WAIT_TIMEOUT_NS);
    }

    if (result == VK_SUCCESS) {
        if (!swapchain->stagingCoherent) {
            VkMappedMemoryRange range = {0};
            range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            range.memory = swapchain->stagingMemory;
            range.offset = 0;
            range.size = VK_WHOLE_SIZE;
            vulkanWrapper.vkInvalidateMappedMemoryRanges(swapchain->device, 1, &range);
        }

        X11Target_present(swapchain->target);
    }

    if (swapchain->presentMode == VK_PRESENT_MODE_FIFO_KHR && context->maxFramerate > 0) {
        SetIdleImageRequest* setIdleImageRequest = calloc(1, sizeof(SetIdleImageRequest));
        setIdleImageRequest->swapchain = swapchain;
        setIdleImageRequest->imageIndex = imageIndex;
        setIdleImageRequest->maxFramerate = context->maxFramerate;
        ThreadPool_run(context->threadPool, setIdleImageThread, setIdleImageRequest);
    }
    else swapchainImage->acquired = false;
}
