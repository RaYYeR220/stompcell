#include "sc_shm.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

sc_shm *sc_shm_create(void) {
  shm_unlink(SC_SHM_NAME);
  int fd = shm_open(SC_SHM_NAME, O_RDWR | O_CREAT | O_EXCL, 0660);
  if (fd < 0) return NULL;
  if (ftruncate(fd, (off_t)sizeof(sc_shm)) != 0) {
    close(fd);
    return NULL;
  }
  sc_shm *m = mmap(NULL, sizeof(sc_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  if (m == MAP_FAILED) return NULL;
  memset(m, 0, sizeof(*m));
  m->magic = SC_SHM_MAGIC;
  m->version = SC_SHM_VERSION;
  return m;
}

sc_shm *sc_shm_open_existing(int writable) {
  int fd = shm_open(SC_SHM_NAME, writable ? O_RDWR : O_RDONLY, 0);
  if (fd < 0) return NULL;
  sc_shm *m = mmap(NULL, sizeof(sc_shm), PROT_READ | (writable ? PROT_WRITE : 0), MAP_SHARED, fd, 0);
  close(fd);
  if (m == MAP_FAILED) return NULL;
  if (m->magic != SC_SHM_MAGIC || m->version != SC_SHM_VERSION) {
    munmap(m, sizeof(sc_shm));
    errno = EPROTO;
    return NULL;
  }
  return m;
}

int sc_shm_read_preset(const sc_shm *m, sc_preset *out, uint32_t *gen_out) {
  for (int tries = 0; tries < 100; tries++) {
    uint32_t g1 = atomic_load_explicit(&((sc_shm *)m)->preset_gen, memory_order_acquire);
    if (g1 & 1u) continue; /* writer in progress */
    memcpy(out, &m->preset, sizeof(*out));
    atomic_thread_fence(memory_order_acquire);
    uint32_t g2 = atomic_load_explicit(&((sc_shm *)m)->preset_gen, memory_order_relaxed);
    if (g1 == g2) {
      if (gen_out) *gen_out = g1;
      return 0;
    }
  }
  return -1;
}

void sc_shm_write_preset(sc_shm *m, const sc_preset *p) {
  atomic_fetch_add_explicit(&m->preset_gen, 1u, memory_order_acq_rel); /* odd: writing */
  atomic_thread_fence(memory_order_release);
  memcpy(&m->preset, p, sizeof(*p));
  atomic_fetch_add_explicit(&m->preset_gen, 1u, memory_order_release); /* even: stable */
}

void sc_shm_event(sc_shm *m, uint64_t t_ns, uint64_t period, int stage, int from, int to) {
  uint32_t h = atomic_fetch_add_explicit(&m->event_head, 1u, memory_order_relaxed);
  sc_event_rec *e = &m->events[h % SC_EVENT_LEN];
  e->t_ns = t_ns;
  e->period = period;
  e->stage = (uint8_t)stage;
  e->from = (uint8_t)from;
  e->to = (uint8_t)to;
}
