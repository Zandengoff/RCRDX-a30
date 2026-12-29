/* switch.h -- the small part of android32's libnx types that the copied
 * JNI/game sources use.  This is a Linux host: these are pthreads. */
#ifndef A30_SWITCH_COMPAT_H
#define A30_SWITCH_COMPAT_H
#include <pthread.h>
#include <stdlib.h>
typedef pthread_mutex_t Mutex;
typedef pthread_mutex_t RMutex;
static inline void mutexInit(Mutex *m) { pthread_mutex_init(m, NULL); }
static inline void mutexLock(Mutex *m) { pthread_mutex_lock(m); }
static inline void mutexUnlock(Mutex *m) { pthread_mutex_unlock(m); }
static inline void rmutexInit(RMutex *m) {
  pthread_mutexattr_t a;
  pthread_mutexattr_init(&a);
  pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(m, &a);
  pthread_mutexattr_destroy(&a);
}
static inline void rmutexLock(RMutex *m) { pthread_mutex_lock(m); }
static inline void rmutexUnlock(RMutex *m) { pthread_mutex_unlock(m); }
#define svcBreak(...) abort()
#endif
