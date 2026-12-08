/* blockpass worker ("cell"): ask the spine for work by sending it a message,
 * stay reply-blocked until the next block arrives, process it, repeat.
 *
 *   qcc -Vgcc_ntox86_64 -O2 -o bp-cell cell.c
 *   ./bp-cell [--hang-after N] [--sporadic budget_us]
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <unistd.h>

#include "blockpass.h"

int main(int argc, char **argv) {
  long hang_after = -1, budget_us = 0;
  for (int i = 1; i + 1 < argc; i++) {
    if (!strcmp(argv[i], "--hang-after")) hang_after = atol(argv[++i]);
    else if (!strcmp(argv[i], "--sporadic")) budget_us = atol(argv[++i]);
  }

  struct sched_param sp;
  memset(&sp, 0, sizeof(sp));
  sp.sched_priority = 50;
  if (budget_us > 0) {
    /* At priority 50 for at most budget_us per block period, then priority 5
     * until the budget is replenished: a runaway worker cannot starve others. */
    sp.sched_ss_low_priority = 5;
    sp.sched_ss_max_repl = 8;
    sp.sched_ss_repl_period.tv_nsec = (long)BP_PERIOD_NS;
    sp.sched_ss_init_budget.tv_nsec = budget_us * 1000;
    pthread_setschedparam(pthread_self(), SCHED_SPORADIC, &sp);
  } else {
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
  }

  int coid = name_open(BP_NAME, 0);
  if (coid == -1) {
    perror("name_open " BP_NAME " (is bp-spine running?)");
    return 1;
  }
  bp_msg msg = {.type = BP_READY};
  bp_block b;
  for (long n = 0;; n++) {
    if (MsgSend(coid, &msg, sizeof(msg), &b, sizeof(b)) == -1) {
      perror("MsgSend");
      return 1;
    }
    if (n == hang_after) {
      fprintf(stderr, "worker: hanging now\n");
      for (;;) {
      }
    }
    for (int i = 0; i < BP_BLOCK; i++) msg.samples[i] = 0.8f * b.samples[i]; /* the "effect" */
    msg.type = BP_DONE;
    msg.seq = b.seq;
  }
}
