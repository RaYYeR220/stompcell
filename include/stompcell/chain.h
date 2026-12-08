#ifndef STOMPCELL_CHAIN_H
#define STOMPCELL_CHAIN_H

#include <stddef.h>
#include <stdint.h>

#include "conductor.h"
#include "dsp.h"
#include "preset.h"

/* The five stages of the default chain, in signal order. */
enum { SC_ST_GATE = 0, SC_ST_AMP, SC_ST_CAB, SC_ST_DELAY, SC_ST_REVERB, SC_N_STAGES };

typedef enum { SC_ROLE_CELL = 0, SC_ROLE_FALLBACK } sc_role;

/* One stage, as a cell (full quality, runs in its own process on QNX) or as
 * the fallback the spine keeps warm (amp: A2-Lite of the same capture; cab:
 * the first 192 taps of the same IR; delay/reverb: dry). */
typedef struct sc_stage sc_stage;

sc_stage *sc_stage_create(int kind, sc_role role, const sc_preset *p, const char *assets_dir,
                          char *err, size_t errlen);
void sc_stage_process(sc_stage *s, const float *in, float *out, int n);
/* Same, with the sc_fallback_fn signature (ctx = sc_stage*). */
void sc_stage_fn(void *ctx, const float *in, float *out, int n);
/* Apply parameter changes that do not need new assets (gains, gate, delay,
 * reverb). Not real-time for structural keys; see sc_stage_needs_rebuild. */
void sc_stage_apply(sc_stage *s, const sc_preset *p);
int sc_stage_needs_rebuild(const sc_preset *old_p, const sc_preset *new_p, int kind);
/* Clear history; the amp also prewarms. */
void sc_stage_reset(sc_stage *s);
void sc_stage_destroy(sc_stage *s);
const char *sc_stage_name(int kind);
int sc_stage_kind_from_name(const char *name);
uint64_t sc_stage_default_budget_ns(int kind);

/* The spine's side of the chain: fallbacks + conductor + output stage. With
 * with_cells != 0 it also builds in-process cells (host render, tests). */
typedef struct {
  sc_preset preset;
  sc_stage *fallback[SC_N_STAGES];
  sc_stage *cell[SC_N_STAGES];
  sc_conductor conductor;
  sc_safety safety;
  float out_gain;
} sc_chain;

sc_chain *sc_chain_create(const sc_preset *p, const char *assets_dir, int with_cells, char *err,
                          size_t errlen);
/* Output gain + safety (scrub, DC block, soft clip). Returns samples scrubbed. */
int sc_chain_post(sc_chain *c, const float *in, float *out, int n);
void sc_chain_destroy(sc_chain *c);

#endif
