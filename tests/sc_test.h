#ifndef STOMPCELL_SC_TEST_H
#define STOMPCELL_SC_TEST_H

/* Minimal test harness: one executable per test file, each SC_TEST is
 * registered at startup and run by sc_test_main(). */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void (*sc_test_fn)(void);

#define SC_MAX_TESTS 64
static struct { const char *name; sc_test_fn fn; } sc__tests[SC_MAX_TESTS];
static int sc__ntests;
static int sc__failed;
static const char *sc__current;

#define SC_TEST(tname)                                                     \
  static void tname(void);                                                 \
  __attribute__((constructor)) static void sc__reg_##tname(void) {         \
    sc__tests[sc__ntests].name = #tname;                                   \
    sc__tests[sc__ntests++].fn = tname;                                    \
  }                                                                        \
  static void tname(void)

#define SC_ASSERT(cond)                                                    \
  do {                                                                     \
    if (!(cond)) {                                                         \
      fprintf(stderr, "  FAIL %s:%d %s: %s\n", __FILE__, __LINE__,         \
              sc__current, #cond);                                         \
      sc__failed++;                                                        \
      return;                                                              \
    }                                                                      \
  } while (0)

#define SC_ASSERT_NEAR(a, b, tol)                                          \
  do {                                                                     \
    double sc__a = (double)(a), sc__b = (double)(b);                       \
    if (!(fabs(sc__a - sc__b) <= (tol))) {                                 \
      fprintf(stderr, "  FAIL %s:%d %s: %s=%g vs %s=%g (tol %g)\n",        \
              __FILE__, __LINE__, sc__current, #a, sc__a, #b, sc__b,       \
              (double)(tol));                                              \
      sc__failed++;                                                        \
      return;                                                              \
    }                                                                      \
  } while (0)

static inline double sc_test_esr_db(const float *ref, const float *x, size_t n) {
  double e = 0.0, s = 0.0;
  for (size_t i = 0; i < n; i++) {
    double d = (double)x[i] - ref[i];
    e += d * d;
    s += (double)ref[i] * ref[i];
  }
  return 10.0 * log10(e / (s + 1e-300) + 1e-300);
}

static inline void *sc_test_read_file(const char *path, size_t *len) {
  FILE *f = fopen(path, "rb");
  if (!f) { perror(path); return NULL; }
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  void *p = malloc((size_t)sz + 16);
  if (p && fread(p, 1, (size_t)sz, f) != (size_t)sz) { free(p); p = NULL; }
  fclose(f);
  if (len) *len = (size_t)sz;
  return p;
}

static inline float *sc_test_load_raw_f32(const char *path, size_t *n) {
  size_t len = 0;
  float *p = (float *)sc_test_read_file(path, &len);
  if (n) *n = len / sizeof(float);
  return p;
}

static inline int sc_test_main(void) {
  for (int i = 0; i < sc__ntests; i++) {
    int before = sc__failed;
    sc__current = sc__tests[i].name;
    sc__tests[i].fn();
    printf("%s %s\n", sc__failed == before ? "ok  " : "FAIL", sc__tests[i].name);
  }
  printf("%d/%d passed\n", sc__ntests - sc__failed, sc__ntests);
  return sc__failed ? 1 : 0;
}

#define SC_TEST_MAIN() int main(void) { return sc_test_main(); }

#endif
