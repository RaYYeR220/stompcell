/* Uniformly partitioned overlap-save convolution.
 * Partition = SC_BLOCK samples, FFT size 2*SC_BLOCK. Each block: one forward
 * FFT of the last 2 blocks of input, a multiply-accumulate against every IR
 * partition in the frequency-domain delay line, and one inverse FFT. */
#include <stdlib.h>
#include <string.h>

#include "kiss_fftr.h"
#include "stompcell/dsp.h"

#define N_FFT (2 * SC_BLOCK)
#define N_BINS (SC_BLOCK + 1)

struct sc_conv {
  int parts;
  kiss_fftr_cfg fwd, inv;
  kiss_fft_cpx *H;   /* parts * N_BINS: IR partition spectra */
  kiss_fft_cpx *FDL; /* parts * N_BINS: input spectra, ring */
  int head;          /* slot of the newest input spectrum */
  float in2[N_FFT];  /* previous block followed by current block */
  kiss_fft_cpx acc[N_BINS];
  float time[N_FFT];
};

sc_conv *sc_conv_create(const float *ir, int irlen) {
  if (!ir || irlen < 1 || irlen > SC_CONV_MAX_IR) return NULL;
  sc_conv *c = calloc(1, sizeof(*c));
  if (!c) return NULL;
  c->parts = (irlen + SC_BLOCK - 1) / SC_BLOCK;
  c->fwd = kiss_fftr_alloc(N_FFT, 0, NULL, NULL);
  c->inv = kiss_fftr_alloc(N_FFT, 1, NULL, NULL);
  c->H = calloc((size_t)c->parts * N_BINS, sizeof(kiss_fft_cpx));
  c->FDL = calloc((size_t)c->parts * N_BINS, sizeof(kiss_fft_cpx));
  if (!c->fwd || !c->inv || !c->H || !c->FDL) {
    sc_conv_destroy(c);
    return NULL;
  }
  float seg[N_FFT];
  for (int p = 0; p < c->parts; p++) {
    memset(seg, 0, sizeof(seg));
    for (int i = 0; i < SC_BLOCK; i++) {
      int k = p * SC_BLOCK + i;
      seg[i] = k < irlen ? ir[k] : 0.0f;
    }
    kiss_fftr(c->fwd, seg, c->H + (size_t)p * N_BINS);
  }
  return c;
}

void sc_conv_reset(sc_conv *c) {
  memset(c->FDL, 0, (size_t)c->parts * N_BINS * sizeof(kiss_fft_cpx));
  memset(c->in2, 0, sizeof(c->in2));
  c->head = 0;
}

void sc_conv_process(sc_conv *c, const float *in, float *out, int n) {
  /* Always runs on full partitions; a short block is zero-extended. */
  memmove(c->in2, c->in2 + SC_BLOCK, SC_BLOCK * sizeof(float));
  for (int i = 0; i < SC_BLOCK; i++) c->in2[SC_BLOCK + i] = i < n ? in[i] : 0.0f;

  c->head = (c->head + 1) % c->parts;
  kiss_fft_cpx *X = c->FDL + (size_t)c->head * N_BINS;
  kiss_fftr(c->fwd, c->in2, X);

  memset(c->acc, 0, sizeof(c->acc));
  for (int p = 0; p < c->parts; p++) {
    int slot = c->head - p;
    if (slot < 0) slot += c->parts;
    const kiss_fft_cpx *Xp = c->FDL + (size_t)slot * N_BINS;
    const kiss_fft_cpx *Hp = c->H + (size_t)p * N_BINS;
    for (int k = 0; k < N_BINS; k++) {
      c->acc[k].r += Xp[k].r * Hp[k].r - Xp[k].i * Hp[k].i;
      c->acc[k].i += Xp[k].r * Hp[k].i + Xp[k].i * Hp[k].r;
    }
  }
  kiss_fftri(c->inv, c->acc, c->time);
  const float scale = 1.0f / (float)N_FFT;
  for (int i = 0; i < n; i++) out[i] = c->time[SC_BLOCK + i] * scale;
}

void sc_conv_destroy(sc_conv *c) {
  if (!c) return;
  kiss_fftr_free(c->fwd);
  kiss_fftr_free(c->inv);
  free(c->H);
  free(c->FDL);
  free(c);
}
