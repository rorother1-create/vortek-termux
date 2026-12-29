#include "ahb_present.h"
#include "ahb_compat.h"
#include "server_platform.h"
#include "vulkan_helper.h"

#define IDLE_WAIT_MS 1000

typedef struct AhbTarget {
    AHardwareBuffer* buffer;
    VkImage image;
    VkDeviceMemory memory;
    VkCommandBuffer commandBuffer;
} AhbTarget;

struct AhbPresenter {
    VkDevice device;
    VkCommandPool commandPool;
    uint32_t queueFamilyIndex;
    int width;
    int height;
    X11Dri3* dri3;
    AhbTarget targets[X11_DRI3_BUFFERS];
    int current;
};

static bool createTarget(AhbPresenter* presenter, int index) {
    AhbTarget* target = &presenter->targets[index];

    /* CPU usage too: for a window that is not full screen, Termux:X11 copies the pixmap on the CPU. */
    AHardwareBuffer_Desc desc = {0};
    desc.width = presenter->width;
    desc.height = presenter->height;
    desc.layers = 1;
    desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    desc.usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER |
                 AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
    if (AHardwareBuffer_allocate(&desc, &target->buffer) != 0 || !target->buffer) return false;

    AHardwareBuffer_Desc allocated;
    AHardwareBuffer_describe(target->buffer, &allocated);
    if (allocated.stride == 0) return false;

    VkAndroidHardwareBufferPropertiesANDROID properties = {0};
    properties.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
    if (vulkanWrapper.vkGetAndroidHardwareBufferPropertiesANDROID(presenter->device, (void*)target->buffer, &properties) != VK_SUCCESS) return false;

    VkExternalMemoryImageCreateInfo externalInfo = {0};
    externalInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    externalInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;

    VkImageCreateInfo imageInfo = {0};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.pNext = &externalInfo;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    imageInfo.extent.width = presenter->width;
    imageInfo.extent.height = presenter->height;
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vulkanWrapper.vkCreateImage(presenter->device, &imageInfo, NULL, &target->image) != VK_SUCCESS) return false;

    VkImportAndroidHardwareBufferInfoANDROID importInfo = {0};
    importInfo.sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID;
    importInfo.buffer = (void*)target->buffer;

    VkMemoryDedicatedAllocateInfo dedicatedInfo = {0};
    dedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicatedInfo.pNext = &importInfo;
    dedicatedInfo.image = target->image;

    VkMemoryAllocateInfo memoryInfo = {0};
    memoryInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    memoryInfo.pNext = &dedicatedInfo;
    memoryInfo.allocationSize = properties.allocationSize;
    while (memoryInfo.memoryTypeIndex < 31 && !(properties.memoryTypeBits & (1u << memoryInfo.memoryTypeIndex))) {
        memoryInfo.memoryTypeIndex++;
    }
    if (vulkanWrapper.vkAllocateMemory(presenter->device, &memoryInfo, NULL, &target->memory) != VK_SUCCESS) return false;
    if (vulkanWrapper.vkBindImageMemory(presenter->device, target->image, target->memory, 0) != VK_SUCCESS) return false;

    VkCommandBufferAllocateInfo commandInfo = {0};
    commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commandInfo.commandPool = presenter->commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    if (vulkanWrapper.vkAllocateCommandBuffers(presenter->device, &commandInfo, &target->commandBuffer) != VK_SUCCESS) return false;

    return X11Dri3_import(presenter->dri3, index, (void*)target->buffer, presenter->width, presenter->height, allocated.stride);
}

AhbPresenter* AhbPresenter_create(VkDevice device, WindowSystem* windowSystem, unsigned long window,
                                  VkCommandPool commandPool, uint32_t queueFamilyIndex, int width, int height) {
    if (!vulkanWrapper.vkGetAndroidHardwareBufferPropertiesANDROID) return NULL;

    AhbPresenter* presenter = calloc(1, sizeof(AhbPresenter));
    if (!presenter) return NULL;
    presenter->device = device;
    presenter->commandPool = commandPool;
    presenter->queueFamilyIndex = queueFamilyIndex;
    presenter->width = width;
    presenter->height = height;

    presenter->dri3 = X11Dri3_create(windowSystem, window);
    bool ok = presenter->dri3 != NULL;
    for (int i = 0; ok && i < X11_DRI3_BUFFERS; i++) ok = createTarget(presenter, i);

    if (!ok) {
        AhbPresenter_destroy(presenter);
        return NULL;
    }
    return presenter;
}

VkCommandBuffer AhbPresenter_record(AhbPresenter* presenter, VkImage source) {
    presenter->current = X11Dri3_acquire(presenter->dri3, IDLE_WAIT_MS);
    if (presenter->current < 0) return VK_NULL_HANDLE;
    AhbTarget* target = &presenter->targets[presenter->current];

    VkCommandBufferBeginInfo beginInfo = {0};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vulkanWrapper.vkBeginCommandBuffer(target->commandBuffer, &beginInfo) != VK_SUCCESS) return VK_NULL_HANDLE;

    /* The old content is overwritten completely, so it can be discarded (no ownership transfer back needed). */
    VkImageMemoryBarrier barrier = {0};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = target->image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    vulkanWrapper.vkCmdPipelineBarrier(target->commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                       0, 0, NULL, 0, NULL, 1, &barrier);

    /*
     * A raw copy, not a blit: BGRA bytes land unchanged in the RGBA buffer, which is what Termux:X11 expects for this
     * kind of pixmap, and sRGB images are not converted.
     */
    VkImageCopy region = {0};
    region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.srcSubresource.layerCount = 1;
    region.dstSubresource = region.srcSubresource;
    region.extent.width = presenter->width;
    region.extent.height = presenter->height;
    region.extent.depth = 1;
    vulkanWrapper.vkCmdCopyImage(target->commandBuffer, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                 target->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    /* hand the buffer to its reader outside Vulkan */
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = presenter->queueFamilyIndex;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT;
    vulkanWrapper.vkCmdPipelineBarrier(target->commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                                       0, 0, NULL, 0, NULL, 1, &barrier);

    if (vulkanWrapper.vkEndCommandBuffer(target->commandBuffer) != VK_SUCCESS) return VK_NULL_HANDLE;
    return target->commandBuffer;
}

bool AhbPresenter_present(AhbPresenter* presenter) {
    return X11Dri3_present(presenter->dri3, presenter->current);
}

void AhbPresenter_destroy(AhbPresenter* presenter) {
    if (!presenter) return;

    X11Dri3_destroy(presenter->dri3);
    for (int i = 0; i < X11_DRI3_BUFFERS; i++) {
        AhbTarget* target = &presenter->targets[i];
        if (target->commandBuffer) vulkanWrapper.vkFreeCommandBuffers(presenter->device, presenter->commandPool, 1, &target->commandBuffer);
        if (target->image) vulkanWrapper.vkDestroyImage(presenter->device, target->image, NULL);
        if (target->memory) vulkanWrapper.vkFreeMemory(presenter->device, target->memory, NULL);
        if (target->buffer) AHardwareBuffer_release(target->buffer);
    }
    free(presenter);
}
