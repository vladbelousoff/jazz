#pragma once

/* A mutex for static variables, initialize it with JZ_MUTEX_INIT */

#if defined(_WIN32)

#include <windows.h>

typedef SRWLOCK jz_mutex;

#define JZ_MUTEX_INIT SRWLOCK_INIT

static inline void
jz_mutex_lock(jz_mutex* mutex)
{
  AcquireSRWLockExclusive(mutex);
}

static inline void
jz_mutex_unlock(jz_mutex* mutex)
{
  ReleaseSRWLockExclusive(mutex);
}

#else

#include <pthread.h>

typedef pthread_mutex_t jz_mutex;

#define JZ_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER

static inline void
jz_mutex_lock(jz_mutex* mutex)
{
  pthread_mutex_lock(mutex);
}

static inline void
jz_mutex_unlock(jz_mutex* mutex)
{
  pthread_mutex_unlock(mutex);
}

#endif
