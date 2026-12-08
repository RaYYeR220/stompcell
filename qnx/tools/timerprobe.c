/* sc-timerprobe: how precisely does this QNX target wake us up?
 *
 * Measures, for each method, how late a 1333 us periodic wake-up and a
 * 100 us receive timeout actually fire (our own threads' view; percentiles
 * over N samples). Used to choose the spine's block clock.
 *
 *   sc-timerprobe [samples] [cpu]
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <time.h>

#define PERIOD_NS 1333333ull

static uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int cmp(const void *a, const void *b) {
  uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
  return x < y ? -1 : x > y;
}

static void report(const char *name, uint64_t *v, int n) {
  qsort(v, (size_t)n, sizeof(v[0]), cmp);
  printf("%-34s late us: p50 %6.1f  p90 %6.1f  p99 %6.1f  max %7.1f\n", name, v[n / 2] / 1e3,
         v[n * 9 / 10] / 1e3, v[n * 99 / 100] / 1e3, v[n - 1] / 1e3);
}

static void probe_nanosleep(uint64_t *v, int n, int flags) {
  uint64_t t = now_ns() + 2000000ull;
  for (int i = 0; i < n; i++, t += PERIOD_NS) {
    struct timespec ts = {(time_t)(t / 1000000000ull), (long)(t % 1000000000ull)};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME | flags, &ts, NULL);
    uint64_t w = now_ns();
    v[i] = w > t ? w - t : 0;
  }
}

static int probe_timer(uint64_t *v, int n, int flags) {
  int chid = ChannelCreate(_NTO_CHF_PRIVATE);
  int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
  struct sigevent ev;
  SIGEV_PULSE_INIT(&ev, coid, 60, 1, 0);
  timer_t tid;
  if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) return -1;
  uint64_t t = now_ns() + 2000000ull;
  struct itimerspec it = {{0, (long)PERIOD_NS}, {(time_t)(t / 1000000000ull), (long)(t % 1000000000ull)}};
  if (timer_settime(tid, TIMER_ABSTIME | flags, &it, NULL) == -1) {
    perror("timer_settime");
    return -1;
  }
  struct _pulse p;
  for (int i = 0; i < n; i++, t += PERIOD_NS) {
    uint64_t guard = 50000000ull; /* never block more than 50 ms */
    TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &guard, NULL);
    if (MsgReceivePulse(chid, &p, sizeof(p), NULL) == -1) {
      printf("  (timer pulse never came: %s)\n", strerror(errno));
      timer_delete(tid);
      return -1;
    }
    uint64_t w = now_ns();
    v[i] = w > t ? w - t : 0;
  }
  timer_delete(tid);
  ConnectDetach(coid);
  ChannelDestroy(chid);
  return 0;
}

static void probe_timeout(uint64_t *v, int n, int flags) {
  int chid = ChannelCreate(_NTO_CHF_PRIVATE);
  for (int i = 0; i < n; i++) {
    uint64_t rel = 100000ull, t = now_ns();
    if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE | flags, NULL, &rel, NULL) == -1) {
      printf("  (TimerTimeout flags 0x%x: %s)\n", flags, strerror(errno));
      v[0] = 0;
      for (int k = 1; k < n; k++) v[k] = 0;
      break;
    }
    MsgReceive(chid, NULL, 0, NULL);
    uint64_t w = now_ns() - t;
    v[i] = w > rel ? w - rel : 0;
  }
  ChannelDestroy(chid);
}

int main(int argc, char **argv) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  int n = argc > 1 ? atoi(argv[1]) : 2000;
  int cpu = argc > 2 ? atoi(argv[2]) : -1;
  if (cpu >= 0) ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)(1u << cpu));
  struct sched_param sp = {.sched_priority = 60};
  pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
  uint64_t *v = calloc((size_t)n, sizeof(uint64_t));
  struct _clockperiod cp;
  ClockPeriod(CLOCK_REALTIME, NULL, &cp, 0);
  printf("clock period %lu ns\n", (unsigned long)cp.nsec);

  probe_nanosleep(v, n, 0);
  report("clock_nanosleep", v, n);
  probe_nanosleep(v, n, TIMER_PRECISE);
  report("clock_nanosleep TIMER_PRECISE", v, n);
  if (probe_timer(v, n, 0) == 0) report("timer pulse", v, n);
  if (probe_timer(v, n, TIMER_PRECISE) == 0) report("timer pulse TIMER_PRECISE", v, n);
  uint64_t zero = 0;
  if (procmgr_timer_tolerance(0, &zero, NULL) == -1) perror("procmgr_timer_tolerance");
  probe_nanosleep(v, n, 0);
  report("clock_nanosleep, tolerance 0", v, n);
  if (probe_timer(v, n, 0) == 0) report("timer pulse, tolerance 0", v, n);
  probe_timeout(v, n, 0);
  report("TimerTimeout 100us, tolerance 0", v, n);
  probe_timeout(v, n, TIMER_PRECISE);
  report("TimerTimeout 100us TIMER_PRECISE", v, n);
  return 0;
}
