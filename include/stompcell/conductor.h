#ifndef STOMPCELL_CONDUCTOR_H
#define STOMPCELL_CONDUCTOR_H

/* The conductor runs one block through the chain of stages. Each stage has a
 * cell (its own process on QNX; anything behind sc_cell_ops) and a fallback
 * that runs inside the caller on the same input every block, so it is warm
 * when the cell misses. A per-stage health state machine decides whether
 * the cell is asked at all, and how its output is mixed with the fallback. */

#include <stdint.h>

#include "sc_types.h"

#define SC_MAX_STAGES 8
#define SC_GARBAGE_LIMIT 4.0f

typedef enum {
  SC_RES_OK = 0,   /* cell delivered a sane block in time */
  SC_RES_LATE,     /* missed its deadline */
  SC_RES_DEAD,     /* cell process is not connected */
  SC_RES_GARBAGE,  /* delivered non-finite or out-of-range samples */
  SC_RES_SKIPPED   /* not asked this block (benched or down) */
} sc_result;

typedef enum {
  SC_H_LIVE = 0,
  SC_H_BENCHED,
  SC_H_DOWN,
  SC_H_RECOVERING
} sc_health;

typedef struct {
  uint32_t max_consecutive_misses; /* misses in a row before benching (3) */
  uint32_t bench_periods;          /* blocks a benched cell sits out (375 = 0.5 s) */
  uint32_t recover_periods;        /* crossfade length back to the cell (8) */
  uint32_t kill_after_benches;     /* benchings without a full recovery before kill (2) */
} sc_fsm_cfg;

typedef struct {
  sc_health health;
  uint32_t misses;
  uint32_t bench_left;
  uint32_t recover_pos;
  uint32_t benches;
  float g_prev;
  uint64_t n_ok, n_late, n_dead, n_garbage, n_skipped, n_kills, n_benches, n_recoveries;
} sc_fsm;

sc_fsm_cfg sc_fsm_cfg_default(void);
void sc_fsm_init(sc_fsm *f);
int sc_fsm_should_dispatch(const sc_fsm *f);
/* Mix gains for this block (cell weight at first and last sample), given the
 * result. Call before sc_fsm_step. */
void sc_fsm_gains(const sc_fsm *f, sc_result r, const sc_fsm_cfg *cfg, float *g0, float *g1);
/* Advance one block. Returns 1 when the caller must kill the cell. */
int sc_fsm_step(sc_fsm *f, sc_result r, const sc_fsm_cfg *cfg);
/* The cell process (re)registered: DOWN -> RECOVERING. */
void sc_fsm_on_reconnect(sc_fsm *f);
const char *sc_health_name(sc_health h);
const char *sc_result_name(sc_result r);

/* ---- cells -------------------------------------------------------------- */
typedef struct {
  /* Hand the cell its input for this block (non-blocking). */
  void (*start)(void *ctx, int stage, const float *in, int n, uint64_t period);
  /* Collect its output; return OK, LATE (deadline passed) or DEAD. */
  sc_result (*wait)(void *ctx, int stage, float *out, int n, uint64_t deadline_ns);
  /* Kill a hung cell (its supervisor restarts it). */
  void (*kill)(void *ctx, int stage);
} sc_cell_ops;

typedef void (*sc_fallback_fn)(void *fb_ctx, const float *in, float *out, int n);

/* What plays for a stage whose cell did not deliver. SAME is Stompcell: the
 * warm copy of the same stage. DRY (the stage's input, i.e. a bypass) and
 * MUTE (nothing) exist to measure what the warm copy is worth. The fallbacks
 * run every block in all modes, so timing is identical. */
typedef enum { SC_FB_SAME = 0, SC_FB_DRY, SC_FB_MUTE } sc_fb_mode;
const char *sc_fb_mode_name(sc_fb_mode m);
int sc_fb_mode_parse(const char *s); /* -1 if unknown */

typedef struct {
  uint64_t period;
  sc_result res[SC_MAX_STAGES];
  sc_health health[SC_MAX_STAGES];
  float g1[SC_MAX_STAGES];
} sc_period_report;

typedef struct {
  int n_stages;
  const char *name[SC_MAX_STAGES];
  sc_fallback_fn fallback[SC_MAX_STAGES];
  void *fb_ctx[SC_MAX_STAGES];
  uint64_t budget_ns[SC_MAX_STAGES];
  sc_fsm fsm[SC_MAX_STAGES];
  sc_fsm_cfg cfg;
  sc_fb_mode fb_mode;
  float cell_buf[SC_BLOCK], fb_buf[SC_BLOCK], stage_buf[2][SC_BLOCK];
} sc_conductor;

void sc_conductor_init(sc_conductor *c);
/* Append a stage; returns its index or -1. */
int sc_conductor_add(sc_conductor *c, const char *name, sc_fallback_fn fb, void *fb_ctx, uint64_t budget_ns);
void sc_conductor_cell_connected(sc_conductor *c, int stage);
void sc_conductor_run(sc_conductor *c, const float *in, float *out, int n, uint64_t period,
                      uint64_t period_start_ns, const sc_cell_ops *ops, void *ctx,
                      sc_period_report *rep);

#endif
