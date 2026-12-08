/* stompcell-cell: one effect ("stomp") in its own process.
 *
 *   stompcell-cell <gate|amp|cab|delay|reverb> [--assets DIR]
 *
 * Maps the spine's shared memory, builds its stage at full quality, then
 * loops: send READY/DONE to the spine, stay reply-blocked until the next
 * block arrives, process it, repeat. */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#include "sc_shm.h"
#include "stompcell/chain.h"

static uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* Sporadic scheduling: the cell runs at SC_PRIO_CELL for at most budget_ns in
 * every block period, then drops to SC_PRIO_CELL_EXHAUSTED until its budget is
 * replenished. A cell that hangs cannot starve the cells after it, even on a
 * shared core: the kernel enforces the budget, not our code. */
static void set_sporadic(uint64_t budget_ns) {
  struct sched_param sp;
  memset(&sp, 0, sizeof(sp));
  sp.sched_priority = SC_PRIO_CELL;
  sp.sched_ss_low_priority = SC_PRIO_CELL_EXHAUSTED;
  sp.sched_ss_max_repl = 8;
  sp.sched_ss_repl_period.tv_sec = 0;
  sp.sched_ss_repl_period.tv_nsec = (long)SC_PERIOD_NS;
  sp.sched_ss_init_budget.tv_sec = 0;
  sp.sched_ss_init_budget.tv_nsec = (long)budget_ns;
  if (pthread_setschedparam(pthread_self(), SCHED_SPORADIC, &sp) != 0) {
    struct sched_param fp = {.sched_priority = SC_PRIO_CELL};
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &fp);
  }
}

int main(int argc, char **argv) {
  const char *assets = "/data/stompcell/assets";
  if (argc < 2) {
    fprintf(stderr, "usage: stompcell-cell <stage> [--assets DIR]\n");
    return 2;
  }
  int cpu = -1;
  long budget_us = 0;
  for (int i = 2; i + 1 < argc; i++) {
    if (!strcmp(argv[i], "--assets")) assets = argv[++i];
    else if (!strcmp(argv[i], "--cpu")) cpu = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--budget-us")) budget_us = atol(argv[++i]);
  }
  /* Sharing the spine's core turns every block hand-over into a direct
   * context switch: no cross-core wake-up on the path. */
  if (cpu >= 0) ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)(1u << cpu));
  const int kind = sc_stage_kind_from_name(argv[1]);
  if (kind < 0) {
    fprintf(stderr, "stompcell-cell: unknown stage '%s'\n", argv[1]);
    return 2;
  }
  sc_denormals_off();

  sc_shm *shm = NULL;
  for (int tries = 0; tries < 200 && !shm; tries++) {
    shm = sc_shm_open_existing(1);
    if (!shm) usleep(10000);
  }
  if (!shm) {
    if (errno != ENOENT) perror("stompcell-cell: shared memory");
    return 1; /* no spine (shutting down): nothing to do */
  }
  sc_shm_cell *me = &shm->cell[kind];

  sc_preset preset;
  uint32_t gen = 0;
  if (sc_shm_read_preset(shm, &preset, &gen) != 0) sc_preset_defaults(&preset);
  char err[256];
  sc_stage *stage = sc_stage_create(kind, SC_ROLE_CELL, &preset, assets, err, sizeof(err));
  if (!stage) {
    fprintf(stderr, "stompcell-cell %s: %s\n", argv[1], err);
    return 1;
  }

  /* Loading and prewarming happen at the default priority; only the block
   * loop runs at the real-time priority. */
  if (budget_us <= 0) budget_us = (long)(sc_stage_default_budget_ns(kind) / 1000);
  set_sporadic((uint64_t)budget_us * 1000ull * 5 / 4); /* the stage budget plus a quarter */

  int coid = -1;
  for (int tries = 0; tries < 200 && coid < 0; tries++) {
    coid = name_open(SC_RT_NAME, 0);
    if (coid < 0) usleep(10000);
  }
  if (coid < 0) {
    if (errno != ENOENT) perror("stompcell-cell: name_open");
    return 1;
  }

  sc_cell_msg msg = {.type = SC_MSG_READY, .stage = (uint16_t)kind, .pid = getpid(), .period = UINT64_MAX};
  sc_cell_cmd cmd;
  float out[SC_BLOCK];
  for (;;) {
    if (MsgSend(coid, &msg, sizeof(msg), &cmd, sizeof(cmd)) == -1) {
      if (errno == EINTR) continue;
      fprintf(stderr, "stompcell-cell %s: leaving: %s\n", argv[1], strerror(errno));
      return 0; /* the spine went away */
    }
    if (cmd.cmd == SC_CMD_EXIT) return 0;
    if (cmd.cmd != SC_CMD_GO) continue;

    if (cmd.preset_gen != gen) { /* parameters changed between blocks */
      sc_preset p;
      if (sc_shm_read_preset(shm, &p, &gen) == 0) {
        sc_stage_apply(stage, &p);
        preset = p;
      }
    }
    const uint64_t t0 = now_ns();
    switch ((sc_cell_fault)atomic_load_explicit(&me->fault, memory_order_relaxed)) {
      case SC_CF_HANG:
        for (;;) __asm__ volatile("" ::: "memory"); /* spin until killed */
      case SC_CF_CRASH: {
        volatile int *p = NULL;
        *p = 1;
        break;
      }
      case SC_CF_LATE: {
        struct timespec ts = {0, 3000000};
        nanosleep(&ts, NULL);
        break;
      }
      default: break;
    }
    sc_stage_process(stage, me->in, out, SC_BLOCK);
    if (atomic_load_explicit(&me->fault, memory_order_relaxed) == SC_CF_GARBAGE) {
      out[SC_BLOCK / 3] = __builtin_nanf("");
      out[SC_BLOCK / 2] = 1e30f;
    }
    memcpy(me->out, out, sizeof(out));
    const uint64_t dt = now_ns() - t0;
    atomic_store_explicit(&me->last_ns, dt, memory_order_relaxed);
    if (dt > atomic_load_explicit(&me->max_ns, memory_order_relaxed))
      atomic_store_explicit(&me->max_ns, dt, memory_order_relaxed);

    msg.type = SC_MSG_DONE;
    msg.period = cmd.period;
    msg.proc_ns = dt;
  }
}
