/* blockpass spine: every 1.33 ms, hand a 64-sample block to a worker process
 * by message passing; if the worker misses its deadline or dies, play the
 * block yourself. Prints one line of statistics per second.
 *
 *   qcc -Vgcc_ntox86_64 -O2 -o bp-spine spine.c
 *   ./bp-spine [deadline_us]        (default 300)
 */
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <time.h>

#include "blockpass.h"

static uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int cmp_u32(const void *a, const void *b) {
  const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
  return (x > y) - (x < y);
}

int main(int argc, char **argv) {
  const uint64_t deadline_ns = (argc > 1 ? strtoull(argv[1], NULL, 10) : 300) * 1000ull;

  /* 1. A channel that tells us when a client goes away, and whose receiving
   *    thread keeps its own priority. Register it under a name. */
  int chid = ChannelCreate(_NTO_CHF_DISCONNECT | _NTO_CHF_FIXED_PRIORITY);
  dispatch_t *dpp = dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK);
  name_attach_t *att = name_attach(dpp, BP_NAME, 0);
  if (chid == -1 || !att) {
    perror("channel");
    return 1;
  }
  struct sched_param sp = {.sched_priority = 60};
  pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
  uint64_t zero = 0;
  procmgr_timer_tolerance(0, &zero, NULL); /* don't round our timers to the tick */

  union {
    struct _pulse pulse;
    bp_msg msg;
  } in;
  struct _msg_info info;
  rcvid_t waiting = 0; /* the worker, reply-blocked, ready for a block */
  int worker_scoid = 0;
  float block[BP_BLOCK], out[BP_BLOCK];
  double phase = 0.0;
  uint64_t served = 0, carried = 0, late = 0, deaths = 0, worst_rtt = 0, worst_wake = 0;
  static uint32_t wake_us[750]; /* this second's wake-up delays, for the median */
  uint64_t t0 = now_ns() + 10000000ull;

  for (uint64_t n = 0;; n++, t0 += BP_PERIOD_NS) {
    struct timespec ts = {(time_t)(t0 / 1000000000ull), (long)(t0 % 1000000000ull)};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
    const uint64_t start = now_ns();
    if (start - t0 > worst_wake) worst_wake = start - t0; /* how late the timer woke us */
    wake_us[n % 750] = (uint32_t)((start - t0) / 1000);
    for (int i = 0; i < BP_BLOCK; i++, phase += 2.0 * 3.14159265 * 220.0 / 48000.0)
      block[i] = 0.5f * (float)sin(phase);

    /* 2. Hand the block over: the reply to the worker's last message IS the
     *    next block. No waiting worker, no hand-over. */
    int handed = 0;
    if (waiting) {
      bp_block b = {.seq = n};
      memcpy(b.samples, block, sizeof(block));
      if (MsgReply(waiting, EOK, &b, sizeof(b)) == 0) handed = 1;
      waiting = 0;
    }

    /* 3. Wait for its answer, but never past the deadline. Meanwhile also
     *    notice a worker that connects for the first time or dies. */
    int done = 0;
    while (!done) {
      uint64_t now = now_ns();
      if (now >= start + deadline_ns) break;
      uint64_t left = start + deadline_ns - now;
      TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &left, NULL);
      rcvid_t r = MsgReceive(chid, &in, sizeof(in), &info);
      if (r == -1) break; /* timed out */
      if (r == 0) {
        if (in.pulse.code == _PULSE_CODE_DISCONNECT) { /* the worker died */
          if (in.pulse.scoid == worker_scoid) deaths++, worker_scoid = 0;
          ConnectDetach(in.pulse.scoid);
        }
        continue;
      }
      worker_scoid = info.scoid;
      waiting = r; /* it is reply-blocked now: ready for the next block */
      if (in.msg.type == BP_DONE && handed && in.msg.seq == n) {
        memcpy(out, in.msg.samples, sizeof(out));
        uint64_t rtt = now_ns() - start;
        if (rtt > worst_rtt) worst_rtt = rtt;
        done = 1;
      }
    }

    /* 4. No answer in time: play the block ourselves. */
    if (done) {
      served++;
    } else {
      memcpy(out, block, sizeof(out)); /* the fallback: dry */
      carried++;
      if (handed) late++;
    }

    if (n % 750 == 749) { /* about once a second */
      qsort(wake_us, 750, sizeof(wake_us[0]), cmp_u32);
      printf("served %4llu  carried %4llu  late %3llu  deaths %llu  worst round trip %4llu us  wake-up median %4u us, worst %5llu us\n",
             (unsigned long long)served, (unsigned long long)carried, (unsigned long long)late,
             (unsigned long long)deaths, (unsigned long long)(worst_rtt / 1000), wake_us[375],
             (unsigned long long)(worst_wake / 1000));
      fflush(stdout);
      served = carried = late = worst_rtt = worst_wake = 0;
    }
  }
}
