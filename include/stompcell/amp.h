#ifndef STOMPCELL_AMP_H
#define STOMPCELL_AMP_H

#include <stddef.h>

#include "sc_types.h"

/* Neural amp: one NAM A2 capture (.namb) running on the A2-Lite or A2-Full
 * engine. Create/load/prewarm are not real-time; process is (no allocation,
 * no locks, no system calls). */

typedef enum { SC_AMP_LITE = 0, SC_AMP_FULL = 1 } sc_amp_size;

typedef struct sc_amp sc_amp;

sc_amp *sc_amp_create(sc_amp_size size);
void sc_amp_destroy(sc_amp *a);

/* Load a .namb capture of this amp's size. Returns 0, or -1 if the data is
 * not a valid capture of the right size (the amp is then unchanged). */
int sc_amp_load(sc_amp *a, const void *namb, size_t len);

/* Clear the history; then run silence through the receptive field so the
 * first real block starts without a transient. */
void sc_amp_reset(sc_amp *a);
void sc_amp_prewarm(sc_amp *a);

/* Process n <= SC_BLOCK samples. Larger n is clamped to SC_BLOCK. */
void sc_amp_process(sc_amp *a, const float *in, float *out, int n);

int sc_amp_loaded(const sc_amp *a);
sc_amp_size sc_amp_get_size(const sc_amp *a);

#endif
