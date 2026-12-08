/* Live mode: capture from and play to an io-snd PCM device, one block at a
 * time; the capture read paces the loop. */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

#include "spine.h"

#ifdef SC_HAVE_ALSA
#include <alsa/asoundlib.h>

static volatile sig_atomic_t g_quit;
static void on_sig(int sig) {
  (void)sig;
  g_quit = 1;
}

static int open_pcm(snd_pcm_t **pcm, const char *dev, snd_pcm_stream_t dir) {
  int rc = snd_pcm_open(pcm, dev, dir, 0);
  if (rc < 0) return rc;
  /* 2 channels, 16-bit, 48 kHz, ~4 ms of buffering */
  return snd_pcm_set_params(*pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, SC_RATE, 1, 4000);
}

int sc_spine_live(sc_spine *s, const char *device) {
  const char *dev = device ? device : "default";
  snd_pcm_t *cap = NULL, *play = NULL;
  int rc;
  if ((rc = open_pcm(&play, dev, SND_PCM_STREAM_PLAYBACK)) < 0 ||
      (rc = open_pcm(&cap, dev, SND_PCM_STREAM_CAPTURE)) < 0) {
    fprintf(stderr, "spine: audio device '%s': %s\n", dev, snd_strerror(rc));
    return 1;
  }
  signal(SIGINT, on_sig);
  signal(SIGTERM, on_sig);
  atomic_store(&s->shm->mode, 1u);
  int16_t ibuf[SC_BLOCK * 2], obuf[SC_BLOCK * 2];
  float in[SC_BLOCK], mid[SC_BLOCK], out[SC_BLOCK];
  memset(obuf, 0, sizeof(obuf));
  for (int i = 0; i < 4; i++) snd_pcm_writei(play, obuf, SC_BLOCK); /* prime the output */
  uint64_t p = 0;
  while (!g_quit) {
    snd_pcm_sframes_t got = snd_pcm_readi(cap, ibuf, SC_BLOCK);
    if (got < 0) {
      snd_pcm_recover(cap, (int)got, 1);
      continue;
    }
    const uint64_t t0 = sc_now_ns();
    double e = 0.0;
    for (int i = 0; i < SC_BLOCK; i++) {
      in[i] = i < got ? (ibuf[2 * i] + ibuf[2 * i + 1]) / 65536.0f : 0.0f;
      e += (double)in[i] * in[i];
    }
    s->in_rms_last = (float)sqrt(e / SC_BLOCK);
    sc_rt_drain(&s->rt);
    sc_period_report rep;
    sc_conductor_run(&s->chain->conductor, in, mid, SC_BLOCK, p, t0, &sc_rt_ops, &s->rt, &rep);
    atomic_fetch_add(&s->shm->scrubbed, (uint64_t)sc_chain_post(s->chain, mid, out, SC_BLOCK));
    for (int i = 0; i < SC_BLOCK; i++) {
      int v = (int)lrintf(out[i] * 32767.0f);
      obuf[2 * i] = obuf[2 * i + 1] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    snd_pcm_sframes_t put = snd_pcm_writei(play, obuf, SC_BLOCK);
    if (put < 0) snd_pcm_recover(play, (int)put, 1);
    const uint64_t t1 = sc_now_ns();
    if (t1 > t0 + SC_PERIOD_NS) atomic_fetch_add(&s->shm->overruns, 1);
    sc_spine_record(s, p, t0, &rep, out, SC_BLOCK, t1 - t0);
    p++;
  }
  atomic_store(&s->shm->mode, 0u);
  snd_pcm_close(cap);
  snd_pcm_close(play);
  return 0;
}
#else
int sc_spine_live(sc_spine *s, const char *device) {
  (void)s;
  (void)device;
  fprintf(stderr, "spine: built without audio support (no io-snd headers)\n");
  return 1;
}
#endif
