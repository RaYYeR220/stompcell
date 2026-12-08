#ifndef STOMPCELL_PRESET_H
#define STOMPCELL_PRESET_H

#include <stddef.h>

#define SC_NAME_MAX 64

typedef struct {
  char name[SC_NAME_MAX];
  char capture[SC_NAME_MAX]; /* assets/captures/<capture>.{lite,full}.namb */
  char ir[SC_NAME_MAX];      /* assets/irs/<ir>.wav */
  float gate_open_db, gate_close_db;
  float amp_input_db, amp_output_db;
  int cab_taps;
  float delay_ms, delay_feedback, delay_mix;
  float reverb_size, reverb_damp, reverb_mix;
  float out_db;
} sc_preset;

void sc_preset_defaults(sc_preset *p);
/* "key = value" lines; '#' starts a comment. Returns 0, or -1 with
 * "line N: ..." in err for an unknown key or a bad value. */
int sc_preset_parse(sc_preset *p, const char *text, char *err, size_t errlen);
int sc_preset_load(sc_preset *p, const char *path, char *err, size_t errlen);
/* Set one key (same names as the file format). Returns 0 or -1. */
int sc_preset_set(sc_preset *p, const char *key, const char *value);
/* Read one key as text. Returns 0 or -1. */
int sc_preset_get(const sc_preset *p, const char *key, char *out, size_t outlen);
/* Write the whole preset in file format. Returns bytes written or -1. */
int sc_preset_format(const sc_preset *p, char *buf, size_t len);
/* NULL-terminated list of keys, in file order. */
const char *const *sc_preset_keys(void);

#endif
