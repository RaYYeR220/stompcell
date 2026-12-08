#ifndef STOMPCELL_DSP_H
#define STOMPCELL_DSP_H

/* DSP building blocks. Every *_process(x, in, out, n) takes n <= SC_BLOCK,
 * allows in == out, and does no allocation, locking or system calls. */

#include "sc_types.h"

/* ---- noise gate ---------------------------------------------------------- */
typedef struct {
  float env, gain;
  float open_lin, close_lin;
  float det_att, det_rel;   /* detector coefficients */
  float g_att, g_rel;       /* gain smoothing coefficients */
  int hold_samples, hold_left;
  int open;
} sc_gate;
void sc_gate_init(sc_gate *g, float open_db, float close_db, float hold_ms, float release_ms);
void sc_gate_process(sc_gate *g, const float *in, float *out, int n);

/* ---- direct FIR (fallback cabinet) --------------------------------------- */
#define SC_FIR_MAX 256
typedef struct {
  float taps[SC_FIR_MAX];
  float hist[SC_FIR_MAX - 1 + SC_BLOCK];
  int ntaps;
} sc_fir;
int sc_fir_init(sc_fir *f, const float *taps, int ntaps); /* 0, or -1 if ntaps out of range */
void sc_fir_process(sc_fir *f, const float *in, float *out, int n);
/* First ntaps of ir (zero-padded), with a half-Hann fade over the last 32 taps. */
int sc_fir_from_ir(float *taps_out, int ntaps, const float *ir, int irlen);

/* ---- uniformly partitioned FFT convolution (main cabinet) ---------------- */
#define SC_CONV_MAX_IR 8192
typedef struct sc_conv sc_conv;
sc_conv *sc_conv_create(const float *ir, int irlen); /* NULL if irlen out of range */
void sc_conv_process(sc_conv *c, const float *in, float *out, int n);
void sc_conv_reset(sc_conv *c);
void sc_conv_destroy(sc_conv *c);

/* ---- delay ---------------------------------------------------------------- */
typedef struct {
  float *buf;
  int size, wp, delay;
  float feedback, mix;
} sc_delay;
int sc_delay_init(sc_delay *d, float max_ms);
void sc_delay_set(sc_delay *d, float time_ms, float feedback, float mix);
void sc_delay_process(sc_delay *d, const float *in, float *out, int n);
void sc_delay_clear(sc_delay *d);
void sc_delay_free(sc_delay *d);

/* ---- reverb (mono Freeverb) ------------------------------------------------ */
#define SC_REV_COMBS 8
#define SC_REV_ALLPASSES 4
#define SC_REV_COMB_MAX 1800
#define SC_REV_AP_MAX 640
typedef struct {
  float comb_buf[SC_REV_COMBS][SC_REV_COMB_MAX];
  int comb_len[SC_REV_COMBS], comb_idx[SC_REV_COMBS];
  float comb_store[SC_REV_COMBS];
  float ap_buf[SC_REV_ALLPASSES][SC_REV_AP_MAX];
  int ap_len[SC_REV_ALLPASSES], ap_idx[SC_REV_ALLPASSES];
  float feedback, damp1, damp2, mix;
} sc_reverb;
void sc_reverb_init(sc_reverb *r);
void sc_reverb_set(sc_reverb *r, float size, float damp, float mix);
void sc_reverb_process(sc_reverb *r, const float *in, float *out, int n);
void sc_reverb_clear(sc_reverb *r);

/* ---- output safety: scrub non-finite, block DC, soft clip, bound to +-1 ---- */
typedef struct {
  float x1, y1;
} sc_safety;
void sc_safety_init(sc_safety *s);
int sc_safety_process(sc_safety *s, const float *in, float *out, int n); /* returns samples scrubbed */

/* ---- helpers --------------------------------------------------------------- */
/* out = g*a + (1-g)*b, with g going linearly from g0 (first sample) to g1 (last). */
void sc_ramp_mix(const float *a, const float *b, float *out, int n, float g0, float g1);
/* 1 if every sample is finite and |x| <= limit. */
int sc_block_is_sane(const float *x, int n, float limit);
/* Flush-to-zero / denormals-are-zero for the calling thread. */
void sc_denormals_off(void);
float sc_db_to_lin(float db);

#endif
