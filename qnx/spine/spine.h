#ifndef STOMPCELL_SPINE_H
#define STOMPCELL_SPINE_H

#include <stdio.h>

#include "rt.h"

typedef struct {
  sc_shm *shm;
  sc_chain *chain;
  sc_rt rt;
  sc_health prev_health[SC_N_STAGES];
  float in_rms_last;
  uint64_t wake_ns;
  uint32_t preset_gen; /* last preset generation applied to the fallbacks */
  FILE *trace_f;
} sc_spine;

/* Telemetry for one block: trace ring, events on health changes, FSM copy. */
void sc_spine_record(sc_spine *s, uint64_t p, uint64_t t0, const sc_period_report *rep,
                     const float *out, int n, uint64_t spine_ns);

/* Live audio through io-snd (live.c). */
int sc_spine_live(sc_spine *s, const char *device);

#endif
