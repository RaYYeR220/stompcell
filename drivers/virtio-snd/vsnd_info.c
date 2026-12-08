/*
 * vsnd-info: talk to a virtio-sound PCI device directly, without io-snd.
 *
 *   vsnd-info [-i index] [-m auto|msix|intx|poll]     list the device's streams
 *   vsnd-info ... -p SECONDS [-f HZ]                    play a sine (S16, 48 kHz, stereo)
 *   vsnd-info ... -c SECONDS -o FILE.wav                capture (S16, 48 kHz, stereo)
 *
 * Useful to check the device and the transport before starting io-snd. It
 * polls the queues, so it needs no interrupt. Do not run it while io-snd owns
 * the device.
 *
 * SPDX-License-Identifier: MIT
 */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "vsnd.h"

#define RATE 48000u
#define CH 2u
#define PERIOD_FRAMES 480u /* 10 ms */
#define PERIOD_BYTES (PERIOD_FRAMES * CH * 2u)
#define NPERIODS 4u

static const char *fmt_names[] = {"IMA_ADPCM", "MU_LAW", "A_LAW", "S8",  "U8",    "S16",    "U16",
                                  "S18_3",     "U18_3",  "S20_3", "U20_3", "S24_3", "U24_3", "S20",
                                  "U20",       "S24",    "U24",   "S32",  "U32",   "FLOAT", "FLOAT64"};

static uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void nap_us(long us) {
  const struct timespec ts = {0, us * 1000};
  nanosleep(&ts, NULL);
}

static int find_stream(const vsnd_dev_t *d, uint8_t dir) {
  for (uint32_t i = 0; i < d->streams && i < VSND_MAX_STREAMS; i++)
    if (d->info[i].direction == dir) return (int)i;
  return -1;
}

static int run_cmd(vsnd_dev_t *d, uint32_t code, uint32_t sid, const char *what) {
  const int st = vsnd_pcm_cmd(d, code, sid);
  if (st != VIRTIO_SND_S_OK) fprintf(stderr, "vsnd-info: %s: %s\n", what, vsnd_status_str(st));
  return st == VIRTIO_SND_S_OK ? 0 : -1;
}

static int setup(vsnd_dev_t *d, int sid) {
  const int st = vsnd_pcm_set_params(d, (uint32_t)sid, PERIOD_BYTES * NPERIODS, PERIOD_BYTES, CH, VSND_FMT_S16,
                                     (uint8_t)vsnd_rate_index(RATE));
  if (st != VIRTIO_SND_S_OK) {
    fprintf(stderr, "vsnd-info: SET_PARAMS: %s\n", vsnd_status_str(st));
    return -1;
  }
  return run_cmd(d, VIRTIO_SND_R_PCM_PREPARE, (uint32_t)sid, "PREPARE");
}

static int play(vsnd_dev_t *d, int sid, double seconds, double hz) {
  vsnd_xfer_t *x[NPERIODS];
  for (unsigned i = 0; i < NPERIODS; i++) {
    x[i] = vsnd_xfer_get(d);
    if (!x[i] || vsnd_xfer_rx_area(d, x[i], PERIOD_BYTES) != 0) return -1;
  }
  if (setup(d, sid)) return -1;
  const unsigned total = (unsigned)(seconds * RATE / PERIOD_FRAMES);
  unsigned made = 0, done = 0, errors = 0;
  double ph = 0.0;
  const double step = 2.0 * M_PI * hz / RATE;
  /* fill and queue every period, start, then refill each one as it returns */
  for (unsigned i = 0; i < NPERIODS && made < total; i++) {
    int16_t *s = (int16_t *)x[i]->data;
    for (unsigned f = 0; f < PERIOD_FRAMES; f++, ph += step) s[2 * f] = s[2 * f + 1] = (int16_t)lrint(16384.0 * sin(ph));
    vsnd_tx_queue(d, x[i], (uint32_t)sid, x[i]->data_pa, PERIOD_BYTES);
    made++;
  }
  vq_kick(&d->txq);
  if (run_cmd(d, VIRTIO_SND_R_PCM_START, (uint32_t)sid, "START")) return -1;
  const uint64_t t0 = now_ns();
  while (done < total) {
    uint32_t len;
    vsnd_xfer_t *y;
    bool kick = false;
    while ((y = vq_get_used(&d->txq, &len)) != NULL) {
      done++;
      if (y->status != VIRTIO_SND_S_OK) errors++;
      if (made < total) {
        int16_t *s = (int16_t *)y->data;
        for (unsigned f = 0; f < PERIOD_FRAMES; f++, ph += step) s[2 * f] = s[2 * f + 1] = (int16_t)lrint(16384.0 * sin(ph));
        vsnd_tx_queue(d, y, (uint32_t)sid, y->data_pa, PERIOD_BYTES);
        made++;
        kick = true;
      }
    }
    if (kick) vq_kick(&d->txq);
    if (now_ns() - t0 > (uint64_t)((seconds + 5.0) * 1e9)) break;
    nap_us(1000);
  }
  const double el = (double)(now_ns() - t0) / 1e9;
  run_cmd(d, VIRTIO_SND_R_PCM_STOP, (uint32_t)sid, "STOP");
  run_cmd(d, VIRTIO_SND_R_PCM_RELEASE, (uint32_t)sid, "RELEASE");
  while (vq_get_used(&d->txq, NULL)) {
  }
  printf("played %u/%u periods of %u frames in %.3f s (%.1f frames/s), status errors %u\n", done, total,
         PERIOD_FRAMES, el, done * PERIOD_FRAMES / el, errors);
  return done == total ? 0 : -1;
}

static void put_le(FILE *f, uint32_t v, int n) {
  for (int i = 0; i < n; i++) fputc((int)((v >> (8 * i)) & 0xff), f);
}

static int capture(vsnd_dev_t *d, int sid, double seconds, const char *path) {
  FILE *f = fopen(path, "wb");
  if (!f) {
    perror(path);
    return -1;
  }
  fwrite("RIFF\0\0\0\0WAVEfmt ", 1, 16, f);
  put_le(f, 16, 4);
  put_le(f, 1, 2);
  put_le(f, CH, 2);
  put_le(f, RATE, 4);
  put_le(f, RATE * CH * 2, 4);
  put_le(f, CH * 2, 2);
  put_le(f, 16, 2);
  fwrite("data\0\0\0\0", 1, 8, f);

  if (setup(d, sid)) return -1;
  for (unsigned i = 0; i < NPERIODS; i++) {
    vsnd_xfer_t *x = vsnd_xfer_get(d);
    if (!x || vsnd_xfer_rx_area(d, x, PERIOD_BYTES) != 0) return -1;
    vsnd_rx_queue(d, x, (uint32_t)sid, PERIOD_BYTES);
  }
  vq_kick(&d->rxq);
  if (run_cmd(d, VIRTIO_SND_R_PCM_START, (uint32_t)sid, "START")) return -1;
  const unsigned total = (unsigned)(seconds * RATE / PERIOD_FRAMES);
  unsigned got = 0, short_ = 0;
  uint32_t bytes = 0;
  const uint64_t t0 = now_ns();
  while (got < total && now_ns() - t0 < (uint64_t)((seconds + 5.0) * 1e9)) {
    uint32_t len;
    vsnd_xfer_t *x;
    bool kick = false;
    while ((x = vq_get_used(&d->rxq, &len)) != NULL) {
      const uint32_t n = len >= 8 ? len - 8 : 0;
      if (n != PERIOD_BYTES) short_++;
      fwrite(x->data, 1, n, f);
      bytes += n;
      got++;
      vsnd_rx_queue(d, x, (uint32_t)sid, PERIOD_BYTES);
      kick = true;
    }
    if (kick) vq_kick(&d->rxq);
    nap_us(1000);
  }
  const double el = (double)(now_ns() - t0) / 1e9;
  run_cmd(d, VIRTIO_SND_R_PCM_STOP, (uint32_t)sid, "STOP");
  run_cmd(d, VIRTIO_SND_R_PCM_RELEASE, (uint32_t)sid, "RELEASE");
  while (vq_get_used(&d->rxq, NULL)) {
  }
  fseek(f, 4, SEEK_SET);
  put_le(f, 36 + bytes, 4);
  fseek(f, 40, SEEK_SET);
  put_le(f, bytes, 4);
  fclose(f);
  printf("captured %u periods (%u bytes, %u short) in %.3f s into %s\n", got, bytes, short_, el, path);
  return got == total ? 0 : -1;
}

int main(int argc, char **argv) {
  unsigned idx = 0;
  vsnd_irq_mode_t mode = VSND_IRQ_POLL;
  double play_s = 0, cap_s = 0, hz = 1000.0;
  const char *out = NULL;
  int opt;
  while ((opt = getopt(argc, argv, "i:m:p:c:o:f:")) != -1) {
    switch (opt) {
      case 'i': idx = (unsigned)atoi(optarg); break;
      case 'm':
        mode = !strcmp(optarg, "msix")   ? VSND_IRQ_MSIX
               : !strcmp(optarg, "intx") ? VSND_IRQ_INTX
               : !strcmp(optarg, "auto") ? VSND_IRQ_AUTO
                                         : VSND_IRQ_POLL;
        break;
      case 'p': play_s = atof(optarg); break;
      case 'c': cap_s = atof(optarg); break;
      case 'o': out = optarg; break;
      case 'f': hz = atof(optarg); break;
      default:
        fprintf(stderr, "usage: vsnd-info [-i index] [-m auto|msix|intx|poll] [-p sec [-f hz]] [-c sec -o file.wav]\n");
        return 2;
    }
  }
  vsnd_dev_t d;
  const char *why = "";
  int rc = vsnd_open(&d, idx, mode, &why);
  if (rc) {
    fprintf(stderr, "vsnd-info: %s (%s)%s%s\n", why, strerror(rc), d.irq_note[0] ? ": " : "", d.irq_note);
    return 1;
  }
  if (d.irq_note[0]) printf("note: %s\n", d.irq_note);
  static const char *modes[] = {"auto", "msix", "intx", "poll"};
  printf("virtio-sound at PCI %x:%x.%x  caps via %s  irq %s (%d)  queues %u\n", (d.vp.bdf >> 8) & 0xff,
         (d.vp.bdf >> 3) & 0x1f, d.vp.bdf & 7, d.vp.cap_method, modes[d.irq_mode], d.irq, d.vp.num_queues);
  printf("dma arena %zu KiB at 0x%llx  jacks %u  streams %u  chmaps %u\n", d.arena.size / 1024,
         (unsigned long long)d.arena.pa, d.jacks, d.streams, d.chmaps);
  for (uint32_t i = 0; i < d.streams && i < VSND_MAX_STREAMS; i++) {
    const vsnd_pcm_info_t *in = &d.info[i];
    printf("stream %u: %s  channels %u..%u  features 0x%x  formats", i,
           in->direction == VIRTIO_SND_D_OUTPUT ? "output" : "input ", in->channels_min, in->channels_max,
           in->features);
    for (int b = 0; b < 21; b++)
      if (in->formats & (1ull << b)) printf(" %s", fmt_names[b]);
    printf("  rates");
    for (int b = 0; b < VSND_NUM_RATES; b++)
      if (in->rates & (1ull << b)) printf(" %u", vsnd_rate_hz[b]);
    printf("\n");
  }
  rc = 0;
  if (play_s > 0) {
    const int sid = find_stream(&d, VIRTIO_SND_D_OUTPUT);
    rc |= sid < 0 ? -1 : play(&d, sid, play_s, hz);
  }
  if (cap_s > 0) {
    const int sid = find_stream(&d, VIRTIO_SND_D_INPUT);
    rc |= sid < 0 || !out ? -1 : capture(&d, sid, cap_s, out);
  }
  vsnd_close(&d);
  return rc ? 1 : 0;
}
