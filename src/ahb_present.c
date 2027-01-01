#include "ahb_present.h"
#include "ahb_compat.h"
#include "server_platform.h"
#include "time_utils.h"
#include "vulkan_helper.h"

#include <pthread.h>

#define FENCE_POLL_NS 100000000ull   /* how often a waiting present thread checks whether it should stop */

typedef struct PendingPresent {
    int index;
    VkFence fence;
    bool* acquired;
} PendingPresent;

struct AhbPresenter {
    VkDevice device;
    int maxFramerate;            /* 0 = no cap */
    bool async;                  /* immediate present mode */
    uint64_t nextFrameTime;
    X11Dri3* dri3;
    AHardwareBuffer* buffers[X11_DRI3_BUFFERS];

    pthread_t thread;
    bool threadStarted;
    bool stop;
    pthread_mutex_t mutex;
    pthread_cond_t pending;
    PendingPresent queue[X11_DRI3_BUFFERS];   /* an image is queued at most once, so this cannot overflow */
    int head;
    int count;

    WindowSystem* windowSystem;
    AhbPresenter* next;          /* in livePresenters */
};

/* Clients are served by different threads, so the list has its own lock. */
static pthread_mutex_t liveMutex = PTHREAD_MUTEX_INITIALIZER;
static AhbPresenter* livePresenters;

static void stopPresenting(AhbPresenter* presenter) {
    if (presenter->threadStarted) {
        pthread_mutex_lock(&presenter->mutex);
        presenter->stop = true;
        pthread_cond_signal(&presenter->pending);
        pthread_mutex_unlock(&presenter->mutex);
        pthread_join(presenter->thread, NULL);
        presenter->threadStarted = false;
    }
    X11Dri3_destroy(presenter->dri3);
    presenter->dri3 = NULL;
}

static bool shouldStop(AhbPresenter* presenter) {
    pthread_mutex_lock(&presenter->mutex);
    bool stop = presenter->stop;
    pthread_mutex_unlock(&presenter->mutex);
    return stop;
}

/* The frame cap, for FIFO: keep presents at least one frame time apart. */
static void paceFrame(AhbPresenter* presenter) {
    if (presenter->maxFramerate <= 0) return;

    uint64_t frameTime = NSEC_PER_SEC / presenter->maxFramerate;
    uint64_t now = nanoTime();
    if (presenter->nextFrameTime > now) {
        uint64_t delay = presenter->nextFrameTime - now;
        struct timespec ts = {.tv_sec = delay / NSEC_PER_SEC, .tv_nsec = delay % NSEC_PER_SEC};
        nanosleep(&ts, NULL);
        now = presenter->nextFrameTime;
    }
    presenter->nextFrameTime = now + frameTime;
}

static void* presentThread(void* param) {
    AhbPresenter* presenter = param;

    for (;;) {
        pthread_mutex_lock(&presenter->mutex);
        while (!presenter->stop && presenter->count == 0) pthread_cond_wait(&presenter->pending, &presenter->mutex);
        if (presenter->stop) {
            pthread_mutex_unlock(&presenter->mutex);
            return NULL;
        }
        PendingPresent frame = presenter->queue[presenter->head];
        presenter->head = (presenter->head + 1) % X11_DRI3_BUFFERS;
        presenter->count--;
        pthread_mutex_unlock(&presenter->mutex);

        VkResult result;
        do {
            result = vulkanWrapper.vkWaitForFences(presenter->device, 1, &frame.fence, VK_TRUE, FENCE_POLL_NS);
        }
        while (result == VK_TIMEOUT && !shouldStop(presenter));

        if (result == VK_SUCCESS) {
            paceFrame(presenter);
            X11Dri3_present(presenter->dri3, frame.index, presenter->async);
        }
        *frame.acquired = false;
    }
}

AhbPresenter* AhbPresenter_create(VkDevice device, WindowSystem* windowSystem, unsigned long window, int maxFramerate, bool async) {
    if (!vulkanWrapper.vkGetAndroidHardwareBufferPropertiesANDROID) return NULL;

    AhbPresenter* presenter = calloc(1, sizeof(AhbPresenter));
    if (!presenter) return NULL;
    presenter->device = device;
    presenter->windowSystem = windowSystem;
    presenter->maxFramerate = maxFramerate;
    presenter->async = async;
    pthread_mutex_init(&presenter->mutex, NULL);
    pthread_cond_init(&presenter->pending, NULL);

    presenter->dri3 = X11Dri3_create(windowSystem, window);
    if (presenter->dri3) presenter->threadStarted = pthread_create(&presenter->thread, NULL, presentThread, presenter) == 0;

    if (!presenter->threadStarted) {
        AhbPresenter_destroy(presenter);
        return NULL;
    }

    pthread_mutex_lock(&liveMutex);
    presenter->next = livePresenters;
    livePresenters = presenter;
    pthread_mutex_unlock(&liveMutex);
    return presenter;
}

static void forgetPresenter(AhbPresenter* presenter) {
    pthread_mutex_lock(&liveMutex);
    for (AhbPresenter** link = &livePresenters; *link; link = &(*link)->next) {
        if (*link == presenter) {
            *link = presenter->next;
            break;
        }
    }
    pthread_mutex_unlock(&liveMutex);
}

void AhbPresenter_shutdownAll(WindowSystem* windowSystem) {
    pthread_mutex_lock(&liveMutex);
    for (AhbPresenter** link = &livePresenters; *link;) {
        AhbPresenter* presenter = *link;
        if (presenter->windowSystem == windowSystem) {
            *link = presenter->next;
            stopPresenting(presenter);
        }
        else link = &presenter->next;
    }
    pthread_mutex_unlock(&liveMutex);
}

bool AhbPresenter_createImage(AhbPresenter* presenter, int index, const VkImageCreateInfo* imageInfo,
                              VkImage* outImage, VkDeviceMemory* outMemory) {
    /* BGRA like the swapchain formats and like the X server's own pixels, so nothing has to be converted.
     * CPU usage: for a window that is not full screen, Termux:X11 copies the pixmap on the CPU. */
    AHardwareBuffer_Desc desc = {0};
    desc.width = imageInfo->extent.width;
    desc.height = imageInfo->extent.height;
    desc.layers = 1;
    desc.format = AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM;
    desc.usage = AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                 AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY | AHARDWAREBUFFER_USAGE_CPU_READ_RARELY |
                 AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
    AHardwareBuffer* buffer = NULL;
    if (AHardwareBuffer_allocate(&desc, &buffer) != 0 || !buffer) return false;
    presenter->buffers[index] = buffer;

    AHardwareBuffer_Desc allocated;
    AHardwareBuffer_describe(buffer, &allocated);
    if (allocated.stride == 0) return false;

    VkAndroidHardwareBufferPropertiesANDROID properties = {0};
    properties.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
    if (vulkanWrapper.vkGetAndroidHardwareBufferPropertiesANDROID(presenter->device, (void*)buffer, &properties) != VK_SUCCESS) return false;

    VkExternalMemoryImageCreateInfo externalInfo = {0};
    externalInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    externalInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;

    VkImageCreateInfo createInfo = *imageInfo;
    createInfo.pNext = &externalInfo;
    createInfo.flags = 0;
    if (vulkanWrapper.vkCreateImage(presenter->device, &createInfo, NULL, outImage) != VK_SUCCESS) return false;

    VkImportAndroidHardwareBufferInfoANDROID importInfo = {0};
    importInfo.sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID;
    importInfo.buffer = (void*)buffer;

    VkMemoryDedicatedAllocateInfo dedicatedInfo = {0};
    dedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicatedInfo.pNext = &importInfo;
    dedicatedInfo.image = *outImage;

    VkMemoryAllocateInfo memoryInfo = {0};
    memoryInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    memoryInfo.pNext = &dedicatedInfo;
    memoryInfo.allocationSize = properties.allocationSize;
    while (memoryInfo.memoryTypeIndex < 31 && !(properties.memoryTypeBits & (1u << memoryInfo.memoryTypeIndex))) {
        memoryInfo.memoryTypeIndex++;
    }
    if (vulkanWrapper.vkAllocateMemory(presenter->device, &memoryInfo, NULL, outMemory) != VK_SUCCESS) return false;
    if (vulkanWrapper.vkBindImageMemory(presenter->device, *outImage, *outMemory, 0) != VK_SUCCESS) return false;

    return X11Dri3_import(presenter->dri3, index, (void*)buffer, desc.width, desc.height, allocated.stride);
}

void AhbPresenter_queue(AhbPresenter* presenter, int index, VkFence fence, bool* acquired) {
    pthread_mutex_lock(&presenter->mutex);
    PendingPresent* frame = &presenter->queue[(presenter->head + presenter->count) % X11_DRI3_BUFFERS];
    frame->index = index;
    frame->fence = fence;
    frame->acquired = acquired;
    presenter->count++;
    pthread_cond_signal(&presenter->pending);
    pthread_mutex_unlock(&presenter->mutex);
}

bool AhbPresenter_isIdle(AhbPresenter* presenter, int index) {
    return X11Dri3_isIdle(presenter->dri3, index);
}

void AhbPresenter_destroy(AhbPresenter* presenter) {
    if (!presenter) return;

    forgetPresenter(presenter);
    stopPresenting(presenter);
    for (int i = 0; i < X11_DRI3_BUFFERS; i++) {
        if (presenter->buffers[i]) AHardwareBuffer_release(presenter->buffers[i]);   /* images keep their own reference */
    }
    pthread_cond_destroy(&presenter->pending);
    pthread_mutex_destroy(&presenter->mutex);
    free(presenter);
}
