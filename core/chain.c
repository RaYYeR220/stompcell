#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stompcell/chain.h"

sc_chain *sc_chain_create(const sc_preset *p, const char *assets_dir, int with_cells, char *err,
                          size_t errlen) {
  sc_chain *c = calloc(1, sizeof(*c));
  if (!c) return NULL;
  c->preset = *p;
  sc_conductor_init(&c->conductor);
  for (int k = 0; k < SC_N_STAGES; k++) {
    c->fallback[k] = sc_stage_create(k, SC_ROLE_FALLBACK, p, assets_dir, err, errlen);
    if (!c->fallback[k]) goto fail;
    if (with_cells) {
      c->cell[k] = sc_stage_create(k, SC_ROLE_CELL, p, assets_dir, err, errlen);
      if (!c->cell[k]) goto fail;
    }
    sc_conductor_add(&c->conductor, sc_stage_name(k), sc_stage_fn, c->fallback[k],
                     sc_stage_default_budget_ns(k));
  }
  sc_safety_init(&c->safety);
  c->out_gain = sc_db_to_lin(p->out_db);
  return c;
fail:
  sc_chain_destroy(c);
  return NULL;
}

int sc_chain_post(sc_chain *c, const float *in, float *out, int n) {
  float tmp[SC_BLOCK];
  if (n > SC_BLOCK) n = SC_BLOCK;
  for (int i = 0; i < n; i++) tmp[i] = in[i] * c->out_gain;
  return sc_safety_process(&c->safety, tmp, out, n);
}

void sc_chain_destroy(sc_chain *c) {
  if (!c) return;
  for (int k = 0; k < SC_N_STAGES; k++) {
    sc_stage_destroy(c->fallback[k]);
    sc_stage_destroy(c->cell[k]);
  }
  free(c);
}
