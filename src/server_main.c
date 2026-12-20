#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <libgen.h>
#include <limits.h>
#include <poll.h>
#include <sys/file.h>
#include <time.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/un.h>

#include "vk_context.h"
#include "vortek_serializer.h"
#include "request_handler.h"
#include "vulkan_helper.h"

/*
 * vortek-server: the Vortek renderer for Termux.
 *
 * It accepts the unix-socket connections of the Vortek client library (libvulkan_vortek.so), runs
 * their Vulkan calls on the Android driver and presents the frames into Termux:X11:
 *
 *   accept() -> read CREATE_CONTEXT header -> createVkContext() (sends the shared
 *   memory rings to the client) -> keep reading SEND_EXTRA_DATA headers off the
 *   socket until the client disconnects -> destroyVkContext().
 */

VulkanWrapper vulkanWrapper = {0};
bool vortekSerializerCastVkObject = true;

static VkContextOptions contextOptions;
static const char** exposedExtensions = NULL;
static volatile sig_atomic_t stopRequested = 0;
static bool verbose = false;
static bool requireDisplay = false;
static int idleExitSeconds = 0;        /* 0 = run until stopped */
static int activeClients = 0;          /* number of connected clients (atomic) */

static void onSignal(int sig) {
    (void)sig;
    stopRequested = 1;
}

static void usage(const char* prog) {
    fprintf(stderr,
        "Usage: %s [options]\n"
        "  -s, --socket PATH          unix socket to listen on\n"
        "                             (default: $VORTEK_SERVER_PATH or $TMPDIR/.vortek/V0)\n"
        "  -l, --libvulkan PATH       Vulkan loader to use (default: %s)\n"
        "  -V, --vk-version VER       auto | 1.1 | 1.2 | 1.3        (default: auto)\n"
        "  -m, --max-device-memory MB 0 = derive from the device     (default: 0)\n"
        "  -c, --image-cache MB       texture decode cache, 0 = off  (default: 0)\n"
        "  -r, --resource-memory T    auto | opaque-fd | dma-buf | ahb (default: auto)\n"
        "  -p, --present-mode M       immediate | mailbox | fifo | fifo-relaxed (default: fifo)\n"
        "  -f, --max-fps N            frame cap, forces fifo when > 0 (default: 60)\n"
        "  -e, --extensions A,B,...   only expose these device extensions (default: all)\n"
        "  -a, --async-pipelines      create pipelines asynchronously\n"
        "  -d, --require-display      refuse to start unless the X display ($DISPLAY, Termux:X11) can be opened\n"
        "  -i, --idle-exit SECONDS    exit after this long with no clients (0 = never; the client library\n"
        "                             auto-starts the server with an idle timeout)\n"
        "  -v, --verbose\n"
        "  -h, --help\n", prog, LIBVULKAN_PATH);
}

static void* openVulkanLibrary(const char* path) {
    /*
     * Always absolute paths. A bare "libvulkan.so" would resolve to the Khronos loader that
     * Termux installs in $PREFIX/lib (vulkan-loader-generic), which would enumerate our own
     * ICD again and loop back into this server instead of reaching the Android driver.
     */
    static const char* defaults[] = {LIBVULKAN_PATH, "/system/lib/libvulkan.so"};
    void* libvulkan = NULL;

    if (path) {
        libvulkan = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    }
    else {
        for (size_t i = 0; i < sizeof(defaults) / sizeof(defaults[0]) && !libvulkan; i++) {
            libvulkan = dlopen(defaults[i], RTLD_NOW | RTLD_LOCAL);
        }
    }

    if (!libvulkan) fprintf(stderr, "vortek: unable to open libvulkan: %s\n", dlerror());
    return libvulkan;
}

static bool parseVkVersion(const char* text, int* outVersion) {
    if (strcmp(text, "1.1") == 0) *outVersion = VK_MAKE_API_VERSION(0, 1, 1, 0);
    else if (strcmp(text, "1.2") == 0) *outVersion = VK_MAKE_API_VERSION(0, 1, 2, 0);
    else if (strcmp(text, "1.3") == 0) *outVersion = VK_MAKE_API_VERSION(0, 1, 3, 0);
    else return false;
    return true;
}

static bool parseResourceMemoryType(const char* text, ResourceMemoryType* outType) {
    if (strcmp(text, "auto") == 0) *outType = RESOURCE_MEMORY_TYPE_AUTO;
    else if (strcmp(text, "opaque-fd") == 0) *outType = RESOURCE_MEMORY_TYPE_OPAQUE_FD;
    else if (strcmp(text, "dma-buf") == 0) *outType = RESOURCE_MEMORY_TYPE_DMA_BUF;
    else if (strcmp(text, "ahb") == 0) *outType = RESOURCE_MEMORY_TYPE_AHARDWAREBUFFER;
    else return false;
    return true;
}

static bool parsePresentMode(const char* text, VkPresentModeKHR* outMode) {
    if (strcmp(text, "immediate") == 0) *outMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    else if (strcmp(text, "mailbox") == 0) *outMode = VK_PRESENT_MODE_MAILBOX_KHR;
    else if (strcmp(text, "fifo") == 0) *outMode = VK_PRESENT_MODE_FIFO_KHR;
    else if (strcmp(text, "fifo-relaxed") == 0) *outMode = VK_PRESENT_MODE_FIFO_RELAXED_KHR;
    else return false;
    return true;
}

static void defaultSocketPath(char* buf, size_t size) {
    const char* env = getenv("VORTEK_SERVER_PATH");
    if (env && *env) {
        snprintf(buf, size, "%s", env);
        return;
    }
    const char* tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = VORTEK_TMPDIR_DEFAULT;
    snprintf(buf, size, "%s/.vortek/V0", tmp);
}

static void mkdirs(const char* dir) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0700);
            *p = '/';
        }
    }
    mkdir(tmp, 0700);
}

static bool readHeader(int fd, int* outCode, int* outSize) {
    char header[HEADER_SIZE];
    if (sock_read(fd, header, HEADER_SIZE) != HEADER_SIZE) return false;
    *outCode = *(int*)(header + 0);
    *outSize = *(int*)(header + 4);
    return true;
}

static void* connectionThreadBody(void* param) {
    int clientFd = (int)(intptr_t)param;
    int code, size;

    if (!readHeader(clientFd, &code, &size) || code != REQUEST_CODE_CREATE_CONTEXT) {
        close(clientFd);
        return NULL;
    }

    VkContext* context = createVkContext(clientFd, &contextOptions);
    if (!context) {
        fprintf(stderr, "vortek: failed to create context\n");
        close(clientFd);
        return NULL;
    }
    if (verbose) fprintf(stderr, "vortek: client connected (fd=%d)\n", clientFd);

    /* Large requests do not fit the ring buffer and arrive over the socket. */
    while (readHeader(clientFd, &code, &size)) {
        if (code > INT16_MAX) {
            uint16_t requestId = code & 0xffff;
            int requestCode = code >> 16;
            if (requestCode == REQUEST_CODE_SEND_EXTRA_DATA) {
                if (!handleExtraDataRequest(context, requestId, size)) break;
            }
        }
    }

    if (verbose) fprintf(stderr, "vortek: client disconnected (fd=%d)\n", clientFd);
    destroyVkContext(context);
    close(clientFd);
    return NULL;
}

static void* connectionThread(void* param) {
    connectionThreadBody(param);
    __atomic_sub_fetch(&activeClients, 1, __ATOMIC_SEQ_CST);
    return NULL;
}

static int64_t monotonicSeconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

int main(int argc, char** argv) {
    char socketPath[sizeof(((struct sockaddr_un*)0)->sun_path)];
    defaultSocketPath(socketPath, sizeof(socketPath));
    const char* libvulkanPath = NULL;
    bool autoVersion = true;
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;

    memset(&contextOptions, 0, sizeof(contextOptions));
    contextOptions.maxFramerate = 60;

    static const struct option longOptions[] = {
        {"socket", required_argument, 0, 's'}, {"libvulkan", required_argument, 0, 'l'},
        {"vk-version", required_argument, 0, 'V'}, {"max-device-memory", required_argument, 0, 'm'},
        {"image-cache", required_argument, 0, 'c'}, {"resource-memory", required_argument, 0, 'r'},
        {"present-mode", required_argument, 0, 'p'}, {"max-fps", required_argument, 0, 'f'},
        {"extensions", required_argument, 0, 'e'}, {"async-pipelines", no_argument, 0, 'a'}, {"require-display", no_argument, 0, 'd'}, {"idle-exit", required_argument, 0, 'i'},
        {"verbose", no_argument, 0, 'v'}, {"help", no_argument, 0, 'h'}, {0, 0, 0, 0}
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "s:l:V:m:c:r:p:f:e:adi:vh", longOptions, NULL)) != -1) {
        switch (opt) {
            case 's':
                if (strlen(optarg) >= sizeof(socketPath)) { fprintf(stderr, "socket path too long\n"); return 2; }
                strcpy(socketPath, optarg);
                break;
            case 'l': libvulkanPath = optarg; break;
            case 'V':
                if (strcmp(optarg, "auto") == 0) autoVersion = true;
                else if (parseVkVersion(optarg, &contextOptions.vkMaxVersion)) autoVersion = false;
                else { fprintf(stderr, "invalid --vk-version '%s'\n", optarg); return 2; }
                break;
            case 'm': contextOptions.maxDeviceMemory = (short)CLAMP(atoi(optarg), 0, INT16_MAX); break;
            case 'c': contextOptions.imageCacheSize = (short)CLAMP(atoi(optarg), 0, INT16_MAX); break;
            case 'r':
                if (!parseResourceMemoryType(optarg, &contextOptions.resourceMemoryType)) { fprintf(stderr, "invalid --resource-memory '%s'\n", optarg); return 2; }
                break;
            case 'p':
                if (!parsePresentMode(optarg, &presentMode)) { fprintf(stderr, "invalid --present-mode '%s'\n", optarg); return 2; }
                break;
            case 'f': contextOptions.maxFramerate = (uint16_t)CLAMP(atoi(optarg), 0, UINT16_MAX); break;
            case 'e': {
                char* list = strdup(optarg);
                int count = 0, capacity = 8;
                exposedExtensions = calloc(capacity, sizeof(char*));
                for (char* tok = strtok(list, ","); tok; tok = strtok(NULL, ",")) {
                    if (count == capacity) { capacity *= 2; exposedExtensions = realloc(exposedExtensions, capacity * sizeof(char*)); }
                    exposedExtensions[count++] = tok;
                }
                contextOptions.exposedDeviceExtensions = exposedExtensions;
                contextOptions.exposedDeviceExtensionCount = count;
                break;
            }
            case 'a': contextOptions.asyncPipelineCreation = true; break;
            case 'd': requireDisplay = true; break;
            case 'i': idleExitSeconds = CLAMP(atoi(optarg), 0, 86400); break;
            case 'v': verbose = true; break;
            case 'h': usage(argv[0]); return 0;
            default: usage(argv[0]); return 2;
        }
    }

    /*
     * Single instance per socket. The client library may start the server whenever it finds none, and several apps
     * can do that at the same moment; without this the later ones would unlink() the first one's socket.
     * The lock is held for the life of the process (the kernel drops it if we die, so a stale lock file is harmless).
     */
    {
        char lockDir[PATH_MAX], lockPath[PATH_MAX];
        snprintf(lockDir, sizeof(lockDir), "%s", socketPath);
        mkdirs(dirname(lockDir));
        snprintf(lockPath, sizeof(lockPath), "%s.lock", socketPath);
        int lockFd = open(lockPath, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (lockFd < 0 || flock(lockFd, LOCK_EX | LOCK_NB) < 0) {
            fprintf(stderr, "vortek-server: already running for %s\n", socketPath);
            return 0;
        }
    }

    contextOptions.presentMode = (uint8_t)indexOfPresentMode(presentMode);
    if (contextOptions.maxFramerate > 0) contextOptions.presentMode = (uint8_t)indexOfPresentMode(VK_PRESENT_MODE_FIFO_KHR);

    void* libvulkan = openVulkanLibrary(libvulkanPath);
    if (!libvulkan) return 1;
    initVulkanWrapper(&vulkanWrapper, libvulkan);
    if (!vulkanWrapper.vkCreateInstance || !vulkanWrapper.vkGetInstanceProcAddr) {
        fprintf(stderr, "vortek: libvulkan does not export the Vulkan entry points\n");
        return 1;
    }

    if (autoVersion) {
        /* Report what the driver supports, capped at 1.3. */
        uint32_t instanceVersion = VK_API_VERSION_1_1;
        if (vulkanWrapper.vkEnumerateInstanceVersion) vulkanWrapper.vkEnumerateInstanceVersion(&instanceVersion);
        uint32_t maxVersion = VK_MAKE_API_VERSION(0, 1, 3, 0);
        contextOptions.vkMaxVersion = (int)(instanceVersion < maxVersion ? VK_MAKE_API_VERSION(0, VK_API_VERSION_MAJOR(instanceVersion), VK_API_VERSION_MINOR(instanceVersion), 0) : maxVersion);
    }

    /* Vulkan apps need an X display (Xlib or XCB surfaces both end up as an X11 window). Probe it once so a
     * missing Termux:X11 is reported here, clearly, instead of as a lost surface inside the app. */
    {
        WindowSystem probe;
        WindowSystem_init(&probe);
        bool displayOk = WindowSystem_isAvailable(&probe);
        WindowSystem_destroy(&probe);

        const char* displayName = getenv("DISPLAY");
        if (displayOk) {
            fprintf(stderr, "vortek-server: X display %s reachable\n", displayName ? displayName : "(default)");
        }
        else if (requireDisplay) {
            fprintf(stderr, "vortek-server: no X display (DISPLAY=%s); start Termux:X11 first (termux-x11 :0)\n", displayName ? displayName : "unset");
            return 1;
        }
        else {
            fprintf(stderr, "vortek-server: WARNING no X display (DISPLAY=%s): apps cannot present until Termux:X11 is running\n", displayName ? displayName : "unset");
        }
    }

    signal(SIGPIPE, SIG_IGN);

    /* No SA_RESTART: accept() must return EINTR so the loop can see stopRequested. */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    char dirBuf[PATH_MAX];
    snprintf(dirBuf, sizeof(dirBuf), "%s", socketPath);
    mkdirs(dirname(dirBuf));
    unlink(socketPath);

    int listenFd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, socketPath, sizeof(addr.sun_path) - 1);
    if (listenFd < 0 || bind(listenFd, (struct sockaddr*)&addr, sizeof(addr)) < 0 || listen(listenFd, 8) < 0) {
        fprintf(stderr, "vortek: cannot listen on %s: %s\n", socketPath, strerror(errno));
        return 1;
    }
    chmod(socketPath, 0700);

    fprintf(stderr, "vortek-server: listening on %s (Vulkan %u.%u, present=fifo@%u fps)\n", socketPath,
            VK_API_VERSION_MAJOR(contextOptions.vkMaxVersion), VK_API_VERSION_MINOR(contextOptions.vkMaxVersion),
            contextOptions.maxFramerate);

    int64_t idleSince = monotonicSeconds();

    while (!stopRequested) {
        /* Wake up once a second so idle-exit and signals are noticed even when nobody connects. */
        struct pollfd pfd = {.fd = listenFd, .events = POLLIN};
        int ready = poll(&pfd, 1, 1000);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }

        int64_t now = monotonicSeconds();
        if (ready == 0) {
            if (__atomic_load_n(&activeClients, __ATOMIC_SEQ_CST) > 0) idleSince = now;
            else if (idleExitSeconds > 0 && now - idleSince >= idleExitSeconds) {
                fprintf(stderr, "vortek-server: idle for %d s, exiting\n", idleExitSeconds);
                break;
            }
            continue;
        }

        int clientFd = accept(listenFd, NULL, NULL);
        if (clientFd < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            break;
        }
        idleSince = now;

        __atomic_add_fetch(&activeClients, 1, __ATOMIC_SEQ_CST);
        pthread_t thread;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&thread, &attr, connectionThread, (void*)(intptr_t)clientFd) != 0) {
            __atomic_sub_fetch(&activeClients, 1, __ATOMIC_SEQ_CST);
            close(clientFd);
        }
        pthread_attr_destroy(&attr);
    }

    close(listenFd);
    unlink(socketPath);
    {
        char lockPath[PATH_MAX];
        snprintf(lockPath, sizeof(lockPath), "%s.lock", socketPath);
        unlink(lockPath);
    }
    return 0;
}
