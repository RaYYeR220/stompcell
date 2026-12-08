#ifndef STOMPCELL_SC_TYPES_H
#define STOMPCELL_SC_TYPES_H

/* Fixed audio format of the whole engine. */
#define SC_RATE 48000
#define SC_BLOCK 64

/* One block lasts SC_BLOCK / SC_RATE seconds = 1333.33 us. */
#define SC_PERIOD_NS 1333333ULL

typedef float sc_sample;

#endif
