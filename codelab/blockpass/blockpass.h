#ifndef BLOCKPASS_H
#define BLOCKPASS_H

#include <stdint.h>

#define BP_NAME "blockpass"
#define BP_BLOCK 64                /* samples per block */
#define BP_PERIOD_NS 1333333ull    /* 64 samples at 48 kHz */

#define BP_READY 1
#define BP_DONE 2

/* worker -> spine */
typedef struct {
  uint32_t type;
  uint32_t pad;
  uint64_t seq;
  float samples[BP_BLOCK];
} bp_msg;

/* spine -> worker (the reply) */
typedef struct {
  uint64_t seq;
  float samples[BP_BLOCK];
} bp_block;

#endif
