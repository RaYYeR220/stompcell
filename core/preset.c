#include "stompcell/preset.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { K_STR, K_FLOAT, K_INT } ktype;
typedef struct {
  const char *key;
  ktype type;
  size_t off;
  float lo, hi;
} kdef;

#define F(k, field, lo, hi) {k, K_FLOAT, offsetof(sc_preset, field), lo, hi}
static const kdef KEYS[] = {
    {"name", K_STR, offsetof(sc_preset, name), 0, 0},
    {"capture", K_STR, offsetof(sc_preset, capture), 0, 0},
    {"ir", K_STR, offsetof(sc_preset, ir), 0, 0},
    F("gate.open_db", gate_open_db, -120.0f, 0.0f),
    F("gate.close_db", gate_close_db, -120.0f, 0.0f),
    F("amp.input_db", amp_input_db, -40.0f, 40.0f),
    F("amp.output_db", amp_output_db, -40.0f, 40.0f),
    {"cab.taps", K_INT, offsetof(sc_preset, cab_taps), 64, 8192},
    F("delay.ms", delay_ms, 1.0f, 2000.0f),
    F("delay.feedback", delay_feedback, 0.0f, 0.95f),
    F("delay.mix", delay_mix, 0.0f, 1.0f),
    F("reverb.size", reverb_size, 0.0f, 1.0f),
    F("reverb.damp", reverb_damp, 0.0f, 1.0f),
    F("reverb.mix", reverb_mix, 0.0f, 1.0f),
    F("out.db", out_db, -60.0f, 12.0f),
};
#undef F
#define NKEYS (sizeof(KEYS) / sizeof(KEYS[0]))

const char *const *sc_preset_keys(void) {
  static const char *names[NKEYS + 1];
  if (!names[0])
    for (size_t i = 0; i < NKEYS; i++) names[i] = KEYS[i].key;
  return names;
}

void sc_preset_defaults(sc_preset *p) {
  memset(p, 0, sizeof(*p));
  snprintf(p->name, sizeof(p->name), "default");
  snprintf(p->capture, sizeof(p->capture), "deluxe");
  snprintf(p->ir, sizeof(p->ir), "celestion");
  p->gate_open_db = -60.0f;
  p->gate_close_db = -70.0f;
  p->amp_input_db = 0.0f;
  p->amp_output_db = 0.0f;
  p->cab_taps = 4096;
  p->delay_ms = 380.0f;
  p->delay_feedback = 0.3f;
  p->delay_mix = 0.0f;
  p->reverb_size = 0.5f;
  p->reverb_damp = 0.5f;
  p->reverb_mix = 0.15f;
  p->out_db = 0.0f;
}

static const kdef *find(const char *key) {
  for (size_t i = 0; i < NKEYS; i++)
    if (!strcmp(KEYS[i].key, key)) return &KEYS[i];
  return NULL;
}

static int valid_name(const char *v) {
  if (!*v || strlen(v) >= SC_NAME_MAX) return 0;
  for (const char *c = v; *c; c++)
    if (!(isalnum((unsigned char)*c) || *c == '-' || *c == '_' || *c == '.' || *c == ' ')) return 0;
  return strstr(v, "..") == NULL;
}

int sc_preset_set(sc_preset *p, const char *key, const char *value) {
  const kdef *k = find(key);
  if (!k) return -1;
  char *base = (char *)p + k->off;
  if (k->type == K_STR) {
    if (!valid_name(value)) return -1;
    snprintf(base, SC_NAME_MAX, "%s", value);
    return 0;
  }
  char *end;
  errno = 0;
  double v = strtod(value, &end);
  while (*end && isspace((unsigned char)*end)) end++;
  if (errno || end == value || *end || !isfinite(v) || v < k->lo || v > k->hi) return -1;
  if (k->type == K_INT) {
    if (v != floor(v)) return -1;
    *(int *)base = (int)v;
  } else {
    *(float *)base = (float)v;
  }
  return 0;
}

int sc_preset_get(const sc_preset *p, const char *key, char *out, size_t outlen) {
  const kdef *k = find(key);
  if (!k) return -1;
  const char *base = (const char *)p + k->off;
  if (k->type == K_STR)
    snprintf(out, outlen, "%s", base);
  else if (k->type == K_INT)
    snprintf(out, outlen, "%d", *(const int *)base);
  else
    snprintf(out, outlen, "%g", (double)*(const float *)base);
  return 0;
}

static char *trim(char *s) {
  while (isspace((unsigned char)*s)) s++;
  char *e = s + strlen(s);
  while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
  return s;
}

int sc_preset_parse(sc_preset *p, const char *text, char *err, size_t errlen) {
  sc_preset tmp = *p;
  char line[256];
  int lineno = 0;
  const char *s = text;
  while (*s) {
    const char *nl = strchr(s, '\n');
    size_t len = nl ? (size_t)(nl - s) : strlen(s);
    lineno++;
    if (len >= sizeof(line)) {
      snprintf(err, errlen, "line %d: too long", lineno);
      return -1;
    }
    memcpy(line, s, len);
    line[len] = 0;
    s += len + (nl ? 1 : 0);
    char *hash = strchr(line, '#');
    if (hash) *hash = 0;
    char *t = trim(line);
    if (!*t) continue;
    char *eq = strchr(t, '=');
    if (!eq) {
      snprintf(err, errlen, "line %d: expected key = value", lineno);
      return -1;
    }
    *eq = 0;
    char *key = trim(t), *val = trim(eq + 1);
    if (!find(key)) {
      snprintf(err, errlen, "line %d: unknown key '%s'", lineno, key);
      return -1;
    }
    if (sc_preset_set(&tmp, key, val) != 0) {
      snprintf(err, errlen, "line %d: bad value for %s: '%s'", lineno, key, val);
      return -1;
    }
  }
  *p = tmp;
  return 0;
}

int sc_preset_load(sc_preset *p, const char *path, char *err, size_t errlen) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    snprintf(err, errlen, "%s: cannot open", path);
    return -1;
  }
  char buf[8192];
  size_t n = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[n] = 0;
  return sc_preset_parse(p, buf, err, errlen);
}

int sc_preset_format(const sc_preset *p, char *buf, size_t len) {
  size_t used = 0;
  for (size_t i = 0; i < NKEYS; i++) {
    char v[SC_NAME_MAX];
    sc_preset_get(p, KEYS[i].key, v, sizeof(v));
    int w = snprintf(buf + used, len - used, "%s = %s\n", KEYS[i].key, v);
    if (w < 0 || (size_t)w >= len - used) return -1;
    used += (size_t)w;
  }
  return (int)used;
}
