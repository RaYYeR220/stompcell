#ifndef STOMPCELL_SIM_CELLS_H
#define STOMPCELL_SIM_CELLS_H

/* Simulated cells for conductor tests: each cell computes 0.9*x plus a small
 * 440 Hz tone (so cell and fallback differ measurably) and follows a fault
 * schedule. GARBAGE cells return OK with NaN/huge samples, as a broken cell
 * would. Killing a cell makes it DEAD until the test reconnects it. */

#include <stdint.h>

#include "stompcell/conductor.h"

#define SIM_MAX_RUNS 64

typedef struct {
  uint64_t from, to; /* inclusive period range */
  sc_result r;
} sim_run;

typedef struct {
  sim_run runs[SC_MAX_STAGES][SIM_MAX_RUNS];
  int nruns[SC_MAX_STAGES];
  int killed[SC_MAX_STAGES];
  uint64_t starts[SC_MAX_STAGES];
  uint64_t kills[SC_MAX_STAGES];
  uint64_t last_kill_period[SC_MAX_STAGES];
  uint64_t period;
  float in[SC_MAX_STAGES][SC_BLOCK];
  int n;
} sim_cells;

void sim_init(sim_cells *s);
void sim_schedule(sim_cells *s, int stage, uint64_t from, uint64_t to, sc_result r);
void sim_revive(sim_cells *s, int stage); /* clears the killed flag */
extern const sc_cell_ops sim_ops;

/* The functions the cells and fallbacks compute, for building expectations. */
float sim_cell_sample(float x, uint64_t period, int i);
void sim_fallback(void *ctx, const float *in, float *out, int n);

#endif
