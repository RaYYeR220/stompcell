#include <string.h>

#include "stompcell/conductor.h"
#include "stompcell/dsp.h"

void sc_conductor_init(sc_conductor *c) {
  memset(c, 0, sizeof(*c));
  c->cfg = sc_fsm_cfg_default();
}

int sc_conductor_add(sc_conductor *c, const char *name, sc_fallback_fn fb, void *fb_ctx,
                     uint64_t budget_ns) {
  if (c->n_stages >= SC_MAX_STAGES || !fb) return -1;
  int i = c->n_stages++;
  c->name[i] = name;
  c->fallback[i] = fb;
  c->fb_ctx[i] = fb_ctx;
  c->budget_ns[i] = budget_ns;
  sc_fsm_init(&c->fsm[i]);
  return i;
}

const char *sc_fb_mode_name(sc_fb_mode m) {
  switch (m) {
    case SC_FB_SAME: return "same";
    case SC_FB_DRY: return "dry";
    case SC_FB_MUTE: return "mute";
  }
  return "?";
}

int sc_fb_mode_parse(const char *s) {
  for (int m = SC_FB_SAME; m <= SC_FB_MUTE; m++)
    if (s && strcmp(s, sc_fb_mode_name((sc_fb_mode)m)) == 0) return m;
  return -1;
}

void sc_conductor_cell_connected(sc_conductor *c, int stage) {
  if (stage >= 0 && stage < c->n_stages) sc_fsm_on_reconnect(&c->fsm[stage]);
}

void sc_conductor_run(sc_conductor *c, const float *in, float *out, int n, uint64_t period,
                      uint64_t period_start_ns, const sc_cell_ops *ops, void *ctx,
                      sc_period_report *rep) {
  if (n > SC_BLOCK) n = SC_BLOCK;
  const float *cur = in;
  uint64_t deadline = period_start_ns;
  if (rep) rep->period = period;

  for (int i = 0; i < c->n_stages; i++) {
    sc_fsm *f = &c->fsm[i];
    float *dst = c->stage_buf[i & 1];
    deadline += c->budget_ns[i];

    const int dispatch = ops && sc_fsm_should_dispatch(f);
    if (dispatch) ops->start(ctx, i, cur, n, period);

    /* The fallback always runs, so it is warm when it is needed. */
    c->fallback[i](c->fb_ctx[i], cur, c->fb_buf, n);
    if (c->fb_mode == SC_FB_DRY) memcpy(c->fb_buf, cur, (size_t)n * sizeof(float));
    else if (c->fb_mode == SC_FB_MUTE) memset(c->fb_buf, 0, (size_t)n * sizeof(float));

    sc_result r = SC_RES_SKIPPED;
    if (dispatch) {
      r = ops->wait(ctx, i, c->cell_buf, n, deadline);
      if (r == SC_RES_OK && !sc_block_is_sane(c->cell_buf, n, SC_GARBAGE_LIMIT)) r = SC_RES_GARBAGE;
    }

    float g0, g1;
    sc_fsm_gains(f, r, &c->cfg, &g0, &g1);
    if (r == SC_RES_OK)
      sc_ramp_mix(c->cell_buf, c->fb_buf, dst, n, g0, g1);
    else
      memcpy(dst, c->fb_buf, (size_t)n * sizeof(float));

    if (sc_fsm_step(f, r, &c->cfg) && ops && ops->kill) ops->kill(ctx, i);

    if (rep) {
      rep->res[i] = r;
      rep->health[i] = f->health;
      rep->g1[i] = (r == SC_RES_OK) ? g1 : 0.0f;
    }
    cur = dst;
  }
  if (cur != out) memcpy(out, cur, (size_t)n * sizeof(float));
}
