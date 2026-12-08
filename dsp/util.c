#include <math.h>

#include "stompcell/dsp.h"

#if defined(__x86_64__) || defined(__i386__)
#include <xmmintrin.h>
#endif

void sc_ramp_mix(const float *a, const float *b, float *out, int n, float g0, float g1) {
  if (n <= 0) return;
  if (g0 == g1) {
    for (int i = 0; i < n; i++) out[i] = g0 * a[i] + (1.0f - g0) * b[i];
    return;
  }
  const float step = n > 1 ? (g1 - g0) / (float)(n - 1) : 0.0f;
  for (int i = 0; i < n; i++) {
    const float g = (i == n - 1) ? g1 : g0 + step * (float)i;
    out[i] = g * a[i] + (1.0f - g) * b[i];
  }
}

int sc_block_is_sane(const float *x, int n, float limit) {
  for (int i = 0; i < n; i++)
    if (!isfinite(x[i]) || fabsf(x[i]) > limit) return 0;
  return 1;
}

void sc_denormals_off(void) {
#if defined(__x86_64__) || defined(__i386__)
  _mm_setcsr(_mm_getcsr() | 0x8040); /* FTZ (bit 15) | DAZ (bit 6) */
#elif defined(__aarch64__)
  unsigned long fpcr;
  __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
  fpcr |= (1ul << 24); /* FZ */
  __asm__ volatile("msr fpcr, %0" : : "r"(fpcr));
#endif
}

float sc_db_to_lin(float db) { return powf(10.0f, db / 20.0f); }
