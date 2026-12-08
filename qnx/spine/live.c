/* Live mode: capture from and play to an io-snd PCM device, one block at a
 * time; the capture read paces the loop. */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spine.h"

#ifdef SC_HAVE_ALSA
#include <alsa/asoundlib.h>

static volatile sig_atomic_t g_quit;
static void on_sig(int sig) {
  (void)sig;
  g_quit = 1;
}

/* Buffering per direction, 4 ms unless SC_LIVE_LATENCY_US says otherwise
 * (a virtual sound card under QEMU delivers audio in bursts and needs more). */
static unsigned live_latency_us(void) {
  const char *e = getenv("SC_LIVE_LATENCY_US");
  const long v = e ? strtol(e, NULL, 10) : 0;
  return v >= 1000 && v <= 500000 ? (unsigned)v : 4000u;
}

static int open_pcm(snd_pcm_t **pcm, const char *dev, snd_pcm_stream_t dir, unsigned latency_us) {
  int rc = snd_pcm_open(pcm, dev, dir, 0);
  if (rc < 0) return rc;
  /* 2 channels, 16-bit, 48 kHz */
  return snd_pcm_set_params(*pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, SC_RATE, 1, latency_us);
}

/* snd_pcm_recover() handles -EPIPE and -ESTRPIPE; io-snd reports a capture
 * overrun to the reader as -EIO, which needs a fresh prepare. */
static void recover(snd_pcm_t *pcm, int err) {
  if (snd_pcm_recover(pcm, err, 1) < 0) snd_pcm_prepare(pcm);
}

int sc_spine_live(sc_spine *s, const char *device) {
  const char *dev = device ? device : "default";
  snd_pcm_t *cap = NULL, *play = NULL;
  int rc;
  const unsigned latency_us = live_latency_us();
  if ((rc = open_pcm(&play, dev, SND_PCM_STREAM_PLAYBACK, latency_us)) < 0 ||
      (rc = open_pcm(&cap, dev, SND_PCM_STREAM_CAPTURE, latency_us)) < 0) {
    fprintf(stderr, "spine: audio device '%s': %s\n", dev, snd_strerror(rc));
    return 1;
  }
  snd_pcm_uframes_t pbuf = 0, pper = 0, cbuf = 0, cper = 0;
  snd_pcm_get_params(play, &pbuf, &pper);
  snd_pcm_get_params(cap, &cbuf, &cper);
  fprintf(stderr, "spine: live on '%s': playback buffer %lu period %lu, capture buffer %lu period %lu frames\n", dev,
          (unsigned long)pbuf, (unsigned long)pper, (unsigned long)cbuf, (unsigned long)cper);
  unsigned long cap_xruns = 0, play_xruns = 0;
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
      cap_xruns++;
      recover(cap, (int)got);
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
    if (put < 0) {
      play_xruns++;
      recover(play, (int)put);
    }
    const uint64_t t1 = sc_now_ns();
    if (t1 > t0 + SC_PERIOD_NS) atomic_fetch_add(&s->shm->overruns, 1);
    sc_spine_record(s, p, t0, &rep, out, SC_BLOCK, t1 - t0);
    p++;
  }
  atomic_store(&s->shm->mode, 0u);
  fprintf(stderr, "spine: live stopped after %llu blocks, %lu capture and %lu playback xruns\n",
          (unsigned long long)p, cap_xruns, play_xruns);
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
