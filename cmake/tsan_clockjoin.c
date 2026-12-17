#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <pthread.h>
#include <time.h>

// Qt 6.10+ uses pthread_clockjoin_np, which compiler-rt does not intercept
// (llvm/llvm-project#239326). Route the join through intercepted APIs so TSan
// observes thread teardown even when glibc immediately reuses a pthread_t.
extern int __interceptor_pthread_clockjoin_np(pthread_t, void **, clockid_t,
                                             const struct timespec *)
    __attribute__((weak));

int pthread_clockjoin_np(pthread_t thread, void **result, clockid_t clock,
                         const struct timespec *deadline) {
  if (__interceptor_pthread_clockjoin_np) {
    return __interceptor_pthread_clockjoin_np(thread, result, clock, deadline);
  }
  if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC) {
    return EINVAL;
  }
  if (!deadline) {
    return pthread_join(thread, result);
  }
  if (clock == CLOCK_REALTIME) {
    return pthread_timedjoin_np(thread, result, deadline);
  }
  if (deadline->tv_nsec < 0 || deadline->tv_nsec >= 1000000000L) {
    return EINVAL;
  }

  // pthread_timedjoin_np takes a realtime deadline. Poll in short intervals
  // for Qt's monotonic deadlines so wall-clock changes cannot skew the wait.
  for (;;) {
    const int status = pthread_tryjoin_np(thread, result);
    if (status != EBUSY) {
      return status;
    }
    struct timespec wake;
    if (clock_gettime(clock, &wake) != 0) {
      return errno;
    }
    if (wake.tv_sec > deadline->tv_sec ||
        (wake.tv_sec == deadline->tv_sec && wake.tv_nsec >= deadline->tv_nsec)) {
      return ETIMEDOUT;
    }
    wake.tv_nsec += 1000000L;
    if (wake.tv_nsec >= 1000000000L) {
      ++wake.tv_sec;
      wake.tv_nsec -= 1000000000L;
    }
    if (wake.tv_sec > deadline->tv_sec ||
        (wake.tv_sec == deadline->tv_sec && wake.tv_nsec > deadline->tv_nsec)) {
      wake = *deadline;
    }
    const int sleep_status = clock_nanosleep(clock, TIMER_ABSTIME, &wake, 0);
    if (sleep_status != 0 && sleep_status != EINTR) {
      return sleep_status;
    }
  }
}
