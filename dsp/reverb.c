/* Mono reverb after Freeverb by Jezar at Dreampoint (public domain):
 * 8 parallel damped comb filters into 4 series allpasses. Tunings are the
 * original 44.1 kHz values scaled to 48 kHz. */
#include <string.h>

#include "stompcell/dsp.h"

static const int comb_tuning[SC_REV_COMBS] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
static const int ap_tuning[SC_REV_ALLPASSES] = {556, 441, 341, 225};

#define FIXED_GAIN 0.015f
#define SCALE_WET 3.0f
#define SCALE_DAMP 0.4f
#define SCALE_ROOM 0.28f
#define OFFSET_ROOM 0.7f
#define AP_FEEDBACK 0.5f

static inline float flush(float x) { return (x > -1e-15f && x < 1e-15f) ? 0.0f : x; }

void sc_reverb_init(sc_reverb *r) {
  memset(r, 0, sizeof(*r));
  for (int i = 0; i < SC_REV_COMBS; i++)
    r->comb_len[i] = (comb_tuning[i] * SC_RATE + 22050) / 44100;
  for (int i = 0; i < SC_REV_ALLPASSES; i++)
    r->ap_len[i] = (ap_tuning[i] * SC_RATE + 22050) / 44100;
  sc_reverb_set(r, 0.5f, 0.5f, 0.3f);
}

void sc_reverb_set(sc_reverb *r, float size, float damp, float mix) {
  if (size < 0.0f) size = 0.0f;
  if (size > 1.0f) size = 1.0f;
  if (damp < 0.0f) damp = 0.0f;
  if (damp > 1.0f) damp = 1.0f;
  r->feedback = size * SCALE_ROOM + OFFSET_ROOM;
  r->damp1 = damp * SCALE_DAMP;
  r->damp2 = 1.0f - r->damp1;
  r->mix = mix;
}

void sc_reverb_clear(sc_reverb *r) {
  memset(r->comb_buf, 0, sizeof(r->comb_buf));
  memset(r->comb_store, 0, sizeof(r->comb_store));
  memset(r->ap_buf, 0, sizeof(r->ap_buf));
}

void sc_reverb_process(sc_reverb *r, const float *in, float *out, int n) {
  for (int i = 0; i < n; i++) {
    const float x = in[i];
    const float input = x * FIXED_GAIN;
    float acc = 0.0f;
    for (int c = 0; c < SC_REV_COMBS; c++) {
      float *buf = r->comb_buf[c];
      int idx = r->comb_idx[c];
      float y = buf[idx];
      r->comb_store[c] = flush(y * r->damp2 + r->comb_store[c] * r->damp1);
      buf[idx] = flush(input + r->comb_store[c] * r->feedback);
      if (++idx >= r->comb_len[c]) idx = 0;
      r->comb_idx[c] = idx;
      acc += y;
    }
    for (int a = 0; a < SC_REV_ALLPASSES; a++) {
      float *buf = r->ap_buf[a];
      int idx = r->ap_idx[a];
      float b = buf[idx];
      float y = -acc + b;
      buf[idx] = flush(acc + b * AP_FEEDBACK);
      if (++idx >= r->ap_len[a]) idx = 0;
      r->ap_idx[a] = idx;
      acc = y;
    }
    out[i] = x + r->mix * SCALE_WET * flush(acc);
  }
}
