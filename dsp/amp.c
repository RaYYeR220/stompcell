#include "stompcell/amp.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "nam_a2full.h"
#include "nam_a2lite.h"
#include "namb_reader.h"

struct sc_amp {
  union {
    nam_a2lite_t lite;
    nam_a2full_t full;
  } inst;
  union {
    nam_a2lite_weights_t lite;
    nam_a2full_weights_t full;
  } weights;
  union {
    nam_a2lite_state_t lite;
    nam_a2full_state_t full;
  } state;
  sc_amp_size size;
  int loaded;
};

sc_amp *sc_amp_create(sc_amp_size size) {
  size_t bytes = (sizeof(struct sc_amp) + 63u) & ~(size_t)63u;
  struct sc_amp *a = aligned_alloc(64, bytes);
  if (!a) return NULL;
  memset(a, 0, sizeof(*a));
  a->size = size;
  return a;
}

void sc_amp_destroy(sc_amp *a) { free(a); }

int sc_amp_load(sc_amp *a, const void *namb, size_t len) {
  if (!a || !namb || len < 32) return -1;
  /* The reader needs 4-byte alignment; callers may hand us any buffer. */
  void *copy = malloc(len + 4);
  if (!copy) return -1;
  memcpy(copy, namb, len);

  namb_model_t m;
  int rc = -1;
  if (namb_parse(copy, len, &m) == NAMB_OK && namb_verify_crc(copy, len) == NAMB_OK) {
    if (a->size == SC_AMP_LITE && namb_check_a2lite(&m) == NAMB_OK) {
      nam_a2lite_load_weights(&a->weights.lite, m.weights, (int)m.weight_count);
      nam_a2lite_init(&a->inst.lite, &a->weights.lite, &a->state.lite);
      rc = 0;
    } else if (a->size == SC_AMP_FULL && namb_check_a2full(&m) == NAMB_OK) {
      nam_a2full_load_weights(&a->weights.full, m.weights, (int)m.weight_count);
      nam_a2full_init(&a->inst.full, &a->weights.full, &a->state.full);
      rc = 0;
    }
  }
  free(copy);
  if (rc == 0) {
    a->loaded = 1;
    sc_amp_reset(a);
  }
  return rc;
}

void sc_amp_reset(sc_amp *a) {
  if (!a->loaded) return;
  if (a->size == SC_AMP_LITE)
    nam_a2lite_reset(&a->inst.lite);
  else
    nam_a2full_reset(&a->inst.full);
}

void sc_amp_prewarm(sc_amp *a) {
  if (!a->loaded) return;
  if (a->size == SC_AMP_LITE)
    nam_a2lite_prewarm(&a->inst.lite);
  else
    nam_a2full_prewarm(&a->inst.full);
}

void sc_amp_process(sc_amp *a, const float *in, float *out, int n) {
  if (n > SC_BLOCK) n = SC_BLOCK; /* the engines do not check the frame count */
  if (n <= 0) return;
  if (!a->loaded) {
    memset(out, 0, (size_t)n * sizeof(float));
    return;
  }
  const float *ip[1] = {in};
  float *op[1] = {out};
  if (a->size == SC_AMP_LITE)
    nam_a2lite_process(&a->inst.lite, ip, op, n);
  else
    nam_a2full_process(&a->inst.full, ip, op, n);
}

int sc_amp_loaded(const sc_amp *a) { return a && a->loaded; }

sc_amp_size sc_amp_get_size(const sc_amp *a) { return a->size; }
