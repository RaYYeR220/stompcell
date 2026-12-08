#ifndef STOMPCELL_SC_IPC_H
#define STOMPCELL_SC_IPC_H

/* Spine <-> cell protocol on QNX: send / receive / reply.
 *
 * - The spine creates the shared-memory object SC_SHM_NAME and a channel with
 *   _NTO_CHF_DISCONNECT | _NTO_CHF_FIXED_PRIORITY, registered as SC_RT_NAME.
 * - A cell maps the object, opens the name and sends SC_MSG_READY. It stays
 *   REPLY-blocked until the spine replies with the next block to process
 *   (SC_CMD_GO + block number); the input is already in shared memory. The
 *   cell processes, writes its output to shared memory, and sends
 *   SC_MSG_DONE for that block, which again blocks it until its next block.
 * - A busy cell (still working on an old block) has no pending receive id, so
 *   the spine cannot hand it a new block: that block is LATE and the
 *   spine's fallback plays it.
 * - When a cell process dies its connection closes and the spine receives
 *   _PULSE_CODE_DISCONNECT; the cell is DEAD, and the spine's admin thread
 *   starts a new process, which announces itself with SC_MSG_READY.
 * - The fixed-priority channel keeps the spine at SC_PRIO_SPINE: receiving a
 *   cell's message does not drop it to the cell's priority.
 */

#include <stdatomic.h>
#include <stdint.h>
#include <sys/types.h>

#include "stompcell/chain.h"
#include "stompcell/conductor.h"
#include "stompcell/preset.h"
#include "stompcell/sc_types.h"

#define SC_SHM_NAME "/stompcell"
#define SC_RT_NAME "stompcell/rt"
#define SC_SHM_MAGIC 0x53434C4Cu /* "SCLL" */
#define SC_SHM_VERSION 1

#define SC_PRIO_SPINE 60
#define SC_PRIO_CELL 50
#define SC_PRIO_CELL_EXHAUSTED 8 /* sporadic low priority once a cell spent its budget */
#define SC_PRIO_ADMIN 20

/* cell -> spine */
#define SC_MSG_READY 0x5301 /* first message of a new cell process */
#define SC_MSG_DONE 0x5302  /* finished block `period` */

typedef struct {
  uint16_t type;
  uint16_t stage;
  int32_t pid;
  uint64_t period; /* DONE: the block just finished */
  uint64_t proc_ns; /* the cell's own processing time for that block */
} sc_cell_msg;

/* spine -> cell (reply) */
#define SC_CMD_GO 1
#define SC_CMD_EXIT 2

typedef struct {
  int32_t cmd;
  uint32_t preset_gen; /* apply the shared preset first if this changed */
  uint64_t period;
} sc_cell_cmd;

/* Fault switches flipped by tests, the demo and the control process. A new
 * cell process always starts with SC_CF_NONE. */
typedef enum {
  SC_CF_NONE = 0,
  SC_CF_LATE,    /* sleep 3 ms before answering */
  SC_CF_HANG,    /* spin forever (until killed) */
  SC_CF_GARBAGE, /* answer with NaN and 1e30 in the block */
  SC_CF_CRASH    /* write through a NULL pointer: the process dies with SIGSEGV */
} sc_cell_fault;

typedef enum { SC_LINK_ABSENT = 0, SC_LINK_STARTING, SC_LINK_CONNECTED, SC_LINK_GONE } sc_cell_link;

typedef struct {
  _Alignas(64) float in[SC_BLOCK];
  float out[SC_BLOCK];
  _Atomic uint32_t fault;     /* sc_cell_fault */
  _Atomic uint32_t link;      /* sc_cell_link */
  _Atomic int32_t pid;
  _Atomic uint32_t starts;    /* processes started for this stage */
  _Atomic uint64_t last_ns;   /* the cell's own time for its last block */
  _Atomic uint64_t max_ns;
  _Atomic uint64_t kill_req;  /* control process asks the spine to SIGKILL this cell */
  _Atomic uint64_t rtt_last_ns; /* spine's view: block handed over -> result back */
  _Atomic uint64_t rtt_max_ns;
  _Atomic uint32_t kills;     /* times the spine killed this cell as hung */
} sc_shm_cell;

typedef struct {
  uint64_t period;
  uint8_t res[SC_N_STAGES];    /* sc_result */
  uint8_t health[SC_N_STAGES]; /* sc_health */
  uint16_t spine_us;           /* spine time for this block, microseconds */
  uint16_t wake_us;            /* how late the block started (pacing) */
  uint16_t rtt_us[SC_N_STAGES]; /* hand-over to result, per cell (0 = not asked or no result) */
  float rms;                   /* output block RMS */
} sc_trace_rec;

#define SC_TRACE_LEN 8192 /* ~11 s of blocks */

typedef struct {
  uint64_t t_ns;
  uint64_t period;
  uint8_t stage, from, to, pad;
} sc_event_rec;

#define SC_EVENT_LEN 256
#define SC_PCM_RING (SC_RATE * 4) /* 4 s of output */

typedef struct {
  uint32_t magic, version;
  _Atomic uint32_t preset_gen; /* odd while the control process writes */
  sc_preset preset;
  sc_shm_cell cell[SC_N_STAGES];

  /* telemetry, written by the spine */
  _Atomic uint64_t period;
  _Atomic uint64_t silent_blocks;
  _Atomic uint64_t scrubbed;
  _Atomic uint64_t spine_max_ns;
  _Atomic uint64_t overruns;   /* blocks the spine itself finished after the next one was due */
  _Atomic uint32_t mode;       /* 0 idle, 1 live, 2 render, 3 loop */
  _Atomic int32_t spine_pid;
  sc_fsm fsm[SC_N_STAGES];     /* copied after every block */
  sc_trace_rec trace[SC_TRACE_LEN];
  _Atomic uint32_t trace_head;
  sc_event_rec events[SC_EVENT_LEN];
  _Atomic uint32_t event_head;

  /* output audio for listeners (loop mode): mono int16 at SC_RATE */
  _Atomic uint64_t pcm_write; /* samples written since start */
  int16_t pcm[SC_PCM_RING];
} sc_shm;

#endif
