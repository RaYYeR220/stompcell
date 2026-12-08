#include "rt.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint64_t sc_now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

typedef union {
  struct _pulse pulse;
  sc_cell_msg msg;
} rt_buf;

int sc_rt_init(sc_rt *rt, sc_shm *shm, sc_conductor *cond) {
  memset(rt, 0, sizeof(*rt));
  rt->shm = shm;
  rt->cond = cond;
  rt->waiting = -1;
  unsigned flags = _NTO_CHF_DISCONNECT | _NTO_CHF_FIXED_PRIORITY;
#ifdef _NTO_CHF_PUBLIC
  flags |= _NTO_CHF_PUBLIC; /* cells in other processes connect by name */
#endif
  rt->chid = ChannelCreate(flags);
  if (rt->chid == -1) return -1;
  dispatch_t *dpp = dispatch_create_channel(rt->chid, DISPATCH_FLAG_NOLOCK);
  if (!dpp) return -1;
  rt->att = name_attach(dpp, SC_RT_NAME, 0);
  if (!rt->att) return -1;
  for (int i = 0; i < SC_N_STAGES; i++) rt->done[i] = UINT64_MAX;
  return 0;
}

static void set_link(sc_rt *rt, int k, sc_cell_link l) {
  atomic_store_explicit(&rt->shm->cell[k].link, (uint32_t)l, memory_order_release);
}

static void reply_go(sc_rt *rt, int k) {
  sc_cell_cmd cmd = {.cmd = SC_CMD_GO,
                     .preset_gen = atomic_load_explicit(&rt->shm->preset_gen, memory_order_acquire),
                     .period = rt->period};
  rt->has_pending[k] = 0;
  rt->t_dispatch[k] = sc_now_ns();
  if (MsgReply(rt->pending[k], EOK, &cmd, sizeof(cmd)) == 0)
    rt->dispatched[k] = 1;
  /* else: the cell died after it sent; its disconnect pulse is on the way */
}

static void handle(sc_rt *rt, rcvid_t rcvid, rt_buf *b, struct _msg_info *info) {
  if (rcvid == 0) {
    if (b->pulse.code == _PULSE_CODE_DISCONNECT) {
      const int scoid = b->pulse.scoid; /* QNX 8: the scoid field, not value */
      for (int k = 0; k < SC_N_STAGES; k++) {
        if (rt->scoid[k] == scoid && !rt->dead[k]) {
          rt->dead[k] = 1;
          rt->has_pending[k] = 0;
          rt->scoid[k] = 0;
          rt->pid[k] = 0;
          set_link(rt, k, SC_LINK_GONE);
          atomic_store_explicit(&rt->shm->cell[k].pid, 0, memory_order_relaxed);
        }
      }
      ConnectDetach(scoid);
    }
    return;
  }
  if (info->msglen < (ssize_t)sizeof(sc_cell_msg) || b->msg.stage >= SC_N_STAGES ||
      (b->msg.type != SC_MSG_READY && b->msg.type != SC_MSG_DONE)) {
    fprintf(stderr, "spine: rejected message (len %ld, type 0x%x, stage %u)\n", (long)info->msglen,
            b->msg.type, b->msg.stage);
    MsgError(rcvid, EINVAL);
    return;
  }
  const int k = b->msg.stage;
  if (b->msg.type == SC_MSG_READY) {
    /* a new process for this stage */
    rt->dead[k] = 0;
    rt->scoid[k] = info->scoid;
    rt->pid[k] = b->msg.pid;
    atomic_store_explicit(&rt->shm->cell[k].pid, b->msg.pid, memory_order_relaxed);
    set_link(rt, k, SC_LINK_CONNECTED);
    sc_conductor_cell_connected(rt->cond, k);
  } else if (b->msg.period != UINT64_MAX) {
    rt->done[k] = b->msg.period;
  }
  rt->pending[k] = rcvid;
  rt->has_pending[k] = 1;
  /* A cell that was busy when its block came up may still make it. */
  if (k == rt->waiting && !rt->dispatched[k] && rt->done[k] != rt->period) reply_go(rt, k);
}

static int receive(sc_rt *rt, uint64_t timeout_ns) {
  rt_buf b;
  struct _msg_info info;
  uint64_t t = timeout_ns;
  TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &t, NULL);
  rcvid_t r = MsgReceive(rt->chid, &b, sizeof(b), &info);
  if (r == -1) return -1;
  handle(rt, r, &b, &info);
  return 0;
}

void sc_rt_drain(sc_rt *rt) {
  while (receive(rt, 0) == 0) {
  }
}

int sc_rt_wait_all_ready(sc_rt *rt, uint64_t timeout_ns) {
  const uint64_t end = sc_now_ns() + timeout_ns;
  for (;;) {
    int all = 1;
    for (int k = 0; k < SC_N_STAGES; k++)
      if (!rt->has_pending[k]) all = 0;
    if (all) return 0;
    const uint64_t now = sc_now_ns();
    if (now >= end) return -1;
    receive(rt, end - now);
  }
}

static void rt_start(void *ctx, int stage, const float *in, int n, uint64_t period) {
  sc_rt *rt = ctx;
  rt->rtt_ns[stage] = 0;
  rt->period = period;
  rt->dispatched[stage] = 0;
  rt->waiting = stage;
  memcpy(rt->shm->cell[stage].in, in, (size_t)n * sizeof(float));
  if (rt->has_pending[stage]) reply_go(rt, stage);
}

static sc_result rt_wait(void *ctx, int stage, float *out, int n, uint64_t deadline_ns) {
  sc_rt *rt = ctx;
  sc_result r = SC_RES_LATE;
  for (;;) {
    if (rt->dead[stage]) {
      r = SC_RES_DEAD;
      break;
    }
    if (rt->dispatched[stage] && rt->done[stage] == rt->period) {
      memcpy(out, rt->shm->cell[stage].out, (size_t)n * sizeof(float));
      const uint64_t rtt = sc_now_ns() - rt->t_dispatch[stage];
      rt->rtt_ns[stage] = rtt;
      sc_shm_cell *c = &rt->shm->cell[stage];
      atomic_store_explicit(&c->rtt_last_ns, rtt, memory_order_relaxed);
      if (rtt > atomic_load_explicit(&c->rtt_max_ns, memory_order_relaxed))
        atomic_store_explicit(&c->rtt_max_ns, rtt, memory_order_relaxed);
      r = SC_RES_OK;
      break;
    }
    const uint64_t now = sc_now_ns();
    if (now >= deadline_ns) {
      r = atomic_load_explicit(&rt->shm->cell[stage].link, memory_order_acquire) == SC_LINK_CONNECTED
              ? SC_RES_LATE
              : SC_RES_DEAD;
      break;
    }
    receive(rt, deadline_ns - now);
  }
  rt->waiting = -1;
  return r;
}

/* The conductor asks for a kill when a cell keeps missing. Only kill a cell
 * that is really stuck: it holds a block and has not answered for
 * SC_HANG_NS. A cell waiting for work is alive (it was only slow, e.g. the
 * whole machine stalled), so it is left alone. */
#define SC_HANG_NS 20000000ull
static void rt_kill(void *ctx, int stage) {
  sc_rt *rt = ctx;
  if (rt->pid[stage] <= 0 || rt->has_pending[stage]) return;
  if (sc_now_ns() - rt->t_dispatch[stage] < SC_HANG_NS) return;
  if (kill(rt->pid[stage], SIGKILL) == 0) {
    rt->kills[stage]++;
    atomic_fetch_add_explicit(&rt->shm->cell[stage].kills, 1u, memory_order_relaxed);
  }
}

const sc_cell_ops sc_rt_ops = {rt_start, rt_wait, rt_kill};

void sc_rt_shutdown(sc_rt *rt) {
  sc_cell_cmd cmd = {.cmd = SC_CMD_EXIT};
  for (int k = 0; k < SC_N_STAGES; k++)
    if (rt->has_pending[k]) MsgReply(rt->pending[k], EOK, &cmd, sizeof(cmd));
  for (int k = 0; k < SC_N_STAGES; k++)
    if (rt->pid[k] > 0) kill(rt->pid[k], SIGTERM);
  if (rt->att) name_detach(rt->att, 0);
}
