/*
 * virtio-snd device layer (see vsnd.h).
 *
 * SPDX-License-Identifier: MIT
 */
#include "vsnd.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* Arena: rings for four queues, the control buffer, event slots, the I/O
 * message pool and the capture data area. */
#define QUEUE_MAX 64u
#define CTRL_BUF 4096u
#define CTRL_RESP_OFF 2048u
#define NEVENTS 8u
#define NXFERS 128u
#define RX_AREA (512u * 1024u)
#define ARENA_SIZE (RX_AREA + 128u * 1024u)

const uint32_t vsnd_rate_hz[VSND_NUM_RATES] = {5512,  8000,  11025, 16000,  22050,  32000,  44100,
                                               48000, 64000, 88200, 96000, 176400, 192000, 384000};

int vsnd_rate_index(uint32_t hz) {
  for (int i = 0; i < VSND_NUM_RATES; i++)
    if (vsnd_rate_hz[i] == hz) return i;
  return -1;
}

const char *vsnd_status_str(int status) {
  switch (status) {
    case VIRTIO_SND_S_OK: return "OK";
    case VIRTIO_SND_S_BAD_MSG: return "BAD_MSG";
    case VIRTIO_SND_S_NOT_SUPP: return "NOT_SUPP";
    case VIRTIO_SND_S_IO_ERR: return "IO_ERR";
    case VSND_STATUS_TIMEOUT: return "timeout";
    default: return "unknown";
  }
}

static uint64_t mono_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32; }

static void queue_event(vsnd_dev_t *d, uint32_t *ev) {
  const vq_buf_t b = {vp_dma_pa(&d->arena, ev), 8, true};
  (void)vq_add(&d->eventq, &b, 1, ev);
}

static int query_pcm_info(vsnd_dev_t *d) {
  const uint32_t n = d->streams < VSND_MAX_STREAMS ? d->streams : VSND_MAX_STREAMS;
  if (n == 0) return 0;
  uint32_t req[4] = {VIRTIO_SND_R_PCM_INFO, 0, n, 32};
  uint8_t resp[VSND_MAX_STREAMS * 32];
  const int st = vsnd_ctrl(d, req, sizeof(req), resp, n * 32);
  if (st != VIRTIO_SND_S_OK) return st;
  for (uint32_t i = 0; i < n; i++) {
    const uint8_t *p = resp + 32 * i;
    vsnd_pcm_info_t *in = &d->info[i];
    in->hda_fn_nid = le32(p);
    in->features = le32(p + 4);
    in->formats = le64(p + 8);
    in->rates = le64(p + 16);
    in->direction = p[24];
    in->channels_min = p[25];
    in->channels_max = p[26];
  }
  return VIRTIO_SND_S_OK;
}

int vsnd_open(vsnd_dev_t *d, unsigned idx, vsnd_irq_mode_t mode, const char **why) {
  static const char *dummy;
  if (!why) why = &dummy;
  memset(d, 0, sizeof(*d));
  d->irq = -1;
  d->arena.fd = -1;
  pthread_mutex_init(&d->ctrl_lock, NULL);

  int rc = vp_open(&d->vp, VIRTIO_ID_SOUND_PCI, idx, why);
  if (rc) return rc;
  if ((rc = vp_reset(&d->vp)) != 0) {
    *why = "device reset timed out";
    goto fail;
  }
  char name[48];
  snprintf(name, sizeof(name), "/virtio-snd-dma-%x", (unsigned)d->vp.bdf);
  if ((rc = vp_dma_open(&d->arena, name, ARENA_SIZE)) != 0) {
    *why = "cannot allocate physically contiguous DMA memory";
    goto fail;
  }
  if ((rc = vp_negotiate(&d->vp, 0, NULL)) != 0) {
    *why = "feature negotiation failed (VIRTIO_F_VERSION_1 not offered?)";
    goto fail;
  }

  if (mode == VSND_IRQ_AUTO || mode == VSND_IRQ_MSIX) {
    if (vp_irq_msix(&d->vp, &d->irq) == 0)
      d->irq_mode = VSND_IRQ_MSIX;
    else
      memcpy(d->irq_note, d->vp.irq_why, sizeof(d->irq_note));
    if (d->irq < 0 && mode == VSND_IRQ_MSIX) {
      *why = "MSI-X setup failed";
      rc = EIO;
      goto fail;
    }
  }
  if (d->irq < 0 && (mode == VSND_IRQ_AUTO || mode == VSND_IRQ_INTX)) {
    if (vp_irq_intx(&d->vp, &d->irq) == 0)
      d->irq_mode = VSND_IRQ_INTX;
    else if (mode == VSND_IRQ_INTX) {
      *why = "no INTx line assigned";
      rc = EIO;
      goto fail;
    }
  }
  if (d->irq < 0) d->irq_mode = VSND_IRQ_POLL;

  const uint16_t vec = d->vp.msix_on ? 0 : VIRTIO_MSI_NO_VECTOR;
  vq_t *qs[4] = {&d->ctrlq, &d->eventq, &d->txq, &d->rxq};
  for (uint16_t i = 0; i < 4; i++) {
    if ((rc = vp_queue_setup(&d->vp, qs[i], i, QUEUE_MAX, &d->arena, vec)) != 0) {
      *why = "virtqueue setup failed";
      goto fail;
    }
  }
  d->ctrlq.avail[0] = 1; /* VIRTQ_AVAIL_F_NO_INTERRUPT: the control queue is polled */

  d->ctrl_buf = vp_dma_alloc(&d->arena, CTRL_BUF, 64, &d->ctrl_pa);
  d->nevents = NEVENTS;
  d->events = vp_dma_alloc(&d->arena, 8u * NEVENTS, 8, &d->events_pa);
  d->xfers = vp_dma_alloc(&d->arena, sizeof(vsnd_xfer_t) * NXFERS, 64, NULL);
  d->rx_area = vp_dma_alloc(&d->arena, RX_AREA, 64, &d->rx_area_pa);
  d->rx_area_size = RX_AREA;
  if (!d->ctrl_buf || !d->events || !d->xfers || !d->rx_area) {
    *why = "DMA arena too small";
    rc = ENOMEM;
    goto fail;
  }
  for (unsigned i = 0; i < NXFERS; i++) vsnd_xfer_put(d, &d->xfers[i]);

  vp_driver_ok(&d->vp);
  for (unsigned i = 0; i < d->nevents; i++) queue_event(d, &d->events[2 * i]);
  vq_kick(&d->eventq);

  d->jacks = vp_dev_cfg32(&d->vp, 0);
  d->streams = vp_dev_cfg32(&d->vp, 4);
  d->chmaps = vp_dev_cfg32(&d->vp, 8);
  const int st = query_pcm_info(d);
  if (st != VIRTIO_SND_S_OK) {
    *why = "PCM_INFO request failed";
    rc = EIO;
    goto fail;
  }
  return 0;

fail:
  vsnd_close(d);
  return rc;
}

void vsnd_close(vsnd_dev_t *d) {
  if (d->vp.common) vp_reset(&d->vp); /* no more DMA after this */
  vp_dma_close(&d->arena);
  vp_close(&d->vp);
  pthread_mutex_destroy(&d->ctrl_lock);
  d->irq = -1;
}

int vsnd_ctrl(vsnd_dev_t *d, const void *req, uint32_t req_len, void *extra, uint32_t extra_len) {
  if (req_len > CTRL_RESP_OFF || 4u + extra_len > CTRL_BUF - CTRL_RESP_OFF) return VIRTIO_SND_S_BAD_MSG;
  static uintptr_t seq;
  int status = VSND_STATUS_TIMEOUT;
  pthread_mutex_lock(&d->ctrl_lock);
  uint8_t *rs = d->ctrl_buf + CTRL_RESP_OFF;
  memcpy(d->ctrl_buf, req, req_len);
  memset(rs, 0, 4u + extra_len);
  const vq_buf_t b[2] = {{d->ctrl_pa, req_len, false}, {d->ctrl_pa + CTRL_RESP_OFF, 4u + extra_len, true}};
  void *const token = (void *)++seq;
  if (vq_add(&d->ctrlq, b, 2, token) == 0) {
    vq_kick(&d->ctrlq);
    /* The device usually answers within tens of microseconds, but PREPARE
     * can take milliseconds (QEMU opens a host audio stream). The caller may
     * run at a high priority: spin only briefly, then sleep; give up after
     * about 2 s. */
    const uint64_t deadline = mono_ns() + 2000000000ull;
    for (unsigned i = 0;; i++) {
      void *got;
      bool mine = false;
      while ((got = vq_get_used(&d->ctrlq, NULL)) != NULL)
        if (got == token) mine = true;
      if (mine) {
        status = (int)le32(rs);
        if (extra && extra_len) memcpy(extra, rs + 4, extra_len);
        break;
      }
      if (i < 20u) {
        nanospin_ns(1000);
      } else {
        if (mono_ns() > deadline) break;
        const struct timespec ts = {0, 20000};
        nanosleep(&ts, NULL);
      }
    }
  }
  pthread_mutex_unlock(&d->ctrl_lock);
  return status;
}

int vsnd_pcm_cmd(vsnd_dev_t *d, uint32_t code, uint32_t stream_id) {
  const uint32_t req[2] = {code, stream_id};
  return vsnd_ctrl(d, req, sizeof(req), NULL, 0);
}

int vsnd_pcm_set_params(vsnd_dev_t *d, uint32_t stream_id, uint32_t buffer_bytes, uint32_t period_bytes,
                        uint8_t channels, uint8_t format, uint8_t rate) {
  uint8_t req[24];
  const uint32_t w[5] = {VIRTIO_SND_R_PCM_SET_PARAMS, stream_id, buffer_bytes, period_bytes, 0};
  memcpy(req, w, sizeof(w));
  req[20] = channels;
  req[21] = format;
  req[22] = rate;
  req[23] = 0;
  return vsnd_ctrl(d, req, sizeof(req), NULL, 0);
}

/* ---- I/O messages -------------------------------------------------------- */

vsnd_xfer_t *vsnd_xfer_get(vsnd_dev_t *d) {
  vsnd_xfer_t *x = d->free_xfers;
  if (x) {
    d->free_xfers = x->next_free;
    x->next_free = NULL;
  }
  return x;
}

void vsnd_xfer_put(vsnd_dev_t *d, vsnd_xfer_t *x) {
  x->data = NULL;
  x->data_pa = 0;
  x->data_cap = 0;
  x->next_free = d->free_xfers;
  d->free_xfers = x;
}

int vsnd_xfer_rx_area(vsnd_dev_t *d, vsnd_xfer_t *x, uint32_t bytes) {
  const uint32_t need = (bytes + 8u + 63u) & ~63u;
  if (d->rx_area_used + need > d->rx_area_size) return -1;
  x->data = d->rx_area + d->rx_area_used;
  x->data_pa = d->rx_area_pa + d->rx_area_used;
  x->data_cap = need;
  d->rx_area_used += need;
  return 0;
}

void vsnd_rx_area_reset(vsnd_dev_t *d) { d->rx_area_used = 0; }

int vsnd_tx_queue(vsnd_dev_t *d, vsnd_xfer_t *x, uint32_t stream_id, uint64_t pa, uint32_t len) {
  x->stream_id = stream_id;
  x->status = 0;
  x->latency_bytes = 0;
  const vq_buf_t b[3] = {{vp_dma_pa(&d->arena, &x->stream_id), 4, false},
                         {pa, len, false},
                         {vp_dma_pa(&d->arena, &x->status), 8, true}};
  return vq_add(&d->txq, b, 3, x);
}

int vsnd_rx_queue(vsnd_dev_t *d, vsnd_xfer_t *x, uint32_t stream_id, uint32_t len) {
  if (!x->data || len + 8u > x->data_cap) return -1;
  x->stream_id = stream_id;
  /* data first, then virtio_snd_pcm_status right behind what was written */
  const vq_buf_t b[2] = {{vp_dma_pa(&d->arena, &x->stream_id), 4, false}, {x->data_pa, len + 8u, true}};
  return vq_add(&d->rxq, b, 2, x);
}

unsigned vsnd_service_events(vsnd_dev_t *d) {
  unsigned n = 0;
  uint32_t *ev;
  while ((ev = vq_get_used(&d->eventq, NULL)) != NULL) {
    n++;
    if (ev[0] == VIRTIO_SND_EVT_PCM_XRUN) d->xruns_reported++;
    queue_event(d, ev);
  }
  if (n) {
    d->events_seen += n;
    vq_kick(&d->eventq);
  }
  return n;
}

uint8_t vsnd_irq_ack(vsnd_dev_t *d) { return d->irq_mode == VSND_IRQ_INTX ? vp_isr_read(&d->vp) : 1u; }
