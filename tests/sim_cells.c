#include "sim_cells.h"

#include <math.h>
#include <string.h>

void sim_init(sim_cells *s) { memset(s, 0, sizeof(*s)); }

void sim_schedule(sim_cells *s, int stage, uint64_t from, uint64_t to, sc_result r) {
  int k = s->nruns[stage];
  if (k >= SIM_MAX_RUNS) return;
  s->runs[stage][k].from = from;
  s->runs[stage][k].to = to;
  s->runs[stage][k].r = r;
  s->nruns[stage] = k + 1;
}

void sim_revive(sim_cells *s, int stage) { s->killed[stage] = 0; }

static sc_result scheduled(const sim_cells *s, int stage, uint64_t p) {
  for (int k = s->nruns[stage] - 1; k >= 0; k--) {
    const sim_run *r = &s->runs[stage][k];
    if (p >= r->from && p <= r->to) return r->r;
  }
  return SC_RES_OK;
}

float sim_cell_sample(float x, uint64_t period, int i) {
  const double t = (double)(period * SC_BLOCK + (uint64_t)i) / SC_RATE;
  return 0.9f * x + 0.01f * (float)sin(2.0 * M_PI * 440.0 * t);
}

void sim_fallback(void *ctx, const float *in, float *out, int n) {
  (void)ctx;
  for (int i = 0; i < n; i++) out[i] = 0.9f * in[i];
}

static void sim_start(void *ctx, int stage, const float *in, int n, uint64_t period) {
  sim_cells *s = ctx;
  s->starts[stage]++;
  s->period = period;
  s->n = n;
  memcpy(s->in[stage], in, (size_t)n * sizeof(float));
}

static sc_result sim_wait(void *ctx, int stage, float *out, int n, uint64_t deadline_ns) {
  (void)deadline_ns;
  sim_cells *s = ctx;
  if (s->killed[stage]) return SC_RES_DEAD;
  sc_result r = scheduled(s, stage, s->period);
  if (r == SC_RES_LATE || r == SC_RES_DEAD) return r;
  for (int i = 0; i < n; i++) out[i] = sim_cell_sample(s->in[stage][i], s->period, i);
  if (r == SC_RES_GARBAGE) {
    out[n / 3] = NAN;
    out[n / 2] = 1e30f;
  }
  return SC_RES_OK; /* garbage is reported as OK: the conductor must catch it */
}

static void sim_kill(void *ctx, int stage) {
  sim_cells *s = ctx;
  s->killed[stage] = 1;
  s->kills[stage]++;
  s->last_kill_period[stage] = s->period;
}

const sc_cell_ops sim_ops = {sim_start, sim_wait, sim_kill};
