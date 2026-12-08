#ifndef STOMPCELL_SC_SHM_H
#define STOMPCELL_SC_SHM_H

#include "sc_ipc.h"

/* Spine only: create (replacing any stale object) and zero the segment. */
sc_shm *sc_shm_create(void);
/* Cells, control and bridge processes: map the spine's segment. */
sc_shm *sc_shm_open_existing(int writable);

/* Preset access with a sequence counter: the control process is the only
 * writer; readers retry while a write is in progress. */
int sc_shm_read_preset(const sc_shm *m, sc_preset *out, uint32_t *gen_out);
void sc_shm_write_preset(sc_shm *m, const sc_preset *p);

void sc_shm_event(sc_shm *m, uint64_t t_ns, uint64_t period, int stage, int from, int to);

#endif
