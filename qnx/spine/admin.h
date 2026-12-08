#ifndef STOMPCELL_ADMIN_H
#define STOMPCELL_ADMIN_H

#include <stdint.h>

#include "sc_shm.h"

typedef struct {
  sc_shm *shm;
  const char *cell_path;   /* stompcell-cell binary */
  const char *assets_dir;
  uint64_t restart_delay_ns; /* wait before starting a cell again */
} sc_admin_cfg;

int sc_admin_start(const sc_admin_cfg *cfg);
void sc_admin_stop(void);

#endif
