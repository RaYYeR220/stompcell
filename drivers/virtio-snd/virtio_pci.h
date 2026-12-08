/*
 * Minimal virtio 1.x ("modern") PCI transport for QNX 8.0, on top of libpci.
 *
 * Split virtqueues only, no indirect descriptors, no event index. Enough for
 * a device that is driven from a single process: the device is reset, the
 * queues live in a caller-provided physically contiguous arena, and the
 * caller decides how it learns about completions (MSI-X, INTx or polling).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef VIRTIO_PCI_H
#define VIRTIO_PCI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <pci/pci.h>

#define VIRTIO_PCI_VENDOR 0x1af4u

/* device_status bits */
#define VIRTIO_STATUS_ACK 0x01u
#define VIRTIO_STATUS_DRIVER 0x02u
#define VIRTIO_STATUS_DRIVER_OK 0x04u
#define VIRTIO_STATUS_FEATURES_OK 0x08u
#define VIRTIO_STATUS_NEEDS_RESET 0x40u
#define VIRTIO_STATUS_FAILED 0x80u

#define VIRTIO_F_VERSION_1 (1ull << 32)
#define VIRTIO_MSI_NO_VECTOR 0xffffu

/* ---- physically contiguous memory -------------------------------------- */

typedef struct vp_dma {
  uint8_t *va;
  uint64_t pa;
  size_t size;
  size_t used;
  int fd;
} vp_dma_t;

/* Map (creating it on first use) a named, physically contiguous shared memory
 * object. The object is never unlinked: if the owning process dies while the
 * device still writes into it, the memory stays reserved instead of being
 * handed to someone else. Returns 0 or an errno value. */
int vp_dma_open(vp_dma_t *d, const char *name, size_t size);
void vp_dma_close(vp_dma_t *d);
/* Carve an aligned block out of the arena; NULL when it is exhausted. */
void *vp_dma_alloc(vp_dma_t *d, size_t size, size_t align, uint64_t *pa);
static inline uint64_t vp_dma_pa(const vp_dma_t *d, const void *va) {
  return d->pa + (uint64_t)((const uint8_t *)va - d->va);
}

/* ---- split virtqueue ---------------------------------------------------- */

#define VQ_DESC_F_NEXT 1u
#define VQ_DESC_F_WRITE 2u
#define VQ_MAX_SIZE 256u

typedef struct vq_desc {
  uint64_t addr;
  uint32_t len;
  uint16_t flags;
  uint16_t next;
} vq_desc_t;

typedef struct vq_used_elem {
  uint32_t id;
  uint32_t len;
} vq_used_elem_t;

typedef struct vq_buf {
  uint64_t pa;
  uint32_t len;
  bool device_writes;
} vq_buf_t;

typedef struct vq {
  uint16_t index;
  uint16_t size;
  volatile vq_desc_t *desc;
  volatile uint16_t *avail; /* flags, idx, ring[size], used_event */
  volatile uint16_t *used_hdr; /* flags, idx */
  volatile vq_used_elem_t *used_ring;
  volatile uint16_t *notify;
  uint16_t free_head;
  uint16_t num_free;
  uint16_t avail_idx; /* driver's shadow of avail->idx */
  uint16_t last_used; /* next used entry to consume */
  void *token[VQ_MAX_SIZE];
} vq_t;

/* Queue a descriptor chain: out buffers (device reads) first, then in
 * buffers (device writes). Returns 0, or -1 when the ring is full. The new
 * entry becomes visible to the device on vq_kick(). */
int vq_add(vq_t *q, const vq_buf_t *bufs, unsigned n, void *token);
/* Publish queued entries and notify the device. */
void vq_kick(vq_t *q);
/* Take one completed chain: returns its token (and the number of bytes the
 * device wrote in *len), or NULL when nothing is pending. */
void *vq_get_used(vq_t *q, uint32_t *len);
static inline bool vq_has_used(const vq_t *q) {
  return q->used_hdr[1] != q->last_used;
}
static inline unsigned vq_free_descs(const vq_t *q) { return q->num_free; }

/* ---- PCI function ------------------------------------------------------- */

typedef struct vp_dev {
  pci_bdf_t bdf;
  pci_devhdl_t hdl;
  volatile uint8_t *bar_va[6];
  uint64_t bar_pa[6];
  uint64_t bar_len[6];
  volatile uint8_t *common; /* struct virtio_pci_common_cfg */
  volatile uint8_t *isr;
  volatile uint8_t *device; /* device specific config */
  uint32_t device_len;
  volatile uint8_t *notify_base;
  uint32_t notify_mult;
  uint16_t num_queues;
  pci_cap_t msix_cap;
  bool msix_on;
  char cap_method[24]; /* how the virtio capabilities were located */
  char irq_why[64];    /* why MSI-X could not be set up */
} vp_dev_t;

/* Find the idx'th function with this vendor/device id, attach to it as
 * owner, enable memory decoding and bus mastering, locate and map the virtio
 * structures. Returns 0 or an errno value; *why gets a short reason. */
int vp_open(vp_dev_t *vp, uint16_t did, unsigned idx, const char **why);
void vp_close(vp_dev_t *vp);

/* Device reset (status 0) and wait for it to complete. */
int vp_reset(vp_dev_t *vp);
uint8_t vp_status(const vp_dev_t *vp);
void vp_set_status(vp_dev_t *vp, uint8_t bits); /* ORs bits in */
/* ACK + DRIVER, offer `want` & device features, FEATURES_OK. Returns 0 or an
 * errno value; *got receives the accepted feature set. */
int vp_negotiate(vp_dev_t *vp, uint64_t want, uint64_t *got);
/* Allocate the rings of queue `index` (at most `max_size` entries) from the
 * arena and hand them to the device. */
int vp_queue_setup(vp_dev_t *vp, vq_t *q, uint16_t index, uint16_t max_size, vp_dma_t *arena,
                   uint16_t msix_vector);
void vp_driver_ok(vp_dev_t *vp);

/* Interrupts: MSI-X with a single vector shared by config and all queues, or
 * the legacy INTx line. Both return 0 and the IRQ to attach to. Call before
 * vp_queue_setup() (MSI-X vectors are assigned per queue there). */
int vp_irq_msix(vp_dev_t *vp, int *irq);
int vp_irq_intx(vp_dev_t *vp, int *irq);
/* Read-to-clear ISR status (INTx): bit 0 queue, bit 1 config change. */
uint8_t vp_isr_read(vp_dev_t *vp);

/* Device specific configuration space access. */
uint32_t vp_dev_cfg32(const vp_dev_t *vp, unsigned off);

#endif /* VIRTIO_PCI_H */
