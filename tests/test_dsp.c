#include "sc_test.h"
#include "stompcell/dsp.h"

static unsigned rng_state = 1;
static float frand(void) { /* uniform in [-1, 1) */
  rng_state = rng_state * 1664525u + 1013904223u;
  return (float)((rng_state >> 8) & 0xFFFFFF) / 8388608.0f - 1.0f;
}

SC_TEST(fir_impulse_returns_taps) {
  float taps[16];
  for (int i = 0; i < 16; i++) taps[i] = (float)(i + 1) * 0.01f;
  sc_fir f;
  SC_ASSERT(sc_fir_init(&f, taps, 16) == 0);
  float in[SC_BLOCK] = {0}, out[SC_BLOCK];
  in[0] = 1.0f;
  sc_fir_process(&f, in, out, SC_BLOCK);
  for (int i = 0; i < 16; i++) SC_ASSERT_NEAR(out[i], taps[i], 1e-7);
  for (int i = 16; i < SC_BLOCK; i++) SC_ASSERT_NEAR(out[i], 0.0, 1e-9);
}

SC_TEST(fir_from_ir_fades_tail) {
  float ir[400], taps[192];
  for (int i = 0; i < 400; i++) ir[i] = 0.5f;
  SC_ASSERT(sc_fir_from_ir(taps, 192, ir, 400) == 0);
  SC_ASSERT_NEAR(taps[0], 0.5, 1e-7);
  SC_ASSERT(fabsf(taps[191]) < 0.05f * 0.5f + 1e-9f);
}

SC_TEST(conv_matches_direct_fir) {
  enum { IRLEN = 1024, NB = 48 };
  static float ir[IRLEN], x[NB * SC_BLOCK], y_conv[NB * SC_BLOCK], y_ref[NB * SC_BLOCK];
  rng_state = 1;
  for (int i = 0; i < IRLEN; i++) ir[i] = frand() * expf(-(float)i / 200.0f);
  for (int i = 0; i < NB * SC_BLOCK; i++) x[i] = frand() * 0.5f;
  for (int n = 0; n < NB * SC_BLOCK; n++) {
    double acc = 0.0;
    for (int k = 0; k < IRLEN && k <= n; k++) acc += (double)ir[k] * x[n - k];
    y_ref[n] = (float)acc;
  }
  sc_conv *c = sc_conv_create(ir, IRLEN);
  SC_ASSERT(c != NULL);
  for (int b = 0; b < NB; b++) sc_conv_process(c, x + b * SC_BLOCK, y_conv + b * SC_BLOCK, SC_BLOCK);
  float maxe = 0.0f;
  for (int i = 0; i < NB * SC_BLOCK; i++) {
    float e = fabsf(y_conv[i] - y_ref[i]);
    if (e > maxe) maxe = e;
  }
  sc_conv_destroy(c);
  SC_ASSERT(maxe < 1e-4f);
}

SC_TEST(conv_rejects_oversize_ir) {
  static float ir[SC_CONV_MAX_IR + 1];
  SC_ASSERT(sc_conv_create(ir, SC_CONV_MAX_IR + 1) == NULL);
  SC_ASSERT(sc_conv_create(ir, 0) == NULL);
}

SC_TEST(delay_impulse_at_time) {
  sc_delay d;
  SC_ASSERT(sc_delay_init(&d, 100.0f) == 0);
  sc_delay_set(&d, 10.0f, 0.0f, 1.0f);
  float in[SC_BLOCK], out[SC_BLOCK];
  int hit = -1;
  for (int b = 0; b < 10; b++) {
    for (int i = 0; i < SC_BLOCK; i++) in[i] = (b == 0 && i == 0) ? 1.0f : 0.0f;
    sc_delay_process(&d, in, out, SC_BLOCK);
    for (int i = 0; i < SC_BLOCK; i++)
      if (b * SC_BLOCK + i > 0 && out[i] > 0.5f && hit < 0) hit = b * SC_BLOCK + i;
  }
  sc_delay_free(&d);
  SC_ASSERT(hit == 480);
}

SC_TEST(reverb_tail_flushes_to_zero) {
  sc_denormals_off();
  static sc_reverb r;
  sc_reverb_init(&r);
  sc_reverb_set(&r, 0.5f, 0.5f, 1.0f);
  float in[SC_BLOCK], out[SC_BLOCK];
  rng_state = 3;
  const int blocks_per_s = SC_RATE / SC_BLOCK;
  int all_finite = 1, last_second_zero = 1;
  for (int b = 0; b < 11 * blocks_per_s; b++) {
    for (int i = 0; i < SC_BLOCK; i++) in[i] = b < blocks_per_s ? frand() * 0.5f : 0.0f;
    sc_reverb_process(&r, in, out, SC_BLOCK);
    for (int i = 0; i < SC_BLOCK; i++) {
      if (!isfinite(out[i])) all_finite = 0;
      if (b >= 10 * blocks_per_s && out[i] != 0.0f) last_second_zero = 0;
    }
  }
  SC_ASSERT(all_finite);
  SC_ASSERT(last_second_zero);
}

SC_TEST(gate_hysteresis) {
  sc_gate g;
  sc_gate_init(&g, -40.0f, -60.0f, 50.0f, 50.0f);
  float in[SC_BLOCK], out[SC_BLOCK];
  /* -70 dBFS tone: stays closed (output well below input) */
  float amp = sc_db_to_lin(-70.0f);
  double ein = 0, eout = 0;
  for (int b = 0; b < 200; b++) {
    for (int i = 0; i < SC_BLOCK; i++) in[i] = amp * sinf(0.05f * (float)(b * SC_BLOCK + i));
    sc_gate_process(&g, in, out, SC_BLOCK);
    if (b > 100) for (int i = 0; i < SC_BLOCK; i++) { ein += in[i] * in[i]; eout += out[i] * out[i]; }
  }
  SC_ASSERT(eout < 0.01 * ein);
  /* -20 dBFS tone opens it */
  amp = sc_db_to_lin(-20.0f);
  ein = eout = 0;
  for (int b = 0; b < 200; b++) {
    for (int i = 0; i < SC_BLOCK; i++) in[i] = amp * sinf(0.05f * (float)(b * SC_BLOCK + i));
    sc_gate_process(&g, in, out, SC_BLOCK);
    if (b > 100) for (int i = 0; i < SC_BLOCK; i++) { ein += in[i] * in[i]; eout += out[i] * out[i]; }
  }
  SC_ASSERT(eout > 0.95 * ein);
  /* -50 dBFS (between thresholds) right after: stays open while hold runs */
  amp = sc_db_to_lin(-50.0f);
  ein = eout = 0;
  for (int b = 0; b < 20; b++) { /* 20 blocks = 26.7 ms < 50 ms hold */
    for (int i = 0; i < SC_BLOCK; i++) in[i] = amp * sinf(0.05f * (float)(b * SC_BLOCK + i));
    sc_gate_process(&g, in, out, SC_BLOCK);
    for (int i = 0; i < SC_BLOCK; i++) { ein += in[i] * in[i]; eout += out[i] * out[i]; }
  }
  SC_ASSERT(eout > 0.9 * ein);
}

SC_TEST(safety_scrubs_and_bounds) {
  sc_safety s;
  sc_safety_init(&s);
  float in[SC_BLOCK], out[SC_BLOCK];
  for (int i = 0; i < SC_BLOCK; i++) in[i] = 0.2f;
  in[3] = NAN;
  in[7] = INFINITY;
  in[9] = 1e30f;
  int scrubbed = sc_safety_process(&s, in, out, SC_BLOCK);
  SC_ASSERT(scrubbed >= 2);
  for (int i = 0; i < SC_BLOCK; i++) {
    SC_ASSERT(isfinite(out[i]));
    SC_ASSERT(fabsf(out[i]) <= 1.0f);
  }
  /* 2 s of DC 0.5 decays below 0.01 */
  float last = 1.0f;
  for (int b = 0; b < 2 * SC_RATE / SC_BLOCK; b++) {
    for (int i = 0; i < SC_BLOCK; i++) in[i] = 0.5f;
    sc_safety_process(&s, in, out, SC_BLOCK);
    last = out[SC_BLOCK - 1];
  }
  SC_ASSERT(fabsf(last) < 0.01f);
}

SC_TEST(ramp_mix_endpoints) {
  float a[SC_BLOCK], b[SC_BLOCK], out[SC_BLOCK];
  for (int i = 0; i < SC_BLOCK; i++) { a[i] = 1.0f; b[i] = -1.0f; }
  sc_ramp_mix(a, b, out, SC_BLOCK, 0.0f, 1.0f);
  SC_ASSERT_NEAR(out[0], -1.0, 1e-7);
  SC_ASSERT_NEAR(out[SC_BLOCK - 1], 1.0, 1e-7);
  sc_ramp_mix(a, b, out, SC_BLOCK, 1.0f, 1.0f);
  for (int i = 0; i < SC_BLOCK; i++) SC_ASSERT_NEAR(out[i], 1.0, 1e-7);
}

SC_TEST(block_sanity) {
  float x[4] = {0.1f, -0.2f, 0.3f, 3.9f};
  SC_ASSERT(sc_block_is_sane(x, 4, 4.0f));
  x[2] = NAN;
  SC_ASSERT(!sc_block_is_sane(x, 4, 4.0f));
  x[2] = 0.0f; x[3] = 4.5f;
  SC_ASSERT(!sc_block_is_sane(x, 4, 4.0f));
}

SC_TEST_MAIN()
