/*
 * virtio-snd device layer (virtio spec 1.2, section 5.14): device bring-up,
 * the control queue, and pools of I/O messages for the tx and rx queues.
 * Independent of io-snd so the same code runs in the driver and in the
 * vsnd-info diagnostic tool.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef VSND_H
#define VSND_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include "virtio_pci.h"

#define VIRTIO_ID_SOUND_PCI 0x1059u /* 0x1040 + device id 25 */

/* request codes */
#define VIRTIO_SND_R_JACK_INFO 1u
#define VIRTIO_SND_R_PCM_INFO 0x0100u
#define VIRTIO_SND_R_PCM_SET_PARAMS 0x0101u
#define VIRTIO_SND_R_PCM_PREPARE 0x0102u
#define VIRTIO_SND_R_PCM_RELEASE 0x0103u
#define VIRTIO_SND_R_PCM_START 0x0104u
#define VIRTIO_SND_R_PCM_STOP 0x0105u
#define VIRTIO_SND_R_CHMAP_INFO 0x0200u
/* events */
#define VIRTIO_SND_EVT_JACK_CONNECTED 0x1000u
#define VIRTIO_SND_EVT_JACK_DISCONNECTED 0x1001u
#define VIRTIO_SND_EVT_PCM_PERIOD_ELAPSED 0x1100u
#define VIRTIO_SND_EVT_PCM_XRUN 0x1101u
/* status codes */
#define VIRTIO_SND_S_OK 0x8000u
#define VIRTIO_SND_S_BAD_MSG 0x8001u
#define VIRTIO_SND_S_NOT_SUPP 0x8002u
#define VIRTIO_SND_S_IO_ERR 0x8003u

#define VIRTIO_SND_D_OUTPUT 0u
#define VIRTIO_SND_D_INPUT 1u

/* PCM sample formats (bit numbers of virtio_snd_pcm_info.formats) */
enum {
  VSND_FMT_IMA_ADPCM = 0, VSND_FMT_MU_LAW, VSND_FMT_A_LAW, VSND_FMT_S8, VSND_FMT_U8,
  VSND_FMT_S16, VSND_FMT_U16, VSND_FMT_S18_3, VSND_FMT_U18_3, VSND_FMT_S20_3, VSND_FMT_U20_3,
  VSND_FMT_S24_3, VSND_FMT_U24_3, VSND_FMT_S20, VSND_FMT_U20, VSND_FMT_S24, VSND_FMT_U24,
  VSND_FMT_S32, VSND_FMT_U32, VSND_FMT_FLOAT, VSND_FMT_FLOAT64
};
/* PCM frame rates (bit numbers of virtio_snd_pcm_info.rates) */
#define VSND_NUM_RATES 14
extern const uint32_t vsnd_rate_hz[VSND_NUM_RATES];
int vsnd_rate_index(uint32_t hz); /* -1 if not a virtio rate */

#define VSND_MAX_STREAMS 16
#define VSND_STATUS_TIMEOUT (-1)

typedef struct vsnd_pcm_info {
  uint32_t hda_fn_nid;
  uint32_t features;
  uint64_t formats;
  uint64_t rates;
  uint8_t direction;
  uint8_t channels_min;
  uint8_t channels_max;
} vsnd_pcm_info_t;

/* One I/O message: virtio_snd_pcm_xfer header (device reads) and
 * virtio_snd_pcm_status (device writes). For rx it also owns a data area in
 * the arena that the device writes the captured period into. */
typedef struct vsnd_xfer {
  uint32_t stream_id; /* virtio_snd_pcm_xfer */
  uint32_t pad;
  uint32_t status; /* virtio_snd_pcm_status */
  uint32_t latency_bytes;
  /* bookkeeping, not seen by the device */
  struct vsnd_xfer *next_free;
  uint8_t *data;
  uint64_t data_pa;
  uint32_t data_cap;
  uint32_t tag;
} vsnd_xfer_t;

typedef enum { VSND_IRQ_AUTO, VSND_IRQ_MSIX, VSND_IRQ_INTX, VSND_IRQ_POLL } vsnd_irq_mode_t;

typedef struct vsnd_dev {
  vp_dev_t vp;
  vp_dma_t arena;
  vq_t ctrlq, eventq, txq, rxq;
  pthread_mutex_t ctrl_lock;
  uint8_t *ctrl_buf; /* request, then response */
  uint64_t ctrl_pa;
  uint32_t *events; /* 8-byte virtio_snd_event slots */
  uint64_t events_pa;
  unsigned nevents;
  vsnd_xfer_t *xfers; /* pool shared by tx and rx */
  vsnd_xfer_t *free_xfers;
  uint8_t *rx_area; /* capture data areas are carved from here */
  uint64_t rx_area_pa;
  uint32_t rx_area_size;
  uint32_t rx_area_used;
  uint32_t jacks, streams, chmaps;
  vsnd_pcm_info_t info[VSND_MAX_STREAMS];
  vsnd_irq_mode_t irq_mode; /* what is actually in use */
  int irq;                  /* -1 when polling */
  char irq_note[64];        /* why MSI-X was not used, if it was not */
  uint64_t events_seen, xruns_reported;
} vsnd_dev_t;

/* Find, reset and bring up the idx'th virtio-sound PCI function, read its
 * configuration and the PCM stream infos. `irq` picks the interrupt mode
 * (AUTO tries MSI-X, then INTx, then falls back to polling). */
int vsnd_open(vsnd_dev_t *d, unsigned idx, vsnd_irq_mode_t irq, const char **why);
/* Reset the device (stops all DMA) and release everything. The DMA arena
 * object stays allocated on purpose (see vp_dma_open). */
void vsnd_close(vsnd_dev_t *d);

/* Synchronous control request: returns the virtio status code, or
 * VSND_STATUS_TIMEOUT. `resp_extra` bytes after the status header are
 * copied to `extra`. */
int vsnd_ctrl(vsnd_dev_t *d, const void *req, uint32_t req_len, void *extra, uint32_t extra_len);
int vsnd_pcm_cmd(vsnd_dev_t *d, uint32_t code, uint32_t stream_id);
int vsnd_pcm_set_params(vsnd_dev_t *d, uint32_t stream_id, uint32_t buffer_bytes, uint32_t period_bytes,
                        uint8_t channels, uint8_t format, uint8_t rate);
const char *vsnd_status_str(int status);

/* I/O message pool. */
vsnd_xfer_t *vsnd_xfer_get(vsnd_dev_t *d);
void vsnd_xfer_put(vsnd_dev_t *d, vsnd_xfer_t *x);
/* Give an rx message a data area of `bytes` (+ room for the status) from the
 * capture area; vsnd_rx_area_reset() returns all of it. */
int vsnd_xfer_rx_area(vsnd_dev_t *d, vsnd_xfer_t *x, uint32_t bytes);
void vsnd_rx_area_reset(vsnd_dev_t *d);

/* Queue a playback period that lives at physical address `pa`. */
int vsnd_tx_queue(vsnd_dev_t *d, vsnd_xfer_t *x, uint32_t stream_id, uint64_t pa, uint32_t len);
/* Queue a capture period into the message's own data area. */
int vsnd_rx_queue(vsnd_dev_t *d, vsnd_xfer_t *x, uint32_t stream_id, uint32_t len);
/* Recycle event buffers; returns how many events were seen. */
unsigned vsnd_service_events(vsnd_dev_t *d);
/* INTx: read-to-clear ISR status. With MSI-X or polling this returns 1. */
uint8_t vsnd_irq_ack(vsnd_dev_t *d);

#endif /* VSND_H */
