#include <math.h>

#include "stompcell/dsp.h"

static float coef_ms(float ms) {
  if (ms <= 0.0f) return 0.0f;
  return expf(-1.0f / (ms * 0.001f * (float)SC_RATE));
}

void sc_gate_init(sc_gate *g, float open_db, float close_db, float hold_ms, float release_ms) {
  if (close_db > open_db) close_db = open_db;
  g->open_lin = sc_db_to_lin(open_db);
  g->close_lin = sc_db_to_lin(close_db);
  g->det_att = coef_ms(0.5f);
  g->det_rel = coef_ms(30.0f);
  g->g_att = coef_ms(1.0f);
  g->g_rel = coef_ms(release_ms);
  g->hold_samples = (int)(hold_ms * 0.001f * (float)SC_RATE);
  g->hold_left = 0;
  g->env = 0.0f;
  g->gain = 0.0f;
  g->open = 0;
}

void sc_gate_process(sc_gate *g, const float *in, float *out, int n) {
  float env = g->env, gain = g->gain;
  for (int i = 0; i < n; i++) {
    const float x = in[i];
    const float a = fabsf(x);
    const float c = a > env ? g->det_att : g->det_rel;
    env = a + c * (env - a);
    if (env >= g->open_lin) {
      g->open = 1;
      g->hold_left = g->hold_samples;
    } else if (g->open) {
      if (env < g->close_lin) {
        if (g->hold_left > 0)
          g->hold_left--;
        else
          g->open = 0;
      } else {
        g->hold_left = g->hold_samples;
      }
    }
    const float target = g->open ? 1.0f : 0.0f;
    const float k = target > gain ? g->g_att : g->g_rel;
    gain = target + k * (gain - target);
    if (gain < 1e-9f) gain = 0.0f;
    out[i] = x * gain;
  }
  g->env = env;
  g->gain = gain;
}
