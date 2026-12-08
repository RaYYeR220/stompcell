#ifndef STOMPCELL_RT_H
#define STOMPCELL_RT_H

#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "sc_shm.h"

/* The spine's side of the cell protocol: one fixed-priority channel, the
 * pending receive id of every reply-blocked cell, and the sc_cell_ops the
 * conductor calls. Used only from the spine's real-time thread. */
typedef struct {
  int chid;
  name_attach_t *att;
  sc_shm *shm;
  sc_conductor *cond;
  uint64_t period;
  int waiting;                     /* stage the conductor is waiting for, or -1 */
  rcvid_t pending[SC_N_STAGES];    /* reply-blocked cell, ready for a block */
  int has_pending[SC_N_STAGES];
  int dispatched[SC_N_STAGES];     /* got this block */
  uint64_t done[SC_N_STAGES];      /* last block it finished */
  int scoid[SC_N_STAGES];
  int pid[SC_N_STAGES];
  int dead[SC_N_STAGES];
  uint64_t t0_ns;                  /* start of the current block, for event times */
  uint64_t t_dispatch[SC_N_STAGES]; /* when the cell got its block */
  uint64_t rtt_ns[SC_N_STAGES];     /* this block's round trip, 0 if none */
  uint64_t kills[SC_N_STAGES];      /* hung cells actually killed */
} sc_rt;

int sc_rt_init(sc_rt *rt, sc_shm *shm, sc_conductor *cond);
/* Handle queued messages and pulses without blocking (new cells, deaths). */
void sc_rt_drain(sc_rt *rt);
/* Block until every stage has a connected cell or the timeout passes. */
int sc_rt_wait_all_ready(sc_rt *rt, uint64_t timeout_ns);
void sc_rt_shutdown(sc_rt *rt);
extern const sc_cell_ops sc_rt_ops;

uint64_t sc_now_ns(void);

#endif
