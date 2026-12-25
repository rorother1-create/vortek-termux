/*
 * Client <-> mock-server smoke test (no Vulkan driver needed).
 *
 * Forks a tiny fake Vortek server on a unix socket, lets the real client code
 * (src/client_main.c + src/ring_buffer.c) connect, receive the shared-memory ring fds
 * and push a message through the server ring. Verifies:
 *   - $VORTEK_SERVER_PATH override
 *   - CREATE_CONTEXT handshake + SCM_RIGHTS fd passing
 *   - ring buffer mmap layout and write path
 *
 * Built and run by Meson:  meson test -C build handshake
 */
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <fcntl.h>
#include <errno.h>

#include "vortek.h"

#define TEST_REQUEST 0x1234
#define RING_DATA_OFFSET 24   /* offsetof(Offsets, buffer): 5 x u32 + padding to 8 */

static int makeShm(size_t size) {
    int fd = -1;
#ifdef SYS_memfd_create
    fd = syscall(SYS_memfd_create, "vortek-test", 0);
#endif
    if (fd < 0) {   /* older Android kernels/APIs: unlinked temp file */
        char path[] = "/tmp/vortek-shm-XXXXXX";
        const char* tmp = getenv("TMPDIR");
        char buf[256];
        if (tmp) { snprintf(buf, sizeof(buf), "%s/vortek-shm-XXXXXX", tmp); fd = mkstemp(buf); if (fd >= 0) unlink(buf); }
        else { fd = mkstemp(path); if (fd >= 0) unlink(path); }
    }
    if (fd >= 0 && ftruncate(fd, size) < 0) { close(fd); return -1; }
    return fd;
}

static int runServer(int listenFd) {
    int conn = accept(listenFd, NULL, NULL);
    if (conn < 0) return 1;

    char header[HEADER_SIZE];
    if (sock_read(conn, header, HEADER_SIZE) != HEADER_SIZE) return 2;
    if (*(int*)header != REQUEST_CODE_CREATE_CONTEXT) return 3;

    int fds[2 + RING_POOL_ARRAY_LEN];
    fds[0] = makeShm(RingBuffer_getSHMemSize(SERVER_RING_BUFFER_SIZE));
    fds[1] = makeShm(RingBuffer_getSHMemSize(CLIENT_RING_BUFFER_SIZE));
    for (int i = 0; i < RING_POOL_ARRAY_LEN; i++) fds[2+i] = makeShm(RingBuffer_getSHMemSize(RING_POOL_BUFFER_SIZE));
    for (int i = 0; i < 2 + RING_POOL_ARRAY_LEN; i++) if (fds[i] < 0) return 4;
    if (send_fds(conn, fds, 2 + RING_POOL_ARRAY_LEN, NULL, 0) < 0) return 5;

    /* watch the server ring's tail until the client's message lands */
    volatile uint32_t* tail = NULL;
    char* base = mmap(NULL, RingBuffer_getSHMemSize(SERVER_RING_BUFFER_SIZE), PROT_READ | PROT_WRITE, MAP_SHARED, fds[0], 0);
    if (base == MAP_FAILED) return 6;
    tail = (volatile uint32_t*)(base + 4);

    for (int i = 0; i < 5000 && *tail < HEADER_SIZE + 5; i++) usleep(1000);
    if (*tail != HEADER_SIZE + 5) return 7;
    if (*(int*)(base + RING_DATA_OFFSET) != TEST_REQUEST) return 8;
    if (*(int*)(base + RING_DATA_OFFSET + 4) != 5) return 9;
    if (memcmp(base + RING_DATA_OFFSET + HEADER_SIZE, "hello", 5) != 0) return 10;
    return 0;
}

int main(void) {
    char path[108];
    const char* tmpDir = getenv("TMPDIR");
    snprintf(path, sizeof(path), "%s/vortek-test-%d.sock", (tmpDir && *tmpDir) ? tmpDir : "/tmp", getpid());
    unlink(path);
    setenv("VORTEK_SERVER_PATH", path, 1);

    int listenFd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    if (bind(listenFd, (struct sockaddr*)&addr, sizeof(addr)) < 0 || listen(listenFd, 1) < 0) { perror("bind/listen"); return 1; }

    pid_t pid = fork();
    if (pid == 0) _exit(runServer(listenFd));

    if (!vortekInitOnce()) { fprintf(stderr, "FAIL: client could not connect/create context\n"); kill(pid, SIGKILL); unlink(path); return 1; }
    if (vt_send(serverRing, TEST_REQUEST, "hello", 5) != 5) { fprintf(stderr, "FAIL: vt_send\n"); unlink(path); return 1; }

    int status = 0;
    waitpid(pid, &status, 0);
    unlink(path);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) { fprintf(stderr, "FAIL: mock server exit code %d\n", WEXITSTATUS(status)); return 1; }
    printf("PASS: handshake, fd passing, ring write\n");
    return 0;
}
