#include <sys/socket.h>
#include <sys/un.h>
#include <errno.h>
#include <sys/mman.h>
#include <pthread.h>
#include <limits.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "vortek.h"

int serverFd = -1;
static int lastConnectErrno = 0;
uint16_t maxClientRequestId = 1;
MemoryPool globalMemoryPool = {0};
RingBuffer* serverRing = NULL;
RingBuffer* clientRing = NULL;
RingBufferPool globalRingPool[RING_POOL_ARRAY_LEN] = {0};

// Resolve the server socket path: $VORTEK_SERVER_PATH wins, otherwise $TMPDIR/.vortek/V0.
static const char* vortekServerPath(char* buf, size_t size) {
    const char* env = getenv("VORTEK_SERVER_PATH");
    if (env && *env) return env;
    const char* tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = VORTEK_TMPDIR_DEFAULT;
    snprintf(buf, size, "%s/.vortek/V0", tmp);
    return buf;
}

static int vortekServerConnect() {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct sockaddr_un server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sun_family = AF_LOCAL;

    char pathBuf[sizeof(server_addr.sun_path)];
    strncpy(server_addr.sun_path, vortekServerPath(pathBuf, sizeof(pathBuf)), sizeof(server_addr.sun_path) - 1);

    int res;
    do {
        res = 0;
        if (connect(fd, (struct sockaddr*)&server_addr, sizeof(struct sockaddr_un)) < 0) res = -errno;
    }
    while (res == -EINTR);

    if (res < 0) {
        lastConnectErrno = -res;
        close(fd);
        return -1;
    }

    return fd;
}

/*
 * Auto-start of vortek-server.
 *
 * When the app first uses Vortek and nothing is listening, start the server ourselves (once per process),
 * wait for its socket and connect. The server is detached (own session, double fork, no inherited fds) so it
 * outlives this app, logs to <socket dir>/server.log, takes a single-instance lock (concurrent apps cannot start two)
 * and exits by itself after VORTEK_AUTOSTART_IDLE seconds (default 60) without clients.
 *
 * Environment:  VORTEK_NO_AUTOSTART=1         never start the server
 *               VORTEK_SERVER_BIN=<path>      server executable (default $PREFIX/bin/vortek-server, then $PATH)
 *               VORTEK_SERVER_ARGS="..."      extra server options (space separated)
 *               VORTEK_AUTOSTART_IDLE=<sec>   idle exit time, 0 = never (default 60)
 *               VORTEK_AUTOSTART_TIMEOUT_MS   how long to wait for the socket (default 8000)
 *
 * Termux's NDK sysroot has no <spawn.h>, and this code runs inside arbitrary multi-threaded apps, so it uses
 * fork+exec and only async-signal-safe calls between fork() and execv(); everything else is prepared beforehand.
 */
static bool envFlagSet(const char* name) {
    const char* value = getenv(name);
    return value && *value && strcmp(value, "0") != 0;
}

static int envInt(const char* name, int defaultValue) {
    const char* value = getenv(name);
    return (value && *value) ? atoi(value) : defaultValue;
}

static bool isExecutableFile(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) && access(path, X_OK) == 0;
}

static bool findExecutable(const char* name, char* out, size_t outSize) {
    if (strchr(name, '/')) {
        if (!isExecutableFile(name)) return false;
        snprintf(out, outSize, "%s", name);
        return true;
    }

    const char* path = getenv("PATH");
    if (!path) return false;

    char* copy = strdup(path);
    bool found = false;
    char* save = NULL;
    for (char* dir = strtok_r(copy, ":", &save); dir && !found; dir = strtok_r(NULL, ":", &save)) {
        snprintf(out, outSize, "%s/%s", dir, name);
        found = isExecutableFile(out);
    }
    free(copy);
    return found;
}

static void makeDirectories(const char* path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0700);
            *p = '/';
        }
    }
    mkdir(tmp, 0700);
}

static bool startServer(const char* socketPath) {
    if (envFlagSet("VORTEK_NO_AUTOSTART")) return false;

    char binPath[PATH_MAX];
    const char* configuredBin = getenv("VORTEK_SERVER_BIN");
    bool haveBin;
    if (configuredBin && *configuredBin) haveBin = findExecutable(configuredBin, binPath, sizeof(binPath));
    else haveBin = findExecutable(VORTEK_PREFIX "/bin/vortek-server", binPath, sizeof(binPath)) ||
                   findExecutable("vortek-server", binPath, sizeof(binPath));
    if (!haveBin) {
        println("vortek: cannot auto-start the server: vortek-server not found (set VORTEK_SERVER_BIN)");
        return false;
    }

    char socketDir[PATH_MAX], logPath[PATH_MAX + 16];
    snprintf(socketDir, sizeof(socketDir), "%s", socketPath);
    char* lastSlash = strrchr(socketDir, '/');
    if (lastSlash && lastSlash != socketDir) *lastSlash = 0;
    makeDirectories(socketDir);
    snprintf(logPath, sizeof(logPath), "%s/server.log", socketDir);

    char* argv[48];
    int argc = 0;
    char idleStr[16];
    argv[argc++] = binPath;
    argv[argc++] = "--socket";
    argv[argc++] = (char*)socketPath;
    int idle = envInt("VORTEK_AUTOSTART_IDLE", 60);
    if (idle > 0) {
        snprintf(idleStr, sizeof(idleStr), "%d", idle);
        argv[argc++] = "--idle-exit";
        argv[argc++] = idleStr;
    }

    char* extraArgs = NULL;
    const char* extra = getenv("VORTEK_SERVER_ARGS");
    if (extra && *extra) {
        extraArgs = strdup(extra);
        char* save = NULL;
        for (char* tok = strtok_r(extraArgs, " \t\n", &save); tok && argc < (int)ARRAY_SIZE(argv) - 1; tok = strtok_r(NULL, " \t\n", &save)) {
            argv[argc++] = tok;
        }
    }
    argv[argc] = NULL;

    bool started = false;
    pid_t pid = fork();
    if (pid == 0) {
        pid_t pid2 = fork();
        if (pid2 != 0) _exit(pid2 < 0 ? 1 : 0);   // intermediate process: exit at once so the server is reparented (no zombie)

        // detached server process
        setsid();
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);

        int devNull = open("/dev/null", O_RDWR);
        int logFd = open(logPath, O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (devNull >= 0) dup2(devNull, 0);
        if (logFd >= 0) { dup2(logFd, 1); dup2(logFd, 2); }
        else if (devNull >= 0) { dup2(devNull, 1); dup2(devNull, 2); }
        for (int fd = 3; fd < 1024; fd++) close(fd);   // do not keep the app's sockets/files alive

        execv(binPath, argv);
        _exit(127);
    }
    else if (pid > 0) {
        int status;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR);
        started = true;
    }

    free(extraArgs);
    return started;
}

static int vortekConnectOrStartServer() {
    int fd = vortekServerConnect();
    if (fd >= 0) return fd;

    static bool autostartAttempted = false;   // never more than one start attempt per process
    if (autostartAttempted || (lastConnectErrno != ENOENT && lastConnectErrno != ECONNREFUSED)) return -1;
    autostartAttempted = true;

    char pathBuf[sizeof(((struct sockaddr_un*)0)->sun_path)];
    const char* socketPath = vortekServerPath(pathBuf, sizeof(pathBuf));
    if (!startServer(socketPath)) return -1;

    int timeoutMs = envInt("VORTEK_AUTOSTART_TIMEOUT_MS", 8000);
    for (int waited = 0; waited < timeoutMs; waited += 25) {
        struct timespec pause = {.tv_sec = 0, .tv_nsec = 25 * 1000 * 1000};
        nanosleep(&pause, NULL);
        fd = vortekServerConnect();
        if (fd >= 0) return fd;
    }
    println("vortek: auto-started server did not come up within %d ms (see server.log next to %s)", timeoutMs, socketPath);

    return -1;
}

static bool createVkContext() {
    char header[HEADER_SIZE];
    *(int*)(header + 0) = REQUEST_CODE_CREATE_CONTEXT;
    *(int*)(header + 4) = 0;

    int res = write(serverFd, header, HEADER_SIZE);
    if (res < 0) return false;

    int shmFds[2 + RING_POOL_ARRAY_LEN];
    int numFds = 0;
    recv_fds(serverFd, shmFds, &numFds, NULL, 0);
    if (numFds != ARRAY_SIZE(shmFds)) return false;

    serverRing = RingBuffer_create(shmFds[0], SERVER_RING_BUFFER_SIZE);
    if (!serverRing) return false;

    clientRing = RingBuffer_create(shmFds[1], CLIENT_RING_BUFFER_SIZE);
    if (!clientRing) return false;

    for (int i = 0; i < RING_POOL_ARRAY_LEN; i++) {
        globalRingPool[i].ring = RingBuffer_create(shmFds[2+i], RING_POOL_BUFFER_SIZE);
        if (!globalRingPool[i].ring) return false;
        globalRingPool[i].ring->useSemaphores = true;
        globalRingPool[i].acquired = false;
    }

    for (int i = 0; i < ARRAY_SIZE(shmFds); i++) close(shmFds[i]);

    mp_init(&globalMemoryPool, MEMORY_POOL_MAX_SIZE);
    return true;
}

static void releaseRings() {
    if (serverRing) RingBuffer_free(serverRing);
    if (clientRing) RingBuffer_free(clientRing);
    serverRing = NULL;
    clientRing = NULL;

    for (int i = 0; i < RING_POOL_ARRAY_LEN; i++) {
        if (globalRingPool[i].ring) RingBuffer_free(globalRingPool[i].ring);
        globalRingPool[i].ring = NULL;
    }
}

static void terminationCallback() {
    CLOSEFD(serverFd);
    releaseRings();

    mp_free(&globalMemoryPool);
    MEMFREE(globalMemoryPool.data);
}

bool vortekInitOnce() {
    static pthread_mutex_t initLock = PTHREAD_MUTEX_INITIALIZER;
    static bool exitHandlerRegistered = false;

    pthread_mutex_lock(&initLock);
    if (serverFd == -1) {
        // A second attempt covers a server that was just shutting down (idle exit) when we connected to it.
        for (int attempt = 0; attempt < 2 && serverFd == -1; attempt++) {
            int fd = vortekConnectOrStartServer();
            if (fd < 0) break;

            serverFd = fd;
            if (!createVkContext()) {
                close(serverFd);
                serverFd = -1;
                releaseRings();
            }
        }

        if (!exitHandlerRegistered) {
            atexit(terminationCallback);
            exitHandlerRegistered = true;
        }
#if DEBUG_MODE
        if (serverFd > 0) println("vortek: connected serverFd=%d pid=%d\n", serverFd, getpid());
#endif
    }

    bool connected = serverFd > 0;
    pthread_mutex_unlock(&initLock);
    return connected;
}
