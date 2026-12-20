#ifndef VORTEK_SHARED_MEMORY_H
#define VORTEK_SHARED_MEMORY_H

#include <stdint.h>
#include <sys/mman.h>

/* Shared memory for the ring buffers; implemented with memfd in termux_shm.c */
extern int ashmemCreateRegion(const char* name, int64_t size);
extern int createMemoryFd(const char* name, int64_t size);

#endif
