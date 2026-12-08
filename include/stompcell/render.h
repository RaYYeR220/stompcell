#ifndef STOMPCELL_RENDER_H
#define STOMPCELL_RENDER_H

/* Offline rendering with in-process cells and injected faults. The same
 * conductor and fallbacks as on the target; the cells are function calls
 * instead of processes, and faults are injected by schedule. */

#include <stddef.h>
#include <stdint.h>

#include "chain.h"

typedef enum { SC_FAULT_LATE = 0, SC_FAULT_DEAD, SC_FAULT_GARBAGE, SC_FAULT_HANG } sc_fault_kind;

typedef struct {
  int stage;
  sc_fault_kind kind;
  uint64_t from, to; /* periods, inclusive; HANG lasts until the cell is killed */
  int consumed;
} sc_fault;

#define SC_MAX_FAULTS 32
#define SC_RESTART_PERIODS 38 /* ~50 ms for a killed cell to come back */

typedef struct {
  sc_chain *chain;
  sc_fault faults[SC_MAX_FAULTS];
  int nfaults;
  float in[SC_N_STAGES][SC_BLOCK];
  uint64_t period;
  int down[SC_N_STAGES];          /* process is gone */
  uint64_t restart_at[SC_N_STAGES];
  uint64_t kills[SC_N_STAGES];
} sc_inproc;

void sc_inproc_init(sc_inproc *ip, sc_chain *chain);
/* "stage:kind@start[-end]" with times in seconds, kind in late|dead|garbage|hang. */
int sc_inproc_add_fault(sc_inproc *ip, const char *spec);
/* Call before each sc_conductor_run: restarts cells whose time has come. */
void sc_inproc_begin_period(sc_inproc *ip, uint64_t period);
extern const sc_cell_ops sc_inproc_ops;

typedef struct {
  uint64_t period;
  int stage;
  sc_health from, to;
} sc_render_event;

#define SC_MAX_EVENTS 256

typedef struct {
  uint64_t periods;
  uint64_t silent_blocks;   /* output block all zeros while the input block was not silent */
  uint64_t scrubbed;        /* non-finite samples removed by the output stage */
  float peak;
  sc_render_event events[SC_MAX_EVENTS];
  int nevents;
  sc_fsm fsm[SC_N_STAGES];
  uint64_t kills[SC_N_STAGES];
} sc_render_stats;

typedef struct {
  const char *preset_path;  /* NULL: defaults */
  const char *assets_dir;
  const char *in_path, *out_path, *report_path, *trace_path; /* report, trace may be NULL */
  const char *faults[SC_MAX_FAULTS];
  int nfaults;
  sc_fb_mode fb_mode;       /* what plays for a failed stage (SC_FB_SAME) */
} sc_render_opts;

/* 0 ok, 2 bad input (format, preset, fault spec), 1 other error. */
int sc_render_file(const sc_render_opts *o, sc_render_stats *st, char *err, size_t errlen);

#endif
