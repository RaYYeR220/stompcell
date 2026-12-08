#ifndef STOMPCELL_ADMIN_H
#define STOMPCELL_ADMIN_H

#include <stdint.h>

#include "sc_shm.h"

typedef struct {
  sc_shm *shm;
  const char *cell_path;   /* stompcell-cell binary */
  const char *assets_dir;
  uint64_t restart_delay_ns; /* wait before starting a cell again */
  int cpu;                   /* core the cells run on (same as the spine), -1 = any */
  uint64_t budget_ns[SC_N_STAGES]; /* per-block CPU budget of each cell */
} sc_admin_cfg;

int sc_admin_start(const sc_admin_cfg *cfg);
void sc_admin_stop(void);

#endif
