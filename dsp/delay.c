#include <stdlib.h>
#include <string.h>

#include "stompcell/dsp.h"

int sc_delay_init(sc_delay *d, float max_ms) {
  memset(d, 0, sizeof(*d));
  int size = (int)(max_ms * 0.001f * (float)SC_RATE) + SC_BLOCK + 1;
  if (size < 2) return -1;
  d->buf = calloc((size_t)size, sizeof(float));
  if (!d->buf) return -1;
  d->size = size;
  return 0;
}

void sc_delay_set(sc_delay *d, float time_ms, float feedback, float mix) {
  int delay = (int)(time_ms * 0.001f * (float)SC_RATE + 0.5f);
  if (delay < 1) delay = 1;
  if (delay > d->size - 1) delay = d->size - 1;
  if (feedback < 0.0f) feedback = 0.0f;
  if (feedback > 0.95f) feedback = 0.95f;
  d->delay = delay;
  d->feedback = feedback;
  d->mix = mix;
}

void sc_delay_process(sc_delay *d, const float *in, float *out, int n) {
  for (int i = 0; i < n; i++) {
    int rp = d->wp - d->delay;
    if (rp < 0) rp += d->size;
    float y = d->buf[rp];
    if (y > -1e-15f && y < 1e-15f) y = 0.0f;
    const float x = in[i];
    d->buf[d->wp] = x + d->feedback * y;
    if (++d->wp == d->size) d->wp = 0;
    out[i] = x + d->mix * y;
  }
}

void sc_delay_clear(sc_delay *d) {
  if (d->buf) memset(d->buf, 0, (size_t)d->size * sizeof(float));
}

void sc_delay_free(sc_delay *d) {
  free(d->buf);
  d->buf = NULL;
}
