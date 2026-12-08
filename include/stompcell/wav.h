#ifndef STOMPCELL_WAV_H
#define STOMPCELL_WAV_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
  float *samples;   /* mono, downmixed if the file had more channels */
  size_t frames;
  int rate;
  int channels;     /* as found in the file */
  int bits;         /* as found in the file */
} sc_wav;

/* Read 16/24/32-bit integer or 32-bit float PCM (plain or extensible).
 * Returns 0, or -1 with a message in err. Stereo is averaged to mono. */
int sc_wav_read(const char *path, sc_wav *w, char *err, size_t errlen);
void sc_wav_free(sc_wav *w);

/* Write 24-bit PCM, `channels` copies of the mono signal (1 or 2). */
int sc_wav_write24(const char *path, const float *x, size_t frames, int rate, int channels);

#endif
