#ifndef VORTEK_CONTEXT_H
#define VORTEK_CONTEXT_H

#include "vortek.h"
#include "xwindow_swapchain.h"
#include "texture_decoder.h"
#include "server_async_pipeline_manager.h"
#include "synchronization_object_manager.h"

typedef struct VkContext {
    int clientFd;
    int vkMaxVersion;
    short maxDeviceMemory;
    short imageCacheSize;
    ResourceMemoryType resourceMemoryType;
    ArrayList* exposedDeviceExtensions;
    ArrayList* disabledDeviceExtensions;
    uint64_t totalAllocationSize;
    uint8_t presentMode;
    uint16_t maxFramerate;
    bool asyncPipelineCreation;
    bool useDri3;

    bool hasExternalMemoryFd;
    bool hasExternalMemoryDMABuf;

#if ENABLE_VALIDATION_LAYER
    VkDebugReportCallbackEXT debugReportCallback;
#endif

    char* inputBuffer;
    int inputBufferSize;
    MemoryPool memoryPool;

    pthread_t requestHandlerThread;
    RingBuffer* clientRing;
    RingBuffer* serverRing;
    RingBufferPool ringPool[RING_POOL_ARRAY_LEN];
    VkResult status;

    int graphicsQueueIndex;

    TextureDecoder* textureDecoder;
    ShaderInspector* shaderInspector;
    ThreadPool* threadPool;

    ArrayList extraDataRequests;
    pthread_mutex_t extraDataRequestsMutex;

    WindowSystem windowSystem;
    uint8_t engineID;
    uint32_t engineVersion;
    VkDriverId driverID;

    AsyncPipelineManager asyncPipelineManager;
} VkContext;

typedef struct ExtraDataRequest {
    uint16_t requestId;
    void* data;
    int size;
} ExtraDataRequest;

/* Options of a client context; filled in from the vortek-server command line. */
typedef struct VkContextOptions {
    int vkMaxVersion;                       // packed Vulkan version reported to the client
    short maxDeviceMemory;                  // MB, 0 = derived from the device
    short imageCacheSize;                   // MB, 0 = texture cache disabled
    ResourceMemoryType resourceMemoryType;
    uint8_t presentMode;                    // index into supportedPresentModes
    uint16_t maxFramerate;                  // 0 = unlimited (forced to 60 for FIFO)
    bool asyncPipelineCreation;
    bool useDri3;                           // try zero-copy DRI3 presentation
    const char** exposedDeviceExtensions;   // NULL = expose everything the driver has
    int exposedDeviceExtensionCount;
} VkContextOptions;

extern VkContext* createVkContext(int clientFd, const VkContextOptions* options);
extern void destroyVkContext(VkContext* context);
extern bool handleExtraDataRequest(VkContext* context, uint16_t requestId, int requestLength);

#endif
