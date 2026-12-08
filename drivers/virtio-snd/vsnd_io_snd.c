/*
 * sndrv-ctrl-virtio_snd.so: io-snd (QNX 8.0) driver for virtio-sound PCI
 * devices, e.g. QEMU's virtio-sound-pci.
 *
 * One PCM device with a playback subchannel (the first output stream) and a
 * capture subchannel (the first input stream).
 *
 * io-snd hands the driver a ring of nfrags fragments; one fragment is one
 * virtio period. Playback is zero-copy: each I/O message points the device
 * at a fragment of io-snd's DMA buffer, and up to `ahead` fragments are at
 * the device at any time, like a DMA engine that prefetches. Capture
 * bounces through the driver's own DMA arena: the device fills period-sized
 * buffers that are copied into the ring as they complete. Completions come
 * from the interrupt (MSI-X or INTx) or, without one, from a polling thread;
 * each completed period is one dma_interrupt() to io-snd.
 *
 * SPDX-License-Identifier: MIT
 */
struct vsnd_card;
struct vsnd_stream;
#define HW_CONTEXT_T struct vsnd_card
#define PCM_SUBCHN_CONTEXT_T struct vsnd_stream
#include <snd/audio_driver.h>

#include <inttypes.h>
#include <stdbool.h>
#include <time.h>

#include "vsnd.h"

#define RX_MAX 32u

enum stream_state {
  ST_FREE,     /* no subchannel */
  ST_SET,      /* SET_PARAMS done */
  ST_PREPARED, /* PREPARE done; capture buffers queued */
  ST_RUNNING,  /* START done */
  ST_RELEASED, /* stopped and RELEASEd: no buffers at the device */
};

struct vsnd_stream {
  struct vsnd_card *card;
  bool playback;
  int sid; /* virtio stream id, -1 if the device has none */
  ado_pcm_cap_t caps;
  ado_pcm_hw_t funcs;
  ado_pcm_subchn_t *subchn;
  enum stream_state state;
  int8_t *buf; /* io-snd's ring */
  uint64_t buf_pa;
  uint32_t frag, nfrags;
  uint32_t done;     /* periods completed since prepare */
  uint32_t next;     /* next fragment to hand to the device (playback) */
  uint32_t inflight; /* I/O messages at the device */
  uint32_t ahead;    /* playback: fragments kept at the device */
  vsnd_xfer_t *rx[RX_MAX];
  uint32_t nrx;
  /* statistics, reported when the subchannel is released */
  uint64_t periods, bad_status, short_periods, stalls;
};

struct vsnd_card {
  ado_card_t *card;
  ado_mutex_t lock;
  vsnd_dev_t dev;
  ado_pcm_t *pcm;
  struct vsnd_stream play, cap;
  uint32_t opt_ahead, opt_rx;
  uint32_t poll_us;
  bool irq_attached;
  pthread_t poll_thread;
  volatile bool poll_run;
};

static const struct {
  snd_pcm_format_t snd;
  uint8_t vfmt;
  uint64_t bit;
} fmt_map[] = {
  {SND_PCM_FORMAT_S16_LE, VSND_FMT_S16, ADO_PCM_FMTBIT_S16_LE},
  {SND_PCM_FORMAT_S32_LE, VSND_FMT_S32, ADO_PCM_FMTBIT_S32_LE},
  {SND_PCM_FORMAT_FLOAT_LE, VSND_FMT_FLOAT, ADO_PCM_FMTBIT_FLOAT_LE},
};
#define NFMT (sizeof(fmt_map) / sizeof(fmt_map[0]))

static int vfmt_of(int32_t snd) {
  for (unsigned i = 0; i < NFMT; i++)
    if ((int32_t)fmt_map[i].snd == snd) return fmt_map[i].vfmt;
  return -1;
}

/* ---- I/O ----------------------------------------------------------------- */

/* Hand fragments to the device until `ahead` are in flight. Lock held. */
static bool tx_fill(struct vsnd_card *hwc, struct vsnd_stream *s) {
  bool queued = false;
  while (s->inflight < s->ahead) {
    vsnd_xfer_t *x = vsnd_xfer_get(&hwc->dev);
    if (!x) break;
    const uint32_t f = s->next % s->nfrags;
    if (vsnd_tx_queue(&hwc->dev, x, (uint32_t)s->sid, s->buf_pa + (uint64_t)f * s->frag, s->frag) != 0) {
      vsnd_xfer_put(&hwc->dev, x);
      break;
    }
    s->next++;
    s->inflight++;
    queued = true;
  }
  return queued;
}

/* Collect finished playback periods; returns how many elapsed. Lock held. */
static uint32_t tx_reap(struct vsnd_card *hwc, struct vsnd_stream *s) {
  uint32_t n = 0;
  vsnd_xfer_t *x;
  while ((x = vq_get_used(&hwc->dev.txq, NULL)) != NULL) {
    if (x->status != VIRTIO_SND_S_OK) s->bad_status++;
    vsnd_xfer_put(&hwc->dev, x);
    if (s->inflight) s->inflight--;
    if (s->state != ST_RUNNING) continue;
    s->done++;
    s->periods++;
    n++;
  }
  if (s->state == ST_RUNNING) {
    if (n && s->inflight == 0) s->stalls++; /* the device ran dry before we refilled */
    if (tx_fill(hwc, s)) vq_kick(&hwc->dev.txq);
  }
  return n;
}

/* Collect filled capture periods into io-snd's ring and requeue the
 * buffers; returns how many periods arrived. Lock held. */
static uint32_t rx_reap(struct vsnd_card *hwc, struct vsnd_stream *s) {
  uint32_t n = 0, len = 0;
  bool requeued = false;
  vsnd_xfer_t *x;
  while ((x = vq_get_used(&hwc->dev.rxq, &len)) != NULL) {
    if (s->inflight) s->inflight--;
    if (s->state != ST_RUNNING) continue; /* stays owned by s->rx[] */
    const uint32_t got = len >= 8u ? len - 8u : 0u;
    uint32_t status;
    memcpy(&status, x->data + (got <= s->frag ? got : s->frag), sizeof(status));
    if (got) {
      if (status != VIRTIO_SND_S_OK) s->bad_status++;
      int8_t *dst = s->buf + (size_t)(s->done % s->nfrags) * s->frag;
      const uint32_t c = got < s->frag ? got : s->frag;
      memcpy(dst, x->data, c);
      if (c < s->frag) {
        memset(dst + c, 0, s->frag - c);
        s->short_periods++;
      }
      s->done++;
      s->periods++;
      n++;
    }
    if (vsnd_rx_queue(&hwc->dev, x, (uint32_t)s->sid, s->frag) == 0) {
      s->inflight++;
      requeued = true;
    }
  }
  if (requeued) vq_kick(&hwc->dev.rxq);
  return n;
}

static void service(struct vsnd_card *hwc) {
  ado_mutex_lock(&hwc->lock);
  const uint32_t np = hwc->play.sid >= 0 ? tx_reap(hwc, &hwc->play) : 0;
  const uint32_t nc = hwc->cap.sid >= 0 ? rx_reap(hwc, &hwc->cap) : 0;
  vsnd_service_events(&hwc->dev);
  ado_pcm_subchn_t *const ps = np && hwc->play.state == ST_RUNNING ? hwc->play.subchn : NULL;
  ado_pcm_subchn_t *const cs = nc && hwc->cap.state == ST_RUNNING ? hwc->cap.subchn : NULL;
  ado_mutex_unlock(&hwc->lock);
  /* outside the lock: io-snd may call back into position()/trigger() */
  for (uint32_t i = 0; ps && i < np; i++) dma_interrupt(ps);
  for (uint32_t i = 0; cs && i < nc; i++) dma_interrupt(cs);
}

static void vsnd_isr(HW_CONTEXT_T *const hwc, int32_t const irq) {
  (void)irq;
  if (vsnd_irq_ack(&hwc->dev) == 0) return; /* shared INTx line, not ours */
  service(hwc);
}

static void *poll_main(void *arg) {
  struct vsnd_card *hwc = arg;
  ado_set_thread_name(__func__, "virtio_snd poll");
  while (hwc->poll_run) {
    const struct timespec ts = {0, (long)hwc->poll_us * 1000L};
    nanosleep(&ts, NULL);
    service(hwc);
  }
  return NULL;
}

/* ---- stream state ---------------------------------------------------------- */

static const char *dir_name(const struct vsnd_stream *s) { return s->playback ? "playback" : "capture"; }

static int ctrl(struct vsnd_card *hwc, struct vsnd_stream *s, uint32_t code, const char *what) {
  const int st = vsnd_pcm_cmd(&hwc->dev, code, (uint32_t)s->sid);
  if (st != VIRTIO_SND_S_OK) {
    ado_error_fmt("virtio_snd %s: %s failed: %s", dir_name(s), what, vsnd_status_str(st));
    return -1;
  }
  return 0;
}

/* STOP (if running) and RELEASE: the device hands back every buffer. Lock held. */
static void stream_quiesce(struct vsnd_card *hwc, struct vsnd_stream *s) {
  if (s->state == ST_RUNNING) (void)ctrl(hwc, s, VIRTIO_SND_R_PCM_STOP, "STOP");
  if (s->state == ST_RUNNING || s->state == ST_PREPARED) {
    s->state = ST_RELEASED;
    (void)ctrl(hwc, s, VIRTIO_SND_R_PCM_RELEASE, "RELEASE");
  }
  if (s->playback)
    (void)tx_reap(hwc, s);
  else
    (void)rx_reap(hwc, s);
  if (s->inflight) {
    ado_error_fmt("virtio_snd %s: %u buffers still at the device after RELEASE", dir_name(s), s->inflight);
    s->inflight = 0;
  }
}

/* PREPARE and, for capture, queue the receive buffers. Lock held. */
static int stream_prepare(struct vsnd_card *hwc, struct vsnd_stream *s) {
  if (s->state == ST_RUNNING || s->state == ST_PREPARED) stream_quiesce(hwc, s);
  if (ctrl(hwc, s, VIRTIO_SND_R_PCM_PREPARE, "PREPARE")) return EIO;
  s->done = s->next = 0;
  s->inflight = 0;
  if (!s->playback) {
    for (uint32_t i = 0; i < s->nrx; i++)
      if (vsnd_rx_queue(&hwc->dev, s->rx[i], (uint32_t)s->sid, s->frag) == 0) s->inflight++;
    vq_kick(&hwc->dev.rxq);
  }
  s->state = ST_PREPARED;
  return EOK;
}

/* ---- io-snd PCM callbacks -------------------------------------------------- */

static int32_t hw_capabilities(HW_CONTEXT_T *const hwc, ado_pcm_t *const pcm, ado_pcm_channel_info_t *const info) {
  (void)pcm;
  const struct vsnd_stream *s = info->channel == ADO_PCM_CHANNEL_PLAYBACK ? &hwc->play : &hwc->cap;
  if (s->subchn) {
    /* the single subchannel is taken */
    info->formats = 0;
    info->rates = 0;
    info->min_rate = info->max_rate = 0;
    info->min_voices = info->max_voices = 0;
    info->min_fragment_size = info->max_fragment_size = 0;
  }
  return EOK;
}

static int32_t hw_acquire(HW_CONTEXT_T *const hwc, PCM_SUBCHN_CONTEXT_T **pc, ado_pcm_hw_params_t *const hw_params,
                          ado_pcm_subchn_t *const subchn, uint32_t *const why_failed) {
  const bool playback = ado_pcm_subchn_is_channel(subchn, hwc->pcm, ADO_PCM_CHANNEL_PLAYBACK) != 0;
  struct vsnd_stream *const s = playback ? &hwc->play : &hwc->cap;
  *pc = NULL;

  ado_mutex_lock(&hwc->lock);
  if (s->sid < 0 || s->subchn) {
    ado_mutex_unlock(&hwc->lock);
    *why_failed = ADO_PCM_PARAMS_NO_CHANNEL;
    return EAGAIN;
  }
  const int vfmt = vfmt_of(hw_params->format.format);
  const int vrate = vsnd_rate_index((uint32_t)hw_params->format.rate);
  const vsnd_pcm_info_t *const in = &hwc->dev.info[s->sid];
  if (vfmt < 0 || !(in->formats & (1ull << vfmt))) {
    ado_mutex_unlock(&hwc->lock);
    *why_failed = ADO_PCM_PARAMS_BAD_FORMAT;
    return EINVAL;
  }
  if (vrate < 0 || !(in->rates & (1ull << vrate))) {
    ado_mutex_unlock(&hwc->lock);
    *why_failed = ADO_PCM_PARAMS_BAD_RATE;
    return EINVAL;
  }
  if (hw_params->format.voices < in->channels_min || hw_params->format.voices > in->channels_max) {
    ado_mutex_unlock(&hwc->lock);
    *why_failed = ADO_PCM_PARAMS_BAD_VOICES;
    return EINVAL;
  }
  const uint32_t frag = hw_params->frag_size, nfrags = hw_params->nfrags;
  const uint32_t frame = ado_pcm_format_byte_width(hw_params->format.format) * (uint32_t)hw_params->format.voices;
  if (frag == 0 || nfrags < 2 || (frame && frag % frame)) {
    ado_mutex_unlock(&hwc->lock);
    ado_error_fmt("virtio_snd %s: unusable fragment %u x %u", dir_name(s), frag, nfrags);
    *why_failed = ADO_PCM_PARAMS_BAD_MODE;
    return EINVAL;
  }

  int32_t rc = ado_subchn_buf_alloc(subchn, hw_params, ADO_BUF_DMA_SAFE | ADO_BUF_CACHE);
  if (rc != EOK) {
    ado_mutex_unlock(&hwc->lock);
    return rc;
  }
  /* zero-copy playback needs the ring to be one physical extent */
  off64_t pa = 0;
  size_t contig = 0;
  if (playback && (mem_offset64(hw_params->pcmbuf.addr, NOFD, (size_t)frag * nfrags, &pa, &contig) == -1 ||
                   contig < (size_t)frag * nfrags || (paddr_t)pa != hw_params->pcmbuf.phys_addr)) {
    ado_subchn_buf_free(subchn);
    ado_mutex_unlock(&hwc->lock);
    ado_error_fmt("virtio_snd playback: DMA buffer is not physically contiguous");
    return ENOMEM;
  }
  if (!playback) {
    /* like a DMA ring: never more filled periods in flight than the ring holds */
    uint32_t want = hwc->opt_rx ? hwc->opt_rx : nfrags;
    if (want > RX_MAX) want = RX_MAX;
    if (want > hwc->dev.rxq.size / 2u) want = hwc->dev.rxq.size / 2u;
    vsnd_rx_area_reset(&hwc->dev);
    s->nrx = 0;
    while (s->nrx < want) {
      vsnd_xfer_t *x = vsnd_xfer_get(&hwc->dev);
      if (!x) break;
      if (vsnd_xfer_rx_area(&hwc->dev, x, frag) != 0) {
        vsnd_xfer_put(&hwc->dev, x);
        break;
      }
      s->rx[s->nrx++] = x;
    }
    if (s->nrx < 2) {
      for (uint32_t i = 0; i < s->nrx; i++) vsnd_xfer_put(&hwc->dev, s->rx[i]);
      s->nrx = 0;
      ado_subchn_buf_free(subchn);
      ado_mutex_unlock(&hwc->lock);
      ado_error_fmt("virtio_snd capture: fragment of %u bytes does not fit the capture area", frag);
      *why_failed = ADO_PCM_PARAMS_BAD_MODE;
      return ENOMEM;
    }
  }

  const int st = vsnd_pcm_set_params(&hwc->dev, (uint32_t)s->sid, frag * nfrags, frag,
                                     (uint8_t)hw_params->format.voices, (uint8_t)vfmt, (uint8_t)vrate);
  if (st != VIRTIO_SND_S_OK) {
    for (uint32_t i = 0; i < s->nrx; i++) vsnd_xfer_put(&hwc->dev, s->rx[i]);
    s->nrx = 0;
    ado_subchn_buf_free(subchn);
    ado_mutex_unlock(&hwc->lock);
    ado_error_fmt("virtio_snd %s: SET_PARAMS failed: %s", dir_name(s), vsnd_status_str(st));
    *why_failed = ADO_PCM_PARAMS_BAD_FORMAT;
    return EINVAL;
  }

  s->subchn = subchn;
  s->state = ST_SET;
  s->buf = hw_params->pcmbuf.addr;
  s->buf_pa = hw_params->pcmbuf.phys_addr;
  s->frag = frag;
  s->nfrags = nfrags;
  uint32_t ahead = hwc->opt_ahead ? hwc->opt_ahead : nfrags - 1u;
  if (ahead > nfrags - 1u) ahead = nfrags - 1u;
  if (ahead > hwc->dev.txq.size / 3u) ahead = hwc->dev.txq.size / 3u;
  s->ahead = ahead ? ahead : 1u;
  s->periods = s->bad_status = s->short_periods = s->stalls = 0;
  *pc = s;
  ado_debug(DB_LVL_DRIVER, "virtio_snd %s: %s %d Hz %d ch, %u x %u bytes, %s %u", dir_name(s),
            ado_pcm_format_str(hw_params->format.format), hw_params->format.rate, hw_params->format.voices, nfrags,
            frag, playback ? "ahead" : "rx buffers", playback ? s->ahead : s->nrx);
  ado_mutex_unlock(&hwc->lock);
  return EOK;
}

static int32_t hw_release(HW_CONTEXT_T *const hwc, PCM_SUBCHN_CONTEXT_T *const s) {
  ado_mutex_lock(&hwc->lock);
  stream_quiesce(hwc, s);
  for (uint32_t i = 0; i < s->nrx; i++) vsnd_xfer_put(&hwc->dev, s->rx[i]);
  s->nrx = 0;
  ado_debug(DB_LVL_DRIVER, "virtio_snd %s: %" PRIu64 " periods, %" PRIu64 " bad status, %" PRIu64 " short, %" PRIu64
            " stalls", dir_name(s), s->periods, s->bad_status, s->short_periods, s->stalls);
  ado_subchn_buf_free(s->subchn);
  s->subchn = NULL;
  s->buf = NULL;
  s->state = ST_FREE;
  ado_mutex_unlock(&hwc->lock);
  return EOK;
}

static int32_t hw_prepare(HW_CONTEXT_T *const hwc, PCM_SUBCHN_CONTEXT_T *const s) {
  ado_mutex_lock(&hwc->lock);
  const uint32_t before = s->done;
  const int32_t rc = stream_prepare(hwc, s);
  ado_debug(DB_LVL_DRIVER, "virtio_snd %s: prepare after %u periods: %s", dir_name(s), before,
            rc == EOK ? "ok" : "failed");
  ado_mutex_unlock(&hwc->lock);
  return rc;
}

static int32_t hw_trigger(HW_CONTEXT_T *const hwc, PCM_SUBCHN_CONTEXT_T *const s, enum pcm_trigger const cmd) {
  int32_t rc = EOK;
  ado_mutex_lock(&hwc->lock);
  if (cmd == ADO_PCM_TRIGGER_GO) {
    if (s->state != ST_PREPARED) rc = stream_prepare(hwc, s);
    if (rc == EOK && s->playback && tx_fill(hwc, s)) vq_kick(&hwc->dev.txq);
    if (rc == EOK && ctrl(hwc, s, VIRTIO_SND_R_PCM_START, "START")) rc = EIO;
    if (rc == EOK) s->state = ST_RUNNING;
  } else {
    stream_quiesce(hwc, s);
  }
  ado_debug(DB_LVL_DRIVER, "virtio_snd %s: %s at period %u%s", dir_name(s), cmd == ADO_PCM_TRIGGER_GO ? "start" : "stop",
            s->done, rc == EOK ? "" : " failed");
  ado_mutex_unlock(&hwc->lock);
  return rc;
}

static uint32_t hw_position(HW_CONTEXT_T *const hwc, PCM_SUBCHN_CONTEXT_T *const s,
                            ado_pcm_hw_params_t const *const hw_params, uint32_t *const hw_buffer_level) {
  (void)hw_params;
  if (hw_buffer_level) *hw_buffer_level = 0;
  ado_mutex_lock(&hwc->lock);
  const uint32_t pos = s->nfrags ? (s->done % s->nfrags) * s->frag : 0;
  ado_mutex_unlock(&hwc->lock);
  return pos;
}

/* ---- card ------------------------------------------------------------------ */

static void stream_init(struct vsnd_card *hwc, struct vsnd_stream *s, bool playback, uint8_t dir) {
  memset(s, 0, sizeof(*s));
  s->card = hwc;
  s->playback = playback;
  s->sid = -1;
  for (uint32_t i = 0; i < hwc->dev.streams && i < VSND_MAX_STREAMS; i++) {
    if (hwc->dev.info[i].direction == dir) {
      s->sid = (int)i;
      break;
    }
  }
  if (s->sid < 0) return;
  const vsnd_pcm_info_t *in = &hwc->dev.info[s->sid];
  ado_pcm_cap_t *c = &s->caps;
  c->chn_flags = SNDRV_PCM_INFO_BLOCK_TRANSFER | SNDRV_PCM_INFO_INTERLEAVED | SNDRV_PCM_INFO_MMAP |
                 SNDRV_PCM_INFO_MMAP_VALID;
  for (unsigned i = 0; i < NFMT; i++)
    if (in->formats & (1ull << fmt_map[i].vfmt)) c->formats |= fmt_map[i].bit;
  for (int r = 0; r < VSND_NUM_RATES; r++) {
    if (!(in->rates & (1ull << r))) continue;
    const uint32_t flag = ado_pcm_rate2flag(vsnd_rate_hz[r]);
    if (!flag) continue; /* 5512 and 384000 have no io-snd rate bit */
    c->rates |= flag;
    if (!c->min_rate || vsnd_rate_hz[r] < c->min_rate) c->min_rate = vsnd_rate_hz[r];
    if (vsnd_rate_hz[r] > c->max_rate) c->max_rate = vsnd_rate_hz[r];
  }
  c->min_voices = in->channels_min ? in->channels_min : 1;
  c->max_voices = in->channels_max;
  c->min_fragsize = 64;
  c->max_fragsize = 64 * 1024; /* io-snd sizes its mixer fragment for the top rate */
  c->min_frags = 2;
  c->max_frags = 32;
  s->funcs.capabilities = hw_capabilities;
  s->funcs.acquire = hw_acquire;
  s->funcs.release = hw_release;
  s->funcs.prepare = hw_prepare;
  s->funcs.trigger = hw_trigger;
  s->funcs.position = hw_position;
  if (!c->formats || !c->rates || !c->max_voices) {
    ado_error_fmt("virtio_snd: stream %d offers no usable format/rate/channels", s->sid);
    s->sid = -1;
  }
}

enum { OPT_PCI_INDEX, OPT_IRQ, OPT_TX_AHEAD, OPT_RX_PERIODS, OPT_POLL_US, OPT_N };

int32_t card_dll_init(HW_CONTEXT_T **const hwc_out, ado_card_t *const card) {
  static const char *const keys[] = {
    [OPT_PCI_INDEX] = "pci_index",   /* which virtio-sound function (0 = first) */
    [OPT_IRQ] = "irq",               /* auto | msix | intx | poll */
    [OPT_TX_AHEAD] = "tx_ahead",     /* playback periods at the device (0 = nfrags - 1) */
    [OPT_RX_PERIODS] = "rx_periods", /* capture buffers at the device (0 = nfrags) */
    [OPT_POLL_US] = "poll_us",       /* polling interval when there is no interrupt */
    NULL,
  };
  const char *vals[OPT_N] = {0};
  struct vsnd_card *hwc = ado_calloc(1, sizeof(*hwc));
  if (!hwc) return -1;
  hwc->card = card;
  hwc->poll_us = 500;
  const ado_dict_t *dict = ado_get_card_dict(card);
  if (dict && ado_config_load_key_values(dict, keys, vals, OPT_N, 0, -1) != EOK) {
    ado_error_fmt("virtio_snd: bad options");
    ado_free(hwc);
    return -1;
  }
  const unsigned idx = vals[OPT_PCI_INDEX] ? (unsigned)strtoul(vals[OPT_PCI_INDEX], NULL, 0) : 0u;
  vsnd_irq_mode_t mode = VSND_IRQ_AUTO;
  if (vals[OPT_IRQ]) {
    mode = !strcmp(vals[OPT_IRQ], "msix")   ? VSND_IRQ_MSIX
           : !strcmp(vals[OPT_IRQ], "intx") ? VSND_IRQ_INTX
           : !strcmp(vals[OPT_IRQ], "poll") ? VSND_IRQ_POLL
                                            : VSND_IRQ_AUTO;
  }
  if (vals[OPT_TX_AHEAD]) hwc->opt_ahead = (uint32_t)strtoul(vals[OPT_TX_AHEAD], NULL, 0);
  if (vals[OPT_RX_PERIODS]) hwc->opt_rx = (uint32_t)strtoul(vals[OPT_RX_PERIODS], NULL, 0);
  if (vals[OPT_POLL_US]) hwc->poll_us = (uint32_t)strtoul(vals[OPT_POLL_US], NULL, 0);
  if (hwc->poll_us < 100) hwc->poll_us = 100;

  ado_mutex_init(&hwc->lock);
  const char *why = "";
  const int rc = vsnd_open(&hwc->dev, idx, mode, &why);
  if (rc) {
    ado_error_fmt("virtio_snd: %s (%s)%s%s", why, strerror(rc), hwc->dev.irq_note[0] ? ": " : "",
                  hwc->dev.irq_note);
    ado_mutex_destroy(&hwc->lock);
    ado_free(hwc);
    return -1;
  }
  stream_init(hwc, &hwc->play, true, VIRTIO_SND_D_OUTPUT);
  stream_init(hwc, &hwc->cap, false, VIRTIO_SND_D_INPUT);
  if (hwc->play.sid < 0 && hwc->cap.sid < 0) {
    ado_error_fmt("virtio_snd: device has no usable PCM stream");
    card_dll_destroy(hwc);
    return -1;
  }

  if (hwc->dev.irq >= 0) {
    if (ado_attach_interrupt(card, hwc->dev.irq, vsnd_isr, hwc) == 0) {
      hwc->irq_attached = true;
    } else {
      ado_error_fmt("virtio_snd: cannot attach irq %d, polling instead", hwc->dev.irq);
      hwc->dev.irq_mode = VSND_IRQ_POLL;
    }
  }
  if (!hwc->irq_attached) {
    hwc->poll_run = true;
    if (ado_thread_create(&hwc->poll_thread, (int)global_options.intr_thread_prio, PTHREAD_CREATE_JOINABLE,
                          poll_main, hwc) != EOK) {
      hwc->poll_run = false;
      ado_error_fmt("virtio_snd: cannot start the polling thread");
      card_dll_destroy(hwc);
      return -1;
    }
  }

  static const char *const modes[] = {"auto", "MSI-X", "INTx", "polling"};
  char longname[96];
  snprintf(longname, sizeof(longname), "virtio-sound PCI %x:%x.%x", (hwc->dev.vp.bdf >> 8) & 0xffu,
           (hwc->dev.vp.bdf >> 3) & 0x1fu, hwc->dev.vp.bdf & 7u);
  ado_card_set_shortname(card, "virtio_snd");
  ado_card_set_longname(card, longname, 0);

  /* io-snd binds new PCM devices to the card's hardware context: set it first */
  *hwc_out = hwc;
  ado_pcm_config_t pcfg = {0}, ccfg = {0};
  pcfg.subchns = ccfg.subchns = 1;
  pcfg.capabilities = &hwc->play.caps;
  pcfg.hw_funcs = &hwc->play.funcs;
  ccfg.capabilities = &hwc->cap.caps;
  ccfg.hw_funcs = &hwc->cap.funcs;
  hwc->pcm = ado_pcm_create(card, "virtio-snd PCM", 0, "virtio-snd", hwc->play.sid >= 0 ? &pcfg : NULL,
                            hwc->cap.sid >= 0 ? &ccfg : NULL);
  if (!hwc->pcm) {
    ado_error_fmt("virtio_snd: ado_pcm_create failed (%s)", strerror(errno));
    *hwc_out = NULL;
    card_dll_destroy(hwc);
    return -1;
  }
  ado_debug(DB_LVL_DRIVER, "virtio_snd: %s, %s irq %d (%s%s%s), playback stream %d, capture stream %d", longname,
            modes[hwc->dev.irq_mode], hwc->dev.irq, hwc->dev.vp.cap_method, hwc->dev.irq_note[0] ? "; " : "",
            hwc->dev.irq_note, hwc->play.sid, hwc->cap.sid);
  return 0;
}

int32_t card_dll_destroy(HW_CONTEXT_T *const hwc) {
  if (hwc->poll_run) {
    hwc->poll_run = false;
    pthread_join(hwc->poll_thread, NULL);
  }
  if (hwc->irq_attached) ado_detach_interrupt(hwc->card, hwc->dev.irq);
  vsnd_close(&hwc->dev); /* resets the device: no DMA after this */
  ado_mutex_destroy(&hwc->lock);
  ado_free(hwc);
  return EOK;
}

void dll_version(int *const major, int *const minor, const char **const date) {
  *major = ADO_MAJOR_VERSION;
  *minor = 1;
  *date = __DATE__;
}
