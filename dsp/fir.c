#include <math.h>
#include <string.h>

#include "stompcell/dsp.h"

int sc_fir_init(sc_fir *f, const float *taps, int ntaps) {
  if (ntaps < 1 || ntaps > SC_FIR_MAX) return -1;
  memset(f, 0, sizeof(*f));
  memcpy(f->taps, taps, (size_t)ntaps * sizeof(float));
  f->ntaps = ntaps;
  return 0;
}

/* hist holds the last (ntaps-1) inputs followed by the current block. */
void sc_fir_process(sc_fir *f, const float *in, float *out, int n) {
  const int h = f->ntaps - 1;
  float *buf = f->hist;
  memcpy(buf + h, in, (size_t)n * sizeof(float));
  for (int i = 0; i < n; i++) {
    const float *x = buf + h + i; /* x[0] = current sample, x[-k] = k samples ago */
    float acc = 0.0f;
    for (int k = 0; k <= h; k++) acc += f->taps[k] * x[-k];
    out[i] = acc;
  }
  memmove(buf, buf + n, (size_t)h * sizeof(float));
}

int sc_fir_from_ir(float *taps_out, int ntaps, const float *ir, int irlen) {
  if (ntaps < 1 || ntaps > SC_FIR_MAX || !ir || irlen < 1) return -1;
  for (int i = 0; i < ntaps; i++) taps_out[i] = i < irlen ? ir[i] : 0.0f;
  int fade = ntaps < 32 ? ntaps : 32;
  for (int i = 0; i < fade; i++) {
    /* half-Hann from 1 down to ~0 over the last `fade` taps */
    float w = 0.5f * (1.0f + cosf((float)M_PI * (float)(i + 1) / (float)fade));
    taps_out[ntaps - fade + i] *= w;
  }
  return 0;
}
