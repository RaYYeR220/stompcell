/* stompcell-ctl: the control plane as a QNX resource manager. It runs as its
 * own process, so nothing it does can stop the audio.
 *
 *   /dev/stompcell/preset          read: the whole preset; write: "key = value" lines
 *   /dev/stompcell/param/<key>     read/write one parameter (e.g. reverb.mix)
 *   /dev/stompcell/cell/<stage>    read: health and counters; write: kill | crash |
 *                                  hang | late | garbage | heal
 *   /dev/stompcell/status          read: JSON snapshot of the engine
 *   /dev/stompcell/trace           read: the last blocks as CSV
 *   /dev/stompcell/pcm             read: the output audio, mono s16le 48 kHz (loop mode)
 *
 *   echo 0.35 > /dev/stompcell/param/reverb.mix
 *   echo kill > /dev/stompcell/cell/amp
 *
 * The files belong to root. `stompcell-ctl --group <gid>` gives them to that
 * group, so a bridge running as its own user can use the writable ones
 * without being root (the secured image does this, see docs/security.md).
 */
/* iofunc.h first: it makes RESMGR_OCB_T an iofunc_ocb_t for the headers after it */
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "sc_shm.h"

#define ROOT "/dev/stompcell"
#define OUT_MAX 65536

typedef enum { F_PRESET, F_PARAM, F_CELL, F_STATUS, F_TRACE, F_PCM } ftype;

typedef struct {
  iofunc_attr_t attr; /* must be first: the OCB's attr points here */
  ftype type;
  int index; /* param key index or stage */
} sc_file;

static sc_shm *g_shm;
static sc_file g_files[64];
static int g_nfiles;
static int g_group = -1; /* --group: group of every file; -1 leaves them root's */

/* ---- content -------------------------------------------------------------- */

typedef struct {
  char *buf;
  size_t len, cap;
} sbuf;

static void sb_printf(sbuf *b, const char *fmt, ...) {
  if (b->len >= b->cap) return;
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(b->buf + b->len, b->cap - b->len, fmt, ap);
  va_end(ap);
  if (n > 0) b->len += (size_t)n < b->cap - b->len ? (size_t)n : b->cap - b->len - 1;
}

static void render_cell(sbuf *b, int k) {
  const sc_fsm *f = &g_shm->fsm[k];
  const sc_shm_cell *c = &g_shm->cell[k];
  static const char *links[] = {"absent", "starting", "connected", "gone"};
  static const char *faults[] = {"none", "late", "hang", "garbage", "crash"};
  uint32_t link = atomic_load(&c->link), fault = atomic_load(&c->fault);
  sb_printf(b, "stage %s\nhealth %s\nprocess %s\npid %d\nprocesses_started %u\nfault %s\n", sc_stage_name(k),
            sc_health_name(f->health), links[link < 4 ? link : 0], atomic_load(&c->pid), atomic_load(&c->starts),
            faults[fault < 5 ? fault : 0]);
  sb_printf(b, "ok %llu\nlate %llu\ndead %llu\ngarbage %llu\nbenched %llu\nrecovered %llu\nkills %llu\n",
            (unsigned long long)f->n_ok, (unsigned long long)f->n_late, (unsigned long long)f->n_dead,
            (unsigned long long)f->n_garbage, (unsigned long long)f->n_benches,
            (unsigned long long)f->n_recoveries, (unsigned long long)atomic_load(&c->kills));
  sb_printf(b, "last_us %.1f\nmax_us %.1f\n", (double)atomic_load(&c->last_ns) / 1000.0,
            (double)atomic_load(&c->max_ns) / 1000.0);
}

static void render_status(sbuf *b) {
  static const char *modes[] = {"idle", "live", "render", "loop"};
  uint32_t mode = atomic_load(&g_shm->mode);
  sb_printf(b, "{\"mode\":\"%s\",\"block\":%llu,\"silent_blocks\":%llu,\"scrubbed\":%llu,\"overruns\":%llu,"
               "\"spine_max_us\":%.1f,\"spine_pid\":%d,\"preset\":\"%s\",\"cells\":[",
            modes[mode < 4 ? mode : 0], (unsigned long long)atomic_load(&g_shm->period),
            (unsigned long long)atomic_load(&g_shm->silent_blocks), (unsigned long long)atomic_load(&g_shm->scrubbed),
            (unsigned long long)atomic_load(&g_shm->overruns), (double)atomic_load(&g_shm->spine_max_ns) / 1000.0,
            atomic_load(&g_shm->spine_pid), g_shm->preset.name);
  for (int k = 0; k < SC_N_STAGES; k++) {
    const sc_fsm *f = &g_shm->fsm[k];
    const sc_shm_cell *c = &g_shm->cell[k];
    sb_printf(b,
              "%s{\"stage\":\"%s\",\"health\":\"%s\",\"pid\":%d,\"processes\":%u,\"ok\":%llu,\"late\":%llu,"
              "\"dead\":%llu,\"garbage\":%llu,\"benched\":%llu,\"recovered\":%llu,\"kills\":%llu,"
              "\"last_us\":%.1f,\"max_us\":%.1f}",
              k ? "," : "", sc_stage_name(k), sc_health_name(f->health), atomic_load(&c->pid),
              atomic_load(&c->starts), (unsigned long long)f->n_ok, (unsigned long long)f->n_late,
              (unsigned long long)f->n_dead, (unsigned long long)f->n_garbage, (unsigned long long)f->n_benches,
              (unsigned long long)f->n_recoveries, (unsigned long long)atomic_load(&c->kills),
              (double)atomic_load(&c->last_ns) / 1000.0, (double)atomic_load(&c->max_ns) / 1000.0);
  }
  sb_printf(b, "],\"events\":[");
  uint32_t n = atomic_load(&g_shm->event_head), first = n > 32 ? n - 32 : 0;
  for (uint32_t i = first; i < n; i++) {
    const sc_event_rec *e = &g_shm->events[i % SC_EVENT_LEN];
    sb_printf(b, "%s{\"block\":%llu,\"stage\":\"%s\",\"from\":\"%s\",\"to\":\"%s\"}", i > first ? "," : "",
              (unsigned long long)e->period, sc_stage_name(e->stage), sc_health_name(e->from),
              sc_health_name(e->to));
  }
  sb_printf(b, "]}\n");
}

static void render_trace(sbuf *b) {
  sb_printf(b, "block,spine_us,rms,h_gate,h_amp,h_cab,h_delay,h_reverb\n");
  uint32_t n = atomic_load(&g_shm->trace_head), first = n > 750 ? n - 750 : 0; /* last ~1 s */
  for (uint32_t i = first; i < n; i++) {
    const sc_trace_rec *t = &g_shm->trace[i % SC_TRACE_LEN];
    sb_printf(b, "%llu,%u,%.5f,%u,%u,%u,%u,%u\n", (unsigned long long)t->period, t->spine_us, (double)t->rms,
              t->health[0], t->health[1], t->health[2], t->health[3], t->health[4]);
  }
}

static size_t render(const sc_file *f, char *out, size_t cap) {
  sbuf b = {out, 0, cap};
  sc_preset p;
  switch (f->type) {
    case F_PRESET:
      if (sc_shm_read_preset(g_shm, &p, NULL) == 0) {
        int n = sc_preset_format(&p, out, cap);
        b.len = n > 0 ? (size_t)n : 0;
      }
      break;
    case F_PARAM: {
      char v[SC_NAME_MAX];
      if (sc_shm_read_preset(g_shm, &p, NULL) == 0 && sc_preset_get(&p, sc_preset_keys()[f->index], v, sizeof(v)) == 0)
        sb_printf(&b, "%s\n", v);
      break;
    }
    case F_CELL: render_cell(&b, f->index); break;
    case F_STATUS: render_status(&b); break;
    case F_TRACE: render_trace(&b); break;
    case F_PCM: break;
  }
  return b.len;
}

/* ---- writes ----------------------------------------------------------------- */

static int apply_write(const sc_file *f, char *text) {
  sc_preset p;
  char err[128];
  /* strip trailing newline / spaces */
  size_t n = strlen(text);
  while (n && (text[n - 1] == '\n' || text[n - 1] == '\r' || text[n - 1] == ' ')) text[--n] = 0;
  switch (f->type) {
    case F_PRESET:
      if (sc_shm_read_preset(g_shm, &p, NULL) != 0) return EAGAIN;
      if (sc_preset_parse(&p, text, err, sizeof(err)) != 0) return EINVAL;
      sc_shm_write_preset(g_shm, &p);
      return EOK;
    case F_PARAM:
      if (sc_shm_read_preset(g_shm, &p, NULL) != 0) return EAGAIN;
      if (sc_preset_set(&p, sc_preset_keys()[f->index], text) != 0) return EINVAL;
      sc_shm_write_preset(g_shm, &p);
      return EOK;
    case F_CELL: {
      sc_shm_cell *c = &g_shm->cell[f->index];
      if (!strcmp(text, "kill")) atomic_fetch_add(&c->kill_req, 1);
      else if (!strcmp(text, "crash")) atomic_store(&c->fault, SC_CF_CRASH);
      else if (!strcmp(text, "hang")) atomic_store(&c->fault, SC_CF_HANG);
      else if (!strcmp(text, "late")) atomic_store(&c->fault, SC_CF_LATE);
      else if (!strcmp(text, "garbage")) atomic_store(&c->fault, SC_CF_GARBAGE);
      else if (!strcmp(text, "heal")) atomic_store(&c->fault, SC_CF_NONE);
      else return EINVAL;
      return EOK;
    }
    default: return EROFS;
  }
}

/* ---- resource manager callbacks ----------------------------------------- */

/* /dev/stompcell/pcm: mono 16-bit samples of the spine's output. The file
 * offset counts samples since the spine started (in bytes); a new reader
 * starts 250 ms behind the newest sample, a reader that fell more than the
 * ring behind skips ahead. Reads never block: no new audio, no bytes. */
static int read_pcm(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
  static int16_t out[SC_PCM_RING / 4];
  const uint64_t w = atomic_load_explicit(&g_shm->pcm_write, memory_order_acquire);
  uint64_t r = (uint64_t)ocb->offset / 2;
  if (ocb->offset == 0 || w - r > SC_PCM_RING - SC_RATE) r = w > SC_RATE / 4 ? w - SC_RATE / 4 : 0;
  uint64_t n = w > r ? w - r : 0;
  if (n > msg->i.nbytes / 2) n = msg->i.nbytes / 2;
  if (n > sizeof(out) / 2) n = sizeof(out) / 2;
  for (uint64_t i = 0; i < n; i++) out[i] = g_shm->pcm[(r + i) % SC_PCM_RING];
  ocb->offset = (off_t)((r + n) * 2);
  _IO_SET_READ_NBYTES(ctp, n * 2);
  if (!n) return _RESMGR_NPARTS(0);
  SETIOV(ctp->iov, out, n * 2);
  return _RESMGR_NPARTS(1);
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb) {
  int status = iofunc_read_verify(ctp, msg, ocb, NULL);
  if (status != EOK) return status;
  if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
  if (((const sc_file *)ocb->attr)->type == F_PCM) return read_pcm(ctp, msg, ocb);
  static char out[OUT_MAX];
  const sc_file *f = (const sc_file *)ocb->attr;
  size_t len = render(f, out, sizeof(out));
  size_t off = (size_t)ocb->offset;
  size_t n = off < len ? len - off : 0;
  if (n > msg->i.nbytes) n = msg->i.nbytes;
  _IO_SET_READ_NBYTES(ctp, n);
  if (n) {
    SETIOV(ctp->iov, out + off, n);
    ocb->offset += n;
    return _RESMGR_NPARTS(1);
  }
  return _RESMGR_NPARTS(0);
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb) {
  int status = iofunc_write_verify(ctp, msg, ocb, NULL);
  if (status != EOK) return status;
  if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
  const size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
  char text[4096];
  if (nbytes >= sizeof(text)) return EFBIG;
  if (resmgr_msgget(ctp, text, nbytes, sizeof(msg->i)) != (ssize_t)nbytes) return EIO;
  text[nbytes] = 0;
  const sc_file *f = (const sc_file *)ocb->attr;
  status = apply_write(f, text);
  if (status != EOK) return status;
  _IO_SET_WRITE_NBYTES(ctp, nbytes);
  return _RESMGR_NPARTS(0);
}

static resmgr_connect_funcs_t g_connect;
static resmgr_io_funcs_t g_io;

static int attach(dispatch_t *dpp, const char *path, ftype t, int index, mode_t mode) {
  if (g_nfiles >= (int)(sizeof(g_files) / sizeof(g_files[0]))) return -1;
  sc_file *f = &g_files[g_nfiles++];
  iofunc_attr_init(&f->attr, S_IFREG | mode, NULL, NULL);
  if (g_group >= 0) f->attr.gid = (gid_t)g_group;
  f->type = t;
  f->index = index;
  resmgr_attr_t rattr;
  memset(&rattr, 0, sizeof(rattr));
  rattr.nparts_max = 1;
  rattr.msg_max_size = 8192;
  if (resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &g_connect, &g_io, &f->attr) == -1) {
    fprintf(stderr, "stompcell-ctl: attach %s: %s\n", path, strerror(errno));
    return -1;
  }
  return 0;
}

int main(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--group") && i + 1 < argc) {
      g_group = atoi(argv[++i]);
    } else {
      fprintf(stderr, "usage: stompcell-ctl [--group gid]\n");
      return 2;
    }
  }
  for (int tries = 0; tries < 500 && !g_shm; tries++) {
    g_shm = sc_shm_open_existing(1);
    if (!g_shm) usleep(20000);
  }
  if (!g_shm) {
    perror("stompcell-ctl: shared memory (is the spine running?)");
    return 1;
  }
  dispatch_t *dpp = dispatch_create();
  if (!dpp) return 1;
  iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_connect, _RESMGR_IO_NFUNCS, &g_io);
  g_io.read = io_read;
  g_io.write = io_write;

  char path[128];
  attach(dpp, ROOT "/preset", F_PRESET, 0, 0664);
  attach(dpp, ROOT "/status", F_STATUS, 0, 0444);
  attach(dpp, ROOT "/trace", F_TRACE, 0, 0444);
  attach(dpp, ROOT "/pcm", F_PCM, 0, 0444);
  const char *const *keys = sc_preset_keys();
  for (int i = 0; keys[i]; i++) {
    snprintf(path, sizeof(path), ROOT "/param/%s", keys[i]);
    attach(dpp, path, F_PARAM, i, 0664);
  }
  for (int k = 0; k < SC_N_STAGES; k++) {
    snprintf(path, sizeof(path), ROOT "/cell/%s", sc_stage_name(k));
    attach(dpp, path, F_CELL, k, 0664);
  }

  dispatch_context_t *ctp = dispatch_context_alloc(dpp);
  for (;;) {
    ctp = dispatch_block(ctp);
    if (!ctp) continue;
    dispatch_handler(ctp);
  }
}
