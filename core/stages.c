#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stompcell/amp.h"
#include "stompcell/chain.h"
#include "stompcell/wav.h"

#define FALLBACK_CAB_TAPS 192

struct sc_stage {
  int kind;
  sc_role role;
  /* gate */
  sc_gate gate;
  /* amp */
  sc_amp *amp;
  float amp_in, amp_out;
  float tmp[SC_BLOCK];
  /* cab */
  sc_conv *conv;
  sc_fir fir;
  /* delay / reverb */
  sc_delay delay;
  sc_reverb *reverb;
};

static const char *NAMES[SC_N_STAGES] = {"gate", "amp", "cab", "delay", "reverb"};
static const uint64_t BUDGET_NS[SC_N_STAGES] = {100000, 700000, 150000, 100000, 150000};

const char *sc_stage_name(int kind) { return (kind >= 0 && kind < SC_N_STAGES) ? NAMES[kind] : "?"; }

int sc_stage_kind_from_name(const char *name) {
  for (int i = 0; i < SC_N_STAGES; i++)
    if (!strcmp(NAMES[i], name)) return i;
  return -1;
}

uint64_t sc_stage_default_budget_ns(int kind) {
  return (kind >= 0 && kind < SC_N_STAGES) ? BUDGET_NS[kind] : 0;
}

static void *read_all(const char *path, size_t *len) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  void *p = malloc((size_t)sz + 4);
  if (p && fread(p, 1, (size_t)sz, f) != (size_t)sz) {
    free(p);
    p = NULL;
  }
  fclose(f);
  *len = (size_t)sz;
  return p;
}

static int load_amp(sc_stage *s, const sc_preset *p, const char *assets, char *err, size_t errlen) {
  const char *sizes[2] = {"lite", "full"};
  int want = s->role == SC_ROLE_CELL ? 1 : 0;
  /* A cell prefers the full capture; if it is missing it runs the lite one. */
  for (int k = want; k >= 0; k--) {
    char path[512];
    snprintf(path, sizeof(path), "%s/captures/%s.%s.namb", assets, p->capture, sizes[k]);
    size_t len = 0;
    void *buf = read_all(path, &len);
    if (!buf) continue;
    s->amp = sc_amp_create(k ? SC_AMP_FULL : SC_AMP_LITE);
    int rc = s->amp ? sc_amp_load(s->amp, buf, len) : -1;
    free(buf);
    if (rc == 0) {
      sc_amp_prewarm(s->amp);
      return 0;
    }
    sc_amp_destroy(s->amp);
    s->amp = NULL;
  }
  snprintf(err, errlen, "capture '%s' not found or invalid in %s/captures", p->capture, assets);
  return -1;
}

static int load_cab(sc_stage *s, const sc_preset *p, const char *assets, char *err, size_t errlen) {
  char path[512];
  snprintf(path, sizeof(path), "%s/irs/%s.wav", assets, p->ir);
  sc_wav w;
  char werr[256];
  if (sc_wav_read(path, &w, werr, sizeof(werr)) != 0) {
    snprintf(err, errlen, "%s", werr);
    return -1;
  }
  /* Normalise the IR to unit energy so cabinets swap at similar loudness. */
  int len = (int)w.frames;
  if (len > p->cab_taps) len = p->cab_taps;
  if (len > SC_CONV_MAX_IR) len = SC_CONV_MAX_IR;
  double e = 0.0;
  for (int i = 0; i < len; i++) e += (double)w.samples[i] * w.samples[i];
  const float g = e > 0.0 ? (float)(1.0 / sqrt(e)) : 1.0f;
  for (int i = 0; i < len; i++) w.samples[i] *= g;
  int rc = 0;
  if (s->role == SC_ROLE_CELL) {
    s->conv = sc_conv_create(w.samples, len);
    if (!s->conv) rc = -1;
  } else {
    float taps[FALLBACK_CAB_TAPS];
    sc_fir_from_ir(taps, FALLBACK_CAB_TAPS, w.samples, len);
    /* Match the truncated response's energy to the full one. */
    double et = 0.0;
    for (int i = 0; i < FALLBACK_CAB_TAPS; i++) et += (double)taps[i] * taps[i];
    const float gt = et > 0.0 ? (float)sqrt(1.0 / et) : 1.0f;
    for (int i = 0; i < FALLBACK_CAB_TAPS; i++) taps[i] *= gt;
    rc = sc_fir_init(&s->fir, taps, FALLBACK_CAB_TAPS);
  }
  sc_wav_free(&w);
  if (rc) snprintf(err, errlen, "cabinet '%s': bad impulse response", p->ir);
  return rc;
}

sc_stage *sc_stage_create(int kind, sc_role role, const sc_preset *p, const char *assets_dir,
                          char *err, size_t errlen) {
  if (kind < 0 || kind >= SC_N_STAGES) {
    snprintf(err, errlen, "bad stage kind %d", kind);
    return NULL;
  }
  sc_stage *s = calloc(1, sizeof(*s));
  if (!s) return NULL;
  s->kind = kind;
  s->role = role;
  int rc = 0;
  switch (kind) {
    case SC_ST_AMP: rc = load_amp(s, p, assets_dir, err, errlen); break;
    case SC_ST_CAB: rc = load_cab(s, p, assets_dir, err, errlen); break;
    case SC_ST_DELAY:
      if (role == SC_ROLE_CELL) rc = sc_delay_init(&s->delay, 2000.0f);
      break;
    case SC_ST_REVERB:
      if (role == SC_ROLE_CELL) {
        s->reverb = malloc(sizeof(sc_reverb));
        if (!s->reverb) rc = -1;
        else sc_reverb_init(s->reverb);
      }
      break;
    default: break;
  }
  if (rc) {
    sc_stage_destroy(s);
    return NULL;
  }
  if (kind == SC_ST_GATE) sc_gate_init(&s->gate, p->gate_open_db, p->gate_close_db, 50.0f, 80.0f);
  sc_stage_apply(s, p);
  return s;
}

void sc_stage_apply(sc_stage *s, const sc_preset *p) {
  switch (s->kind) {
    case SC_ST_GATE: {
      sc_gate g = s->gate;
      sc_gate_init(&s->gate, p->gate_open_db, p->gate_close_db, 50.0f, 80.0f);
      s->gate.env = g.env; /* keep the detector and gain running */
      s->gate.gain = g.gain;
      s->gate.open = g.open;
      break;
    }
    case SC_ST_AMP:
      s->amp_in = sc_db_to_lin(p->amp_input_db);
      s->amp_out = sc_db_to_lin(p->amp_output_db);
      break;
    case SC_ST_DELAY:
      if (s->role == SC_ROLE_CELL) sc_delay_set(&s->delay, p->delay_ms, p->delay_feedback, p->delay_mix);
      break;
    case SC_ST_REVERB:
      if (s->role == SC_ROLE_CELL) sc_reverb_set(s->reverb, p->reverb_size, p->reverb_damp, p->reverb_mix);
      break;
    default: break;
  }
}

int sc_stage_needs_rebuild(const sc_preset *a, const sc_preset *b, int kind) {
  if (kind == SC_ST_AMP) return strcmp(a->capture, b->capture) != 0;
  if (kind == SC_ST_CAB) return strcmp(a->ir, b->ir) != 0 || a->cab_taps != b->cab_taps;
  return 0;
}

void sc_stage_process(sc_stage *s, const float *in, float *out, int n) {
  switch (s->kind) {
    case SC_ST_GATE: sc_gate_process(&s->gate, in, out, n); return;
    case SC_ST_AMP:
      for (int i = 0; i < n; i++) s->tmp[i] = in[i] * s->amp_in;
      sc_amp_process(s->amp, s->tmp, out, n);
      for (int i = 0; i < n; i++) out[i] *= s->amp_out;
      return;
    case SC_ST_CAB:
      if (s->role == SC_ROLE_CELL)
        sc_conv_process(s->conv, in, out, n);
      else
        sc_fir_process(&s->fir, in, out, n);
      return;
    case SC_ST_DELAY:
      if (s->role == SC_ROLE_CELL) {
        sc_delay_process(&s->delay, in, out, n);
        return;
      }
      break;
    case SC_ST_REVERB:
      if (s->role == SC_ROLE_CELL) {
        sc_reverb_process(s->reverb, in, out, n);
        return;
      }
      break;
  }
  if (out != in) memcpy(out, in, (size_t)n * sizeof(float)); /* dry fallback */
}

void sc_stage_fn(void *ctx, const float *in, float *out, int n) { sc_stage_process(ctx, in, out, n); }

void sc_stage_reset(sc_stage *s) {
  switch (s->kind) {
    case SC_ST_AMP:
      sc_amp_reset(s->amp);
      sc_amp_prewarm(s->amp);
      break;
    case SC_ST_CAB:
      if (s->conv) sc_conv_reset(s->conv);
      memset(s->fir.hist, 0, sizeof(s->fir.hist));
      break;
    case SC_ST_DELAY:
      if (s->role == SC_ROLE_CELL) sc_delay_clear(&s->delay);
      break;
    case SC_ST_REVERB:
      if (s->reverb) sc_reverb_clear(s->reverb);
      break;
    default: break;
  }
}

void sc_stage_destroy(sc_stage *s) {
  if (!s) return;
  sc_amp_destroy(s->amp);
  sc_conv_destroy(s->conv);
  sc_delay_free(&s->delay);
  free(s->reverb);
  free(s);
}
