#ifndef BLOODFLOW_WINDOWS_PTHREAD_H
#define BLOODFLOW_WINDOWS_PTHREAD_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <errno.h>
#include <process.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <windows.h>

#define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT
#define PTHREAD_COND_INITIALIZER CONDITION_VARIABLE_INIT

#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#endif
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 1
#endif

#define BFL_EPOCH_100NS 116444736000000000ll
#define BFL_SECOND_100NS 10000000ll

typedef HANDLE pthread_t;
typedef SRWLOCK pthread_mutex_t;
typedef CONDITION_VARIABLE pthread_cond_t;

typedef struct {
    SRWLOCK lock;
    int32_t writing;
} pthread_rwlock_t;

typedef struct {
    void *(*run)(void *);
    void *arg;
} BflThreadStart;

static inline struct timespec bfl_clock_now(int32_t monotonic) {
    int64_t now = 0;
    if (monotonic) {
        LARGE_INTEGER at, each;
        QueryPerformanceCounter(&at);
        QueryPerformanceFrequency(&each);
        now = at.QuadPart / each.QuadPart * BFL_SECOND_100NS + at.QuadPart % each.QuadPart * BFL_SECOND_100NS / each.QuadPart;
    } else {
        FILETIME at;
        GetSystemTimePreciseAsFileTime(&at);
        now = ((int64_t)at.dwHighDateTime << 32 | at.dwLowDateTime) - BFL_EPOCH_100NS;
    }
    return (struct timespec){ .tv_sec = (time_t)(now / BFL_SECOND_100NS), .tv_nsec = (long)(now % BFL_SECOND_100NS * 100) };
}

static inline int bfl_clock_gettime(int clock, struct timespec *out) {
    *out = bfl_clock_now(clock == CLOCK_MONOTONIC);
    return 0;
}

#define clock_gettime bfl_clock_gettime

static inline unsigned __stdcall bfl_thread_main(void *raw) {
    BflThreadStart start = *(BflThreadStart *)raw;
    free(raw);
    start.run(start.arg);
    return 0;
}

static inline int pthread_create(pthread_t *thread, const void *attr, void *(*run)(void *), void *arg) {
    (void)attr;
    BflThreadStart *start = (BflThreadStart *)malloc(sizeof(*start));
    if (!start) return ENOMEM;
    *start = (BflThreadStart){ run, arg };
    *thread = (HANDLE)_beginthreadex(NULL, 0, bfl_thread_main, start, 0, NULL);
    if (*thread) return 0;
    free(start);
    return EAGAIN;
}

static inline int pthread_detach(pthread_t thread) {
    return CloseHandle(thread) ? 0 : EINVAL;
}

static inline int pthread_join(pthread_t thread, void **out) {
    (void)out;
    if (WaitForSingleObject(thread, INFINITE) != WAIT_OBJECT_0) return EINVAL;
    return pthread_detach(thread);
}

static inline int pthread_mutex_init(pthread_mutex_t *mu, const void *attr) {
    (void)attr;
    InitializeSRWLock(mu);
    return 0;
}

static inline int pthread_mutex_destroy(pthread_mutex_t *mu) {
    (void)mu;
    return 0;
}

static inline int pthread_mutex_lock(pthread_mutex_t *mu) {
    AcquireSRWLockExclusive(mu);
    return 0;
}

static inline int pthread_mutex_unlock(pthread_mutex_t *mu) {
    ReleaseSRWLockExclusive(mu);
    return 0;
}

static inline int pthread_cond_init(pthread_cond_t *cv, const void *attr) {
    (void)attr;
    InitializeConditionVariable(cv);
    return 0;
}

static inline int pthread_cond_destroy(pthread_cond_t *cv) {
    (void)cv;
    return 0;
}

static inline int pthread_cond_signal(pthread_cond_t *cv) {
    WakeConditionVariable(cv);
    return 0;
}

static inline int pthread_cond_broadcast(pthread_cond_t *cv) {
    WakeAllConditionVariable(cv);
    return 0;
}

static inline int pthread_cond_wait(pthread_cond_t *cv, pthread_mutex_t *mu) {
    return SleepConditionVariableSRW(cv, mu, INFINITE, 0) ? 0 : EINVAL;
}

static inline DWORD bfl_ms_until(const struct timespec *at) {
    struct timespec now = bfl_clock_now(0);
    int64_t ns = ((int64_t)at->tv_sec - now.tv_sec) * 1000000000ll + at->tv_nsec - now.tv_nsec;
    if (ns <= 0) return 0;
    int64_t ms = (ns + 999999) / 1000000;
    return ms < INFINITE - 1 ? (DWORD)ms : INFINITE - 1;
}

static inline int pthread_cond_timedwait(pthread_cond_t *cv, pthread_mutex_t *mu, const struct timespec *at) {
    if (SleepConditionVariableSRW(cv, mu, bfl_ms_until(at), 0)) return 0;
    return GetLastError() == ERROR_TIMEOUT ? ETIMEDOUT : EINVAL;
}

static inline int pthread_rwlock_init(pthread_rwlock_t *rw, const void *attr) {
    (void)attr;
    InitializeSRWLock(&rw->lock);
    rw->writing = 0;
    return 0;
}

static inline int pthread_rwlock_destroy(pthread_rwlock_t *rw) {
    (void)rw;
    return 0;
}

static inline int pthread_rwlock_rdlock(pthread_rwlock_t *rw) {
    AcquireSRWLockShared(&rw->lock);
    return 0;
}

static inline int pthread_rwlock_wrlock(pthread_rwlock_t *rw) {
    AcquireSRWLockExclusive(&rw->lock);
    rw->writing = 1;
    return 0;
}

static inline int pthread_rwlock_unlock(pthread_rwlock_t *rw) {
    if (rw->writing) {
        rw->writing = 0;
        ReleaseSRWLockExclusive(&rw->lock);
    } else {
        ReleaseSRWLockShared(&rw->lock);
    }
    return 0;
}

#endif
