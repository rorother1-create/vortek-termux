#include <stdint.h>
#include <unistd.h>
#include <sys/syscall.h>

#include "shared_memory.h"

/*
 * Shared memory for the ring buffers. Plain memfds work for memory shared with another
 * Termux process through SCM_RIGHTS, and need no /dev/ashmem access (blocked for apps on
 * newer Android).
 */

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

static int memfdCreate(const char* name) {
#ifdef __NR_memfd_create
    return (int)syscall(__NR_memfd_create, name, MFD_CLOEXEC);
#else
    (void)name;
    return -1;
#endif
}

int createMemoryFd(const char* name, int64_t size) {
    int fd = memfdCreate(name);
    if (fd < 0) return -1;
    if (ftruncate(fd, size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

int ashmemCreateRegion(const char* name, int64_t size) {
    return createMemoryFd(name, size);
}
