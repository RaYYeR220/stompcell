#include <string.h>

#include "stompcell/conductor.h"

sc_fsm_cfg sc_fsm_cfg_default(void) {
  sc_fsm_cfg c = {
      .max_consecutive_misses = 3,
      .bench_periods = 375,
      .recover_periods = 8,
      .kill_after_benches = 2,
  };
  return c;
}

void sc_fsm_init(sc_fsm *f) {
  memset(f, 0, sizeof(*f));
  f->health = SC_H_LIVE;
  f->g_prev = 1.0f;
}

int sc_fsm_should_dispatch(const sc_fsm *f) {
  return f->health == SC_H_LIVE || f->health == SC_H_RECOVERING;
}

void sc_fsm_gains(const sc_fsm *f, sc_result r, const sc_fsm_cfg *cfg, float *g0, float *g1) {
  if (r != SC_RES_OK) {
    *g0 = *g1 = 0.0f; /* the fallback takes this block */
    return;
  }
  if (f->health == SC_H_RECOVERING) {
    const float R = (float)(cfg->recover_periods ? cfg->recover_periods : 1);
    *g0 = (float)f->recover_pos / R;
    *g1 = (float)(f->recover_pos + 1) / R;
    if (*g1 > 1.0f) *g1 = 1.0f;
    return;
  }
  /* LIVE: rejoin within one block after a single miss */
  *g0 = f->g_prev;
  *g1 = 1.0f;
}

static void bench(sc_fsm *f, const sc_fsm_cfg *cfg) {
  f->health = SC_H_BENCHED;
  f->bench_left = cfg->bench_periods;
  f->misses = 0;
  f->benches++;
  f->n_benches++;
}

int sc_fsm_step(sc_fsm *f, sc_result r, const sc_fsm_cfg *cfg) {
  float g0, g1;
  sc_fsm_gains(f, r, cfg, &g0, &g1);
  f->g_prev = g1;
  int kill = 0;

  switch (r) {
    case SC_RES_OK: f->n_ok++; break;
    case SC_RES_LATE: f->n_late++; break;
    case SC_RES_DEAD: f->n_dead++; break;
    case SC_RES_GARBAGE: f->n_garbage++; break;
    case SC_RES_SKIPPED: f->n_skipped++; break;
  }

  if (r == SC_RES_DEAD) {
    f->health = SC_H_DOWN;
    f->misses = 0;
    f->g_prev = 0.0f;
    return 0;
  }

  switch (f->health) {
    case SC_H_LIVE:
      if (r == SC_RES_OK) {
        f->misses = 0;
      } else if (r == SC_RES_LATE || r == SC_RES_GARBAGE) {
        if (++f->misses >= cfg->max_consecutive_misses) bench(f, cfg);
      }
      break;
    case SC_H_RECOVERING:
      if (r == SC_RES_OK) {
        if (++f->recover_pos >= cfg->recover_periods) {
          f->health = SC_H_LIVE;
          f->recover_pos = 0;
          f->benches = 0;
          f->n_recoveries++;
          f->g_prev = 1.0f;
        }
      } else if (r == SC_RES_LATE || r == SC_RES_GARBAGE) {
        bench(f, cfg);
      }
      break;
    case SC_H_BENCHED:
      if (f->bench_left > 0) f->bench_left--;
      if (f->bench_left == 0) {
        f->health = SC_H_RECOVERING;
        f->recover_pos = 0;
      }
      break;
    case SC_H_DOWN:
      break;
  }

  if (f->health == SC_H_BENCHED && f->benches >= cfg->kill_after_benches &&
      f->bench_left == cfg->bench_periods) {
    kill = 1; /* just benched again without ever recovering: treat as hung */
    f->n_kills++;
  }
  return kill;
}

void sc_fsm_on_reconnect(sc_fsm *f) {
  if (f->health != SC_H_DOWN) return;
  f->health = SC_H_RECOVERING;
  f->recover_pos = 0;
  f->misses = 0;
  f->benches = 0;
  f->g_prev = 0.0f;
}

const char *sc_health_name(sc_health h) {
  switch (h) {
    case SC_H_LIVE: return "live";
    case SC_H_BENCHED: return "benched";
    case SC_H_DOWN: return "down";
    case SC_H_RECOVERING: return "recovering";
  }
  return "?";
}

const char *sc_result_name(sc_result r) {
  switch (r) {
    case SC_RES_OK: return "ok";
    case SC_RES_LATE: return "late";
    case SC_RES_DEAD: return "dead";
    case SC_RES_GARBAGE: return "garbage";
    case SC_RES_SKIPPED: return "skipped";
  }
  return "?";
}
