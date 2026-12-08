#include <math.h>

#include "stompcell/dsp.h"

#define DC_R 0.995f
#define KNEE 0.9f

void sc_safety_init(sc_safety *s) {
  s->x1 = 0.0f;
  s->y1 = 0.0f;
}

static inline float soft_clip(float x) {
  const float a = fabsf(x);
  if (a <= KNEE) return x;
  /* tanh knee: continuous slope at KNEE, asymptote at 1.0 */
  const float y = KNEE + (1.0f - KNEE) * tanhf((a - KNEE) / (1.0f - KNEE));
  return x < 0.0f ? -y : y;
}

int sc_safety_process(sc_safety *s, const float *in, float *out, int n) {
  int scrubbed = 0;
  float x1 = s->x1, y1 = s->y1;
  for (int i = 0; i < n; i++) {
    float x = in[i];
    if (!isfinite(x)) {
      x = 0.0f;
      scrubbed++;
    } else if (x > 8.0f) {
      x = 8.0f;
    } else if (x < -8.0f) {
      x = -8.0f;
    }
    float y = x - x1 + DC_R * y1;
    x1 = x;
    if (y > -1e-15f && y < 1e-15f) y = 0.0f;
    y1 = y;
    float o = soft_clip(y);
    if (o > 1.0f) o = 1.0f;
    if (o < -1.0f) o = -1.0f;
    out[i] = o;
  }
  s->x1 = x1;
  s->y1 = y1;
  return scrubbed;
}
