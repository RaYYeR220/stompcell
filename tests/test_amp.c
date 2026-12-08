#include "sc_test.h"
#include "stompcell/amp.h"

static void run_blocks(sc_amp *a, const float *x, float *y, size_t n) {
  for (size_t s = 0; s < n; s += SC_BLOCK) {
    int k = (int)((n - s) < SC_BLOCK ? (n - s) : SC_BLOCK);
    sc_amp_process(a, x + s, y + s, k);
  }
}

static double golden_esr(sc_amp_size size, const char *namb, const char *golden) {
  size_t n_in = 0, n_ref = 0, len = 0;
  float *x = sc_test_load_raw_f32(SC_TEST_DATA "/golden_input.raw", &n_in);
  float *ref = sc_test_load_raw_f32(golden, &n_ref);
  void *cap = sc_test_read_file(namb, &len);
  if (!x || !ref || !cap || n_in != n_ref) return 0.0;
  sc_amp *a = sc_amp_create(size);
  if (sc_amp_load(a, cap, len) != 0) return 0.0;
  sc_amp_reset(a);
  sc_amp_prewarm(a);
  float *y = calloc(n_in, sizeof(float));
  run_blocks(a, x, y, n_in);
  double esr = sc_test_esr_db(ref, y, n_in);
  sc_amp_destroy(a);
  free(x); free(ref); free(cap); free(y);
  return esr;
}

SC_TEST(amp_lite_matches_golden) {
  double esr = golden_esr(SC_AMP_LITE, SC_ASSETS "/captures/test_a2lite.namb",
                          SC_TEST_DATA "/golden_a2lite_output.raw");
  SC_ASSERT(esr < -100.0);
}

SC_TEST(amp_full_matches_golden) {
  double esr = golden_esr(SC_AMP_FULL, SC_ASSETS "/captures/test_a2full.namb",
                          SC_TEST_DATA "/golden_a2full_output.raw");
  SC_ASSERT(esr < -100.0);
}

SC_TEST(amp_load_rejects_garbage) {
  sc_amp *a = sc_amp_create(SC_AMP_LITE);
  SC_ASSERT(sc_amp_load(a, "notnamb", 7) == -1);
  SC_ASSERT(!sc_amp_loaded(a));
  sc_amp_destroy(a);
}

SC_TEST(amp_load_rejects_wrong_size) {
  size_t len = 0;
  void *cap = sc_test_read_file(SC_ASSETS "/captures/test_a2full.namb", &len);
  sc_amp *a = sc_amp_create(SC_AMP_LITE);
  SC_ASSERT(sc_amp_load(a, cap, len) == -1);
  sc_amp_destroy(a);
  free(cap);
}

SC_TEST(amp_rejects_oversize_block) {
  size_t len = 0;
  void *cap = sc_test_read_file(SC_ASSETS "/captures/test_a2lite.namb", &len);
  sc_amp *a = sc_amp_create(SC_AMP_LITE);
  SC_ASSERT(sc_amp_load(a, cap, len) == 0);
  sc_amp_prewarm(a);
  float in[SC_BLOCK + 1], out[SC_BLOCK + 1];
  for (int i = 0; i < SC_BLOCK + 1; i++) { in[i] = 0.1f; out[i] = 123.0f; }
  sc_amp_process(a, in, out, SC_BLOCK + 1);
  SC_ASSERT(out[SC_BLOCK] == 123.0f);
  SC_ASSERT(out[SC_BLOCK - 1] != 123.0f);
  sc_amp_destroy(a);
  free(cap);
}

SC_TEST_MAIN()
