/*
 * Minimal virtio 1.x PCI transport for QNX 8.0 (see virtio_pci.h).
 *
 * SPDX-License-Identifier: MIT
 */
#include "virtio_pci.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/stat.h>

#include <pci/cap_msix.h>
#include <pci/cap_vend.h>

/* struct virtio_pci_common_cfg */
#define CC_DFSELECT 0x00
#define CC_DF 0x04
#define CC_GFSELECT 0x08
#define CC_GF 0x0c
#define CC_MSIX 0x10
#define CC_NUMQ 0x12
#define CC_STATUS 0x14
#define CC_CFGGEN 0x15
#define CC_Q_SELECT 0x16
#define CC_Q_SIZE 0x18
#define CC_Q_MSIX 0x1a
#define CC_Q_ENABLE 0x1c
#define CC_Q_NOFF 0x1e
#define CC_Q_DESCLO 0x20
#define CC_Q_DESCHI 0x24
#define CC_Q_AVAILLO 0x28
#define CC_Q_AVAILHI 0x2c
#define CC_Q_USEDLO 0x30
#define CC_Q_USEDHI 0x34

/* virtio_pci_cap.cfg_type */
#define VIRTIO_PCI_CAP_COMMON_CFG 1
#define VIRTIO_PCI_CAP_NOTIFY_CFG 2
#define VIRTIO_PCI_CAP_ISR_CFG 3
#define VIRTIO_PCI_CAP_DEVICE_CFG 4

#define PCI_CMD_MEM 0x0002u
#define PCI_CMD_MASTER 0x0004u

static inline uint8_t r8(volatile uint8_t *b, unsigned o) { return *(volatile uint8_t *)(b + o); }
static inline uint16_t r16(volatile uint8_t *b, unsigned o) { return *(volatile uint16_t *)(b + o); }
static inline uint32_t r32(volatile uint8_t *b, unsigned o) { return *(volatile uint32_t *)(b + o); }
static inline void w8(volatile uint8_t *b, unsigned o, uint8_t v) { *(volatile uint8_t *)(b + o) = v; }
static inline void w16(volatile uint8_t *b, unsigned o, uint16_t v) { *(volatile uint16_t *)(b + o) = v; }
static inline void w32(volatile uint8_t *b, unsigned o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; }
static inline void w64(volatile uint8_t *b, unsigned o, uint64_t v) {
  w32(b, o, (uint32_t)v);
  w32(b, o + 4, (uint32_t)(v >> 32));
}

static void sleep_us(long us) {
  struct timespec ts = {us / 1000000, (us % 1000000) * 1000};
  nanosleep(&ts, NULL);
}

/* ---- physically contiguous memory -------------------------------------- */

int vp_dma_open(vp_dma_t *d, const char *name, size_t size) {
  const long pg = sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096;
  memset(d, 0, sizeof(*d));
  d->fd = -1;
  size = (size + (size_t)pg - 1) & ~((size_t)pg - 1);

  int fd = shm_open(name, O_RDWR | O_CREAT, 0600);
  if (fd == -1) return errno;
  struct stat st;
  if (fstat(fd, &st) == -1) {
    const int e = errno;
    close(fd);
    return e;
  }
  if (st.st_size != 0 && (size_t)st.st_size < size) {
    /* Left over by an older build with a smaller layout. The caller has reset
     * the device already, so nothing can still be writing into it. */
    close(fd);
    shm_unlink(name);
    fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd == -1) return errno;
    st.st_size = 0;
  }
  if (st.st_size == 0 && shm_ctl(fd, SHMCTL_ANON | SHMCTL_PHYS, 0, size) == -1) {
    const int e = errno;
    close(fd);
    return e;
  }
  void *va = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (va == MAP_FAILED) {
    const int e = errno;
    close(fd);
    return e;
  }
  off64_t pa = 0;
  size_t contig = 0;
  if (mem_offset64(va, NOFD, size, &pa, &contig) == -1 || contig < size) {
    const int e = errno ? errno : ENOMEM;
    munmap(va, size);
    close(fd);
    return e;
  }
  memset(va, 0, size);
  d->va = va;
  d->pa = (uint64_t)pa;
  d->size = size;
  d->used = 0;
  d->fd = fd;
  return 0;
}

void vp_dma_close(vp_dma_t *d) {
  if (d->va) munmap(d->va, d->size);
  if (d->fd != -1) close(d->fd);
  d->va = NULL;
  d->fd = -1;
}

void *vp_dma_alloc(vp_dma_t *d, size_t size, size_t align, uint64_t *pa) {
  if (align == 0) align = 1;
  const size_t at = (d->used + align - 1) & ~(align - 1);
  if (at + size > d->size) return NULL;
  d->used = at + size;
  if (pa) *pa = d->pa + at;
  return d->va + at;
}

/* ---- split virtqueue ---------------------------------------------------- */

int vq_add(vq_t *q, const vq_buf_t *bufs, unsigned n, void *token) {
  if (n == 0 || n > q->num_free) return -1;
  const uint16_t head = q->free_head;
  uint16_t i = head;
  for (unsigned k = 0; k < n; k++) {
    volatile vq_desc_t *d = &q->desc[i];
    d->addr = bufs[k].pa;
    d->len = bufs[k].len;
    d->flags = (uint16_t)((bufs[k].device_writes ? VQ_DESC_F_WRITE : 0u) | (k + 1 < n ? VQ_DESC_F_NEXT : 0u));
    i = d->next; /* free descriptors are chained through .next */
  }
  q->free_head = i;
  q->num_free = (uint16_t)(q->num_free - n);
  q->token[head] = token;
  q->avail[2 + (q->avail_idx % q->size)] = head;
  q->avail_idx++;
  return 0;
}

void vq_kick(vq_t *q) {
  __sync_synchronize(); /* descriptors and ring entries before the index */
  q->avail[1] = q->avail_idx;
  __sync_synchronize(); /* index before the doorbell */
  *q->notify = q->index;
}

void *vq_get_used(vq_t *q, uint32_t *len) {
  if (q->used_hdr[1] == q->last_used) return NULL;
  __sync_synchronize(); /* index before the entry it covers */
  volatile vq_used_elem_t *e = &q->used_ring[q->last_used % q->size];
  const uint16_t id = (uint16_t)e->id;
  if (len) *len = e->len;
  q->last_used++;
  if (id >= q->size) return NULL;
  uint16_t i = id, n = 1;
  while ((q->desc[i].flags & VQ_DESC_F_NEXT) && n < q->size) {
    i = q->desc[i].next;
    n++;
  }
  q->desc[i].next = q->free_head;
  q->free_head = id;
  q->num_free = (uint16_t)(q->num_free + n);
  void *tok = q->token[id];
  q->token[id] = NULL;
  return tok;
}

/* ---- capability discovery ----------------------------------------------- */

#define MAX_CAPS 24

/* libpci only reads the device dependent part of config space (0x40..0xff)
 * and the capabilities pointer at 0x34 is outside of it. The list is found
 * either through the vendor capability module (when PCI_CAP_MODULE_DIR has
 * pci_cap-0x09-1af4ffff.so) or by recognising the chain in 0x40..0xff. */
static int caps_via_module(const vp_dev_t *vp, unsigned *off, int max) {
  int n = 0;
  for (int idx = pci_device_find_capid(vp->bdf, CAPID_VEND); idx >= 0 && n < max;
       idx = pci_device_find_capid_next(vp->bdf, CAPID_VEND, idx)) {
    pci_cap_t cap = NULL;
    if (pci_device_read_cap(vp->bdf, &cap, (uint_t)idx) != PCI_ERR_OK || cap == NULL) return 0;
    const int o = cap_vend_get_offset(cap);
    free(cap);
    if (o < 0x40) return 0;
    uint8_t id = 0;
    /* the module reports where the vendor bytes start (after id/next/len) */
    if (o >= 0x43 && pci_device_cfg_rd8(vp->bdf, (uint_t)o - 3, &id) == PCI_ERR_OK && id == CAPID_VEND)
      off[n++] = (unsigned)o - 3;
    else if (pci_device_cfg_rd8(vp->bdf, (uint_t)o, &id) == PCI_ERR_OK && id == CAPID_VEND)
      off[n++] = (unsigned)o;
    else
      return 0;
  }
  return n;
}

static bool known_capid(uint8_t id) {
  switch (id) {
    case 0x01: /* power management */
    case 0x05: /* MSI */
    case 0x09: /* vendor */
    case 0x10: /* PCI Express */
    case 0x11: /* MSI-X */
    case 0x12: /* SATA */
    case 0x13: /* advanced features */
      return true;
    default:
      return false;
  }
}

static int caps_via_scan(const vp_dev_t *vp, unsigned *off, int max) {
  uint8_t cfg[256];
  memset(cfg, 0, sizeof(cfg));
  for (unsigned o = 0x40; o < 0x100; o += 4) {
    uint32_t v;
    if (pci_device_cfg_rd32(vp->bdf, o, &v) != PCI_ERR_OK) return 0;
    memcpy(&cfg[o], &v, 4);
  }
  /* A node: dword aligned, a known capability id, next is 0 or another
   * dword aligned offset in range. The head is the node no other node points
   * to whose chain is the longest valid one. */
  bool node[256] = {false}, pointed[256] = {false};
  for (unsigned o = 0x40; o <= 0xfc; o += 4) {
    const uint8_t nx = cfg[o + 1];
    node[o] = known_capid(cfg[o]) && (nx == 0 || (nx >= 0x40 && (nx & 3) == 0));
  }
  for (unsigned o = 0x40; o <= 0xfc; o += 4)
    if (node[o] && cfg[o + 1]) pointed[cfg[o + 1]] = true;
  unsigned best = 0;
  int best_len = 0;
  for (unsigned o = 0x40; o <= 0xfc; o += 4) {
    if (!node[o] || pointed[o]) continue;
    int len = 0;
    unsigned p = o;
    bool ok = true;
    while (p) {
      if (!node[p] || ++len > 48) {
        ok = false;
        break;
      }
      p = cfg[p + 1];
    }
    if (ok && len > best_len) {
      best = o;
      best_len = len;
    }
  }
  int n = 0;
  for (unsigned p = best; p && n < max; p = cfg[p + 1])
    if (cfg[p] == CAPID_VEND) off[n++] = p;
  return n;
}

static int map_bar(vp_dev_t *vp, unsigned bar) {
  if (bar >= 6) return EINVAL;
  if (vp->bar_va[bar]) return 0;
  if (vp->bar_len[bar] == 0) return ENXIO;
  void *va = mmap_device_memory(NULL, vp->bar_len[bar], PROT_READ | PROT_WRITE | PROT_NOCACHE, 0, vp->bar_pa[bar]);
  if (va == MAP_FAILED) return errno;
  vp->bar_va[bar] = va;
  return 0;
}

int vp_open(vp_dev_t *vp, uint16_t did, unsigned idx, const char **why) {
  static const char *dummy;
  if (!why) why = &dummy;
  memset(vp, 0, sizeof(*vp));
  /* On x86 libpci reaches config space with port I/O from this thread. */
  (void)ThreadCtl(_NTO_TCTL_IO, 0);
  vp->bdf = pci_device_find(idx, VIRTIO_PCI_VENDOR, did, PCI_CCODE_ANY);
  if (vp->bdf == PCI_BDF_NONE) {
    *why = "no such PCI device";
    return ENODEV;
  }
  pci_err_t perr = PCI_ERR_OK;
  vp->hdl = pci_device_attach(vp->bdf, pci_attachFlags_EXCLUSIVE_OWNER, &perr);
  if (vp->hdl == NULL) {
    *why = "pci_device_attach failed (already owned, or pci-server not running)";
    return EBUSY;
  }
  pci_ba_t ba[7];
  int_t nba = 7;
  if (pci_device_read_ba(vp->hdl, &nba, ba, pci_reqType_e_UNSPECIFIED) != PCI_ERR_OK) {
    *why = "pci_device_read_ba failed";
    vp_close(vp);
    return EIO;
  }
  for (int i = 0; i < nba; i++) {
    if (ba[i].type != pci_asType_e_MEM || ba[i].bar_num < 0 || ba[i].bar_num >= 6) continue;
    vp->bar_pa[ba[i].bar_num] = ba[i].addr;
    vp->bar_len[ba[i].bar_num] = ba[i].size;
  }
  pci_cmd_t cmd = 0;
  pci_device_read_cmd(vp->bdf, &cmd);
  if ((cmd & (PCI_CMD_MEM | PCI_CMD_MASTER)) != (PCI_CMD_MEM | PCI_CMD_MASTER) &&
      pci_device_write_cmd(vp->hdl, (pci_cmd_t)(cmd | PCI_CMD_MEM | PCI_CMD_MASTER), &cmd) != PCI_ERR_OK) {
    *why = "cannot enable memory decoding / bus mastering";
    vp_close(vp);
    return EIO;
  }

  unsigned caps[MAX_CAPS];
  int ncaps = caps_via_module(vp, caps, MAX_CAPS);
  strcpy(vp->cap_method, "cap module");
  if (ncaps == 0) {
    ncaps = caps_via_scan(vp, caps, MAX_CAPS);
    strcpy(vp->cap_method, "config scan");
  }
  for (int i = 0; i < ncaps; i++) {
    uint8_t type = 0, bar = 0;
    uint32_t off = 0, len = 0, mult = 0;
    pci_device_cfg_rd8(vp->bdf, caps[i] + 3, &type);
    pci_device_cfg_rd8(vp->bdf, caps[i] + 4, &bar);
    pci_device_cfg_rd32(vp->bdf, caps[i] + 8, &off);
    pci_device_cfg_rd32(vp->bdf, caps[i] + 12, &len);
    if (type < VIRTIO_PCI_CAP_COMMON_CFG || type > VIRTIO_PCI_CAP_DEVICE_CFG || bar >= 6) continue;
    if (vp->bar_len[bar] == 0 || (uint64_t)off + len > vp->bar_len[bar]) continue;
    volatile uint8_t **slot = type == VIRTIO_PCI_CAP_COMMON_CFG   ? &vp->common
                              : type == VIRTIO_PCI_CAP_NOTIFY_CFG ? &vp->notify_base
                              : type == VIRTIO_PCI_CAP_ISR_CFG    ? &vp->isr
                                                                  : &vp->device;
    if (*slot) continue; /* the first one of each type wins */
    if (map_bar(vp, bar) != 0) continue;
    *slot = vp->bar_va[bar] + off;
    if (type == VIRTIO_PCI_CAP_NOTIFY_CFG) {
      pci_device_cfg_rd32(vp->bdf, caps[i] + 16, &mult);
      vp->notify_mult = mult;
    }
    if (type == VIRTIO_PCI_CAP_DEVICE_CFG) vp->device_len = len;
  }
  if (!vp->common || !vp->notify_base || !vp->isr || !vp->device) {
    *why = "virtio capabilities not found (not a virtio 1.x device?)";
    vp_close(vp);
    return ENOTSUP;
  }
  vp->num_queues = r16(vp->common, CC_NUMQ);
  return 0;
}

void vp_close(vp_dev_t *vp) {
  if (vp->common) w8(vp->common, CC_STATUS, 0);
  if (vp->msix_cap) {
    if (vp->msix_on) pci_device_cfg_cap_disable(vp->hdl, pci_reqType_e_ADVISORY, vp->msix_cap);
    free(vp->msix_cap);
  }
  for (int i = 0; i < 6; i++)
    if (vp->bar_va[i]) munmap_device_memory((void *)vp->bar_va[i], vp->bar_len[i]);
  if (vp->hdl) pci_device_detach(vp->hdl);
  memset(vp, 0, sizeof(*vp));
}

int vp_reset(vp_dev_t *vp) {
  w8(vp->common, CC_STATUS, 0);
  for (int i = 0; i < 1000; i++) {
    if (r8(vp->common, CC_STATUS) == 0) return 0;
    sleep_us(1000);
  }
  return ETIMEDOUT;
}

uint8_t vp_status(const vp_dev_t *vp) { return r8(vp->common, CC_STATUS); }

void vp_set_status(vp_dev_t *vp, uint8_t bits) {
  w8(vp->common, CC_STATUS, (uint8_t)(r8(vp->common, CC_STATUS) | bits));
}

int vp_negotiate(vp_dev_t *vp, uint64_t want, uint64_t *got) {
  vp_set_status(vp, VIRTIO_STATUS_ACK);
  vp_set_status(vp, VIRTIO_STATUS_DRIVER);
  w32(vp->common, CC_DFSELECT, 0);
  uint64_t have = r32(vp->common, CC_DF);
  w32(vp->common, CC_DFSELECT, 1);
  have |= (uint64_t)r32(vp->common, CC_DF) << 32;
  const uint64_t use = (want | VIRTIO_F_VERSION_1) & have;
  if (!(use & VIRTIO_F_VERSION_1)) {
    vp_set_status(vp, VIRTIO_STATUS_FAILED);
    return ENOTSUP;
  }
  w32(vp->common, CC_GFSELECT, 0);
  w32(vp->common, CC_GF, (uint32_t)use);
  w32(vp->common, CC_GFSELECT, 1);
  w32(vp->common, CC_GF, (uint32_t)(use >> 32));
  vp_set_status(vp, VIRTIO_STATUS_FEATURES_OK);
  if (!(vp_status(vp) & VIRTIO_STATUS_FEATURES_OK)) {
    vp_set_status(vp, VIRTIO_STATUS_FAILED);
    return ENOTSUP;
  }
  if (got) *got = use;
  return 0;
}

int vp_queue_setup(vp_dev_t *vp, vq_t *q, uint16_t index, uint16_t max_size, vp_dma_t *arena,
                   uint16_t msix_vector) {
  memset(q, 0, sizeof(*q));
  if (index >= vp->num_queues) return ENOENT;
  w16(vp->common, CC_Q_SELECT, index);
  uint16_t size = r16(vp->common, CC_Q_SIZE);
  if (size == 0) return ENOENT;
  if (max_size > VQ_MAX_SIZE) max_size = VQ_MAX_SIZE;
  while (size > max_size) size >>= 1;
  w16(vp->common, CC_Q_SIZE, size);

  uint64_t dpa, apa, upa;
  void *desc = vp_dma_alloc(arena, 16u * size, 16, &dpa);
  void *avail = vp_dma_alloc(arena, 6u + 2u * size, 4, &apa);
  void *used = vp_dma_alloc(arena, 6u + 8u * size, 4, &upa);
  if (!desc || !avail || !used) return ENOMEM;
  memset(desc, 0, 16u * size);
  memset(avail, 0, 6u + 2u * size);
  memset(used, 0, 6u + 8u * size);

  q->index = index;
  q->size = size;
  q->desc = desc;
  q->avail = avail;
  q->used_hdr = used;
  q->used_ring = (volatile vq_used_elem_t *)((uint8_t *)used + 4);
  for (uint16_t i = 0; i < size; i++) q->desc[i].next = (uint16_t)(i + 1);
  q->free_head = 0;
  q->num_free = size;

  w64(vp->common, CC_Q_DESCLO, dpa);
  w64(vp->common, CC_Q_AVAILLO, apa);
  w64(vp->common, CC_Q_USEDLO, upa);
  if (vp->msix_on) {
    w16(vp->common, CC_Q_MSIX, msix_vector);
    if (r16(vp->common, CC_Q_MSIX) != msix_vector) return EIO;
  }
  const uint16_t noff = r16(vp->common, CC_Q_NOFF);
  q->notify = (volatile uint16_t *)(vp->notify_base + (size_t)noff * vp->notify_mult);
  w16(vp->common, CC_Q_ENABLE, 1);
  return 0;
}

void vp_driver_ok(vp_dev_t *vp) { vp_set_status(vp, VIRTIO_STATUS_DRIVER_OK); }

int vp_irq_msix(vp_dev_t *vp, int *irq) {
  const int idx = pci_device_find_capid(vp->bdf, CAPID_MSIX);
  if (idx < 0) {
    snprintf(vp->irq_why, sizeof(vp->irq_why), "no MSI-X capability");
    return ENOTSUP;
  }
  pci_cap_t cap = NULL;
  pci_err_t e = pci_device_read_cap(vp->bdf, &cap, (uint_t)idx);
  if (e != PCI_ERR_OK || cap == NULL) {
    snprintf(vp->irq_why, sizeof(vp->irq_why), "MSI-X module not loaded (err %d)", (int)e);
    return ENOTSUP;
  }
  const char *step = "set_nirq";
  if ((e = cap_msix_set_nirq(vp->hdl, cap, 1)) != PCI_ERR_OK ||
      (step = "set_irq_entry", e = cap_msix_set_irq_entry(vp->hdl, cap, 0, 0)) != PCI_ERR_OK ||
      (step = "cap_enable", e = pci_device_cfg_cap_enable(vp->hdl, pci_reqType_e_MANDATORY, cap)) != PCI_ERR_OK) {
    snprintf(vp->irq_why, sizeof(vp->irq_why), "MSI-X %s failed (err %d)", step, (int)e);
    free(cap);
    return EIO;
  }
  vp->msix_cap = cap;
  vp->msix_on = true;
  pci_irq_t irqs[4];
  int_t n = 4;
  if ((e = pci_device_read_irq(vp->hdl, &n, irqs)) != PCI_ERR_OK || n < 1 || irqs[0] < 0) {
    snprintf(vp->irq_why, sizeof(vp->irq_why), "MSI-X read_irq failed (err %d, n %d)", (int)e, (int)n);
    goto fail;
  }
  cap_msix_unmask_irq_entry(vp->hdl, cap, 0);
  w16(vp->common, CC_MSIX, 0);
  if (r16(vp->common, CC_MSIX) != 0) {
    snprintf(vp->irq_why, sizeof(vp->irq_why), "device refused MSI-X config vector");
    goto fail;
  }
  *irq = irqs[0];
  return 0;
fail:
  pci_device_cfg_cap_disable(vp->hdl, pci_reqType_e_ADVISORY, cap);
  free(cap);
  vp->msix_cap = NULL;
  vp->msix_on = false;
  return EIO;
}

int vp_irq_intx(vp_dev_t *vp, int *irq) {
  pci_irq_t irqs[4];
  int_t n = 4;
  if (pci_device_read_irq(vp->hdl, &n, irqs) != PCI_ERR_OK || n < 1 || irqs[0] < 0) return ENOTSUP;
  *irq = irqs[0];
  return 0;
}

uint8_t vp_isr_read(vp_dev_t *vp) { return r8(vp->isr, 0); }

uint32_t vp_dev_cfg32(const vp_dev_t *vp, unsigned off) {
  return off + 4 <= vp->device_len ? r32(vp->device, off) : 0;
}
