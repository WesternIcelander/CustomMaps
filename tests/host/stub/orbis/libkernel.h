#pragma once
// Host stand-ins for the few libkernel calls the host-tested files use (playcheck.c).
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
typedef pthread_mutex_t OrbisPthreadMutex;
static inline int scePthreadMutexInit(OrbisPthreadMutex *m, const void *attr, const char *name)
{
    (void)attr, (void)name;
    return pthread_mutex_init(m, NULL);
}
static inline int scePthreadMutexLock(OrbisPthreadMutex *m) { return pthread_mutex_lock(m); }
static inline int scePthreadMutexUnlock(OrbisPthreadMutex *m) { return pthread_mutex_unlock(m); }
static inline uint64_t sceKernelGetProcessTime(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}
typedef int OrbisKernelModule;
typedef struct { size_t size; char name[256]; } OrbisKernelModuleInfo; // for custommaps.h's inline custommaps_find
static inline int sceKernelGetModuleInfo(OrbisKernelModule m, OrbisKernelModuleInfo *i) { (void)m, (void)i; return -1; }
static inline int sceKernelDlsym(int32_t m, const char *s, void **a) { (void)m, (void)s, (void)a; return -1; }
