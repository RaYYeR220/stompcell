/* stompcell-spine: owns the audio path, runs the conductor every block, keeps
 * the fallbacks warm, and supervises the cell processes.
 *
 *   stompcell-spine --render IN.wav OUT.wav [--preset FILE] [--assets DIR]
 *                   [--cell PATH] [--fault stage:kind@t[-t2]]... [--fast]
 *                   [--report FILE] [--trace FILE]
 *     kind: kill | crash | hang | late | garbage   (times in seconds)
 *   stompcell-spine --live [--preset FILE] [--assets DIR] [--device NAME]
 */
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>

#include "admin.h"
#include "rt.h"
#include "spine.h"
#include "stompcell/wav.h"

#define MAX_ACTIONS 32

typedef struct {
  int stage;
  char kind[16];
  uint64_t from, to; /* blocks; to = UINT64_MAX for one-shot actions */
  int done_start, done_end;
  int pid_before;
} sc_action;

static sc_action g_act[MAX_ACTIONS];
static int g_nact;

static int parse_action(const char *spec) {
  if (g_nact >= MAX_ACTIONS) return -1;
  char st[16], kind[16];
  double a = 0, b = -1;
  int n = sscanf(spec, "%15[a-z]:%15[a-z]@%lf-%lf", st, kind, &a, &b);
  if (n < 3) return -1;
  sc_action *x = &g_act[g_nact];
  memset(x, 0, sizeof(*x));
  x->stage = sc_stage_kind_from_name(st);
  if (x->stage < 0) return -1;
  if (strcmp(kind, "kill") && strcmp(kind, "crash") && strcmp(kind, "hang") && strcmp(kind, "late") &&
      strcmp(kind, "garbage"))
    return -1;
  snprintf(x->kind, sizeof(x->kind), "%s", kind);
  x->from = (uint64_t)(a * SC_RATE / SC_BLOCK + 0.5);
  x->to = n == 4 ? (uint64_t)(b * SC_RATE / SC_BLOCK + 0.5) : UINT64_MAX;
  g_nact++;
  return 0;
}

static void apply_actions(sc_shm *shm, uint64_t p) {
  for (int i = 0; i < g_nact; i++) {
    sc_action *x = &g_act[i];
    sc_shm_cell *c = &shm->cell[x->stage];
    if (!x->done_start && p >= x->from) {
      x->done_start = 1;
      x->pid_before = atomic_load(&c->pid);
      if (!strcmp(x->kind, "kill")) {
        if (x->pid_before > 0) kill(x->pid_before, SIGKILL);
      } else {
        sc_cell_fault f = !strcmp(x->kind, "crash") ? SC_CF_CRASH
                        : !strcmp(x->kind, "hang")  ? SC_CF_HANG
                        : !strcmp(x->kind, "late")  ? SC_CF_LATE
                                                    : SC_CF_GARBAGE;
        atomic_store(&c->fault, f);
      }
    }
    if (x->to != UINT64_MAX && !x->done_end && p > x->to) {
      x->done_end = 1;
      atomic_store(&c->fault, SC_CF_NONE);
    }
  }
}

/* Keep the spine's core busy at the lowest priority, so it never halts: in a
 * VM a halted vCPU wakes up late for the next block's timer. Any other thread
 * preempts it, so it only uses time nobody else wants. Not needed on hardware. */
static int g_keep_awake_cpu = -1;
static void *keep_awake_main(void *arg) {
  (void)arg;
  if (g_keep_awake_cpu >= 0) ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)(1u << g_keep_awake_cpu));
  struct sched_param sp = {.sched_priority = 1};
  pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
  for (;;) {
#if defined(__x86_64__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ volatile("yield");
#endif
  }
  return NULL;
}

static void set_fifo(int prio) {
  struct sched_param sp = {.sched_priority = prio};
  pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
}

void sc_spine_record(sc_spine *s, uint64_t p, uint64_t t0, const sc_period_report *rep,
                     const float *out, int n, uint64_t spine_ns) {
  sc_shm *shm = s->shm;
  double e = 0.0;
  int zero = 1;
  for (int i = 0; i < n; i++) {
    e += (double)out[i] * out[i];
    if (out[i] != 0.0f) zero = 0;
  }
  if (zero && s->in_rms_last > 1e-4f) atomic_fetch_add(&shm->silent_blocks, 1);
  uint32_t h = atomic_fetch_add_explicit(&shm->trace_head, 1u, memory_order_relaxed);
  sc_trace_rec *tr = &shm->trace[h % SC_TRACE_LEN];
  tr->period = p;
  for (int k = 0; k < SC_N_STAGES; k++) {
    tr->res[k] = (uint8_t)rep->res[k];
    tr->health[k] = (uint8_t)rep->health[k];
    if (rep->health[k] != s->prev_health[k]) {
      sc_shm_event(shm, t0, p, k, s->prev_health[k], rep->health[k]);
      s->prev_health[k] = rep->health[k];
    }
    shm->fsm[k] = s->chain->conductor.fsm[k];
  }
  tr->spine_us = (uint16_t)(spine_ns / 1000 > 65535 ? 65535 : spine_ns / 1000);
  tr->wake_us = (uint16_t)(s->wake_ns / 1000 > 65535 ? 65535 : s->wake_ns / 1000);
  for (int k = 0; k < SC_N_STAGES; k++) {
    uint64_t r = s->rt.rtt_ns[k] / 1000;
    tr->rtt_us[k] = (uint16_t)(r > 65535 ? 65535 : r);
    s->rt.rtt_ns[k] = 0;
  }
  tr->rms = (float)sqrt(e / (n ? n : 1));
  if (spine_ns > atomic_load(&shm->spine_max_ns)) atomic_store(&shm->spine_max_ns, spine_ns);
  atomic_store_explicit(&shm->period, p, memory_order_release);
  if (s->trace_f)
    fprintf(s->trace_f,
            "%llu,%.5f,%u,%u,%.6f,%.6f,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u,%u,%u,%u,%u,%.3f,%.3f,%.3f,%.3f,%.3f\n",
            (unsigned long long)p, (double)p * SC_BLOCK / SC_RATE, tr->spine_us, tr->wake_us,
            (double)s->in_rms_last, (double)tr->rms, tr->res[0], tr->res[1], tr->res[2], tr->res[3], tr->res[4],
            tr->health[0], tr->health[1], tr->health[2], tr->health[3], tr->health[4], tr->rtt_us[0],
            tr->rtt_us[1], tr->rtt_us[2], tr->rtt_us[3], tr->rtt_us[4], (double)rep->g1[0], (double)rep->g1[1],
            (double)rep->g1[2], (double)rep->g1[3], (double)rep->g1[4]);
}

static void write_report(const char *path, sc_spine *s, uint64_t blocks, int realtime) {
  FILE *f = fopen(path, "w");
  if (!f) return;
  sc_shm *shm = s->shm;
  fprintf(f, "{\n  \"os\": \"QNX\",\n  \"mode\": \"render\",\n  \"realtime_pacing\": %s,\n", realtime ? "true" : "false");
  fprintf(f, "  \"fallback\": \"%s\",\n", sc_fb_mode_name(s->chain->conductor.fb_mode));
  fprintf(f, "  \"preset\": \"%s\",\n  \"blocks\": %llu,\n  \"seconds\": %.3f,\n", s->chain->preset.name,
          (unsigned long long)blocks, (double)blocks * SC_BLOCK / SC_RATE);
  fprintf(f, "  \"silent_blocks\": %llu,\n  \"scrubbed\": %llu,\n  \"spine_overruns\": %llu,\n  \"spine_max_us\": %.1f,\n",
          (unsigned long long)atomic_load(&shm->silent_blocks), (unsigned long long)atomic_load(&shm->scrubbed),
          (unsigned long long)atomic_load(&shm->overruns), (double)atomic_load(&shm->spine_max_ns) / 1000.0);
  fprintf(f, "  \"stages\": {\n");
  for (int k = 0; k < SC_N_STAGES; k++) {
    const sc_fsm *m = &s->chain->conductor.fsm[k];
    fprintf(f,
            "    \"%s\": {\"ok\": %llu, \"late\": %llu, \"dead\": %llu, \"garbage\": %llu, \"skipped\": %llu, "
            "\"benched\": %llu, \"recovered\": %llu, \"kills\": %llu, \"processes\": %u, \"cell_max_us\": %.1f, "
            "\"round_trip_max_us\": %.1f, \"budget_us\": %.0f}%s\n",
            sc_stage_name(k), (unsigned long long)m->n_ok, (unsigned long long)m->n_late,
            (unsigned long long)m->n_dead, (unsigned long long)m->n_garbage, (unsigned long long)m->n_skipped,
            (unsigned long long)m->n_benches, (unsigned long long)m->n_recoveries,
            (unsigned long long)atomic_load(&shm->cell[k].kills), atomic_load(&shm->cell[k].starts),
            (double)atomic_load(&shm->cell[k].max_ns) / 1000.0,
            (double)atomic_load(&shm->cell[k].rtt_max_ns) / 1000.0,
            (double)s->chain->conductor.budget_ns[k] / 1000.0, k + 1 < SC_N_STAGES ? "," : "");
  }
  fprintf(f, "  },\n  \"faults\": [\n");
  for (int i = 0; i < g_nact; i++)
    fprintf(f, "    {\"stage\": \"%s\", \"kind\": \"%s\", \"at\": %.3f, \"pid\": %d}%s\n", sc_stage_name(g_act[i].stage),
            g_act[i].kind, (double)g_act[i].from * SC_BLOCK / SC_RATE, g_act[i].pid_before, i + 1 < g_nact ? "," : "");
  fprintf(f, "  ],\n  \"events\": [\n");
  uint32_t n = atomic_load(&shm->event_head);
  uint32_t first = n > SC_EVENT_LEN ? n - SC_EVENT_LEN : 0;
  for (uint32_t i = first; i < n; i++) {
    const sc_event_rec *e = &shm->events[i % SC_EVENT_LEN];
    fprintf(f, "    {\"t\": %.4f, \"stage\": \"%s\", \"from\": \"%s\", \"to\": \"%s\"}%s\n",
            (double)e->period * SC_BLOCK / SC_RATE, sc_stage_name(e->stage), sc_health_name(e->from),
            sc_health_name(e->to), i + 1 < n ? "," : "");
  }
  fprintf(f, "  ]\n}\n");
  fclose(f);
}

/* Parameter edits from the control process: cells apply them when their next
 * block arrives; the spine applies them to its fallbacks and output gain
 * here, between blocks. Captures and cabinets are not swapped live. */
static void apply_preset_changes(sc_spine *s) {
  uint32_t gen = atomic_load_explicit(&s->shm->preset_gen, memory_order_acquire);
  if (gen == s->preset_gen || (gen & 1u)) return;
  sc_preset p;
  if (sc_shm_read_preset(s->shm, &p, &gen) != 0) return;
  for (int k = 0; k < SC_N_STAGES; k++) sc_stage_apply(s->chain->fallback[k], &p);
  s->chain->out_gain = sc_db_to_lin(p.out_db);
  s->chain->preset = p;
  s->preset_gen = gen;
}

/* Write a block of output into the shared PCM ring the bridge streams from. */
static void pcm_push(sc_shm *shm, const float *o, int n) {
  uint64_t w = atomic_load_explicit(&shm->pcm_write, memory_order_relaxed);
  for (int i = 0; i < n; i++) {
    long v = lrintf(o[i] * 32767.0f);
    shm->pcm[(w + (uint64_t)i) % SC_PCM_RING] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
  }
  atomic_store_explicit(&shm->pcm_write, w + (uint64_t)n, memory_order_release);
}

static volatile sig_atomic_t g_stop_loop;
static void on_stop(int sig) {
  (void)sig;
  g_stop_loop = 1;
}

/* Loop mode: play a DI file through the chain forever, in real time, as if
 * it came from an input. Output goes to the shared PCM ring; parameter and
 * fault edits arrive through /dev/stompcell. */
static int run_loop(sc_spine *s, const char *in_path) {
  sc_wav w;
  char err[256];
  if (sc_wav_read(in_path, &w, err, sizeof(err)) != 0 || w.frames < SC_BLOCK) {
    fprintf(stderr, "spine: %s\n", err);
    return 2;
  }
  signal(SIGINT, on_stop);
  signal(SIGTERM, on_stop);
  atomic_store(&s->shm->mode, 3u);
  const uint64_t start = sc_now_ns() + 20000000ull;
  size_t pos = 0;
  float in[SC_BLOCK], mid[SC_BLOCK], o[SC_BLOCK];
  for (uint64_t p = 0; !g_stop_loop; p++) {
    for (int i = 0; i < SC_BLOCK; i++) {
      in[i] = w.samples[pos++];
      if (pos >= w.frames) pos = 0;
    }
    double ein = 0.0;
    for (int i = 0; i < SC_BLOCK; i++) ein += (double)in[i] * in[i];
    s->in_rms_last = (float)sqrt(ein / SC_BLOCK);
    const uint64_t t0 = start + p * SC_PERIOD_NS;
    struct timespec ts = {(time_t)(t0 / 1000000000ull), (long)(t0 % 1000000000ull)};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
    const uint64_t woke = sc_now_ns();
    s->wake_ns = woke > t0 ? woke - t0 : 0;
    apply_preset_changes(s);
    sc_rt_drain(&s->rt);
    sc_period_report rep;
    sc_conductor_run(&s->chain->conductor, in, mid, SC_BLOCK, p, t0 + s->wake_ns, &sc_rt_ops, &s->rt, &rep);
    atomic_fetch_add(&s->shm->scrubbed, (uint64_t)sc_chain_post(s->chain, mid, o, SC_BLOCK));
    pcm_push(s->shm, o, SC_BLOCK);
    const uint64_t t1 = sc_now_ns();
    if (t1 > t0 + SC_PERIOD_NS) atomic_fetch_add(&s->shm->overruns, 1);
    sc_spine_record(s, p, t0, &rep, o, SC_BLOCK, t1 - t0);
  }
  atomic_store(&s->shm->mode, 0u);
  sc_wav_free(&w);
  return 0;
}

static int run_render(sc_spine *s, const char *in_path, const char *out_path, int realtime,
                      const char *report, const char *trace) {
  sc_wav w;
  char err[256];
  if (sc_wav_read(in_path, &w, err, sizeof(err)) != 0) {
    fprintf(stderr, "spine: %s\n", err);
    return 2;
  }
  float *out = calloc(w.frames ? w.frames : 1, sizeof(float));
  if (trace) {
    s->trace_f = fopen(trace, "w");
    if (s->trace_f)
      fprintf(s->trace_f, "block,t,spine_us,wake_us,rms_in,rms_out,r_gate,r_amp,r_cab,r_delay,r_reverb,h_gate,h_amp,"
                          "h_cab,h_delay,h_reverb,rtt_gate,rtt_amp,rtt_cab,rtt_delay,rtt_reverb,g_gate,g_amp,g_cab,"
                          "g_delay,g_reverb\n");
  }
  atomic_store(&s->shm->mode, 2u);
  const uint64_t start = sc_now_ns() + 20000000ull;
  uint64_t p = 0;
  float in[SC_BLOCK], mid[SC_BLOCK], o[SC_BLOCK];
  for (size_t pos = 0; pos < w.frames; pos += SC_BLOCK, p++) {
    const int n = (int)((w.frames - pos) < SC_BLOCK ? (w.frames - pos) : SC_BLOCK);
    memset(in, 0, sizeof(in));
    memcpy(in, w.samples + pos, (size_t)n * sizeof(float));
    double ein = 0.0;
    for (int i = 0; i < n; i++) ein += (double)in[i] * in[i];
    s->in_rms_last = (float)sqrt(ein / n);

    uint64_t t0 = start + p * SC_PERIOD_NS;
    if (realtime) {
      struct timespec ts = {(time_t)(t0 / 1000000000ull), (long)(t0 % 1000000000ull)};
      clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
      const uint64_t woke = sc_now_ns();
      s->wake_ns = woke > t0 ? woke - t0 : 0;
    } else {
      t0 = sc_now_ns();
    }
    apply_actions(s->shm, p);
    sc_rt_drain(&s->rt);
    sc_period_report rep;
    /* stage deadlines count from when the block really started: a late wake-up
     * is the platform's, not the cells' */
    const uint64_t t_start = realtime ? t0 + s->wake_ns : t0;
    sc_conductor_run(&s->chain->conductor, in, mid, SC_BLOCK, p, t_start, &sc_rt_ops, &s->rt, &rep);
    atomic_fetch_add(&s->shm->scrubbed, (uint64_t)sc_chain_post(s->chain, mid, o, SC_BLOCK));
    memcpy(out + pos, o, (size_t)n * sizeof(float));
    const uint64_t t1 = sc_now_ns();
    if (realtime && t1 > t0 + SC_PERIOD_NS) atomic_fetch_add(&s->shm->overruns, 1);
    sc_spine_record(s, p, t0, &rep, o, n, t1 - t0);
  }
  atomic_store(&s->shm->mode, 0u);
  int rc = sc_wav_write24(out_path, out, w.frames, SC_RATE, 2) == 0 ? 0 : 1;
  if (report) write_report(report, s, p, realtime);
  if (s->trace_f) fclose(s->trace_f);
  printf("rendered %llu blocks (%.2f s): %llu silent, %llu scrubbed, spine max %.1f us, %llu overruns\n",
         (unsigned long long)p, (double)p * SC_BLOCK / SC_RATE, (unsigned long long)atomic_load(&s->shm->silent_blocks),
         (unsigned long long)atomic_load(&s->shm->scrubbed), (double)atomic_load(&s->shm->spine_max_ns) / 1000.0,
         (unsigned long long)atomic_load(&s->shm->overruns));
  for (int k = 0; k < SC_N_STAGES; k++) {
    const sc_fsm *m = &s->chain->conductor.fsm[k];
    printf("  %-6s ok %-6llu late %-4llu dead %-4llu garbage %-4llu benched %-3llu kills %-2llu processes %u\n",
           sc_stage_name(k), (unsigned long long)m->n_ok, (unsigned long long)m->n_late,
           (unsigned long long)m->n_dead, (unsigned long long)m->n_garbage, (unsigned long long)m->n_benches,
           (unsigned long long)atomic_load(&s->shm->cell[k].kills), atomic_load(&s->shm->cell[k].starts));
  }
  free(out);
  sc_wav_free(&w);
  return rc;
}

static void usage(void) {
  fprintf(stderr,
          "usage: stompcell-spine --render IN.wav OUT.wav [--preset F] [--assets DIR] [--cell PATH]\n"
          "                       [--fault stage:kill|crash|hang|late|garbage@t[-t2]]... [--fast]\n"
          "                       [--report F] [--trace F] [--fallback same|dry|mute]\n"
          "       stompcell-spine --live [--preset F] [--assets DIR] [--device NAME]\n");
}

int main(int argc, char **argv) {
  const char *assets = "/data/stompcell/assets", *cell = "/data/stompcell/bin/stompcell-cell";
  const char *loop_path = NULL;
  const char *preset_path = NULL, *in_path = NULL, *out_path = NULL, *report = NULL, *trace = NULL, *device = NULL;
  int live = 0, realtime = 1, cpu = 1;
  int keep_awake = 1;
  int miss_limit = 5; /* consecutive late blocks before a cell is benched */
  int fb_mode = SC_FB_SAME;
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i];
    if (!strcmp(a, "--render") && i + 2 < argc) {
      in_path = argv[++i];
      out_path = argv[++i];
    } else if (!strcmp(a, "--live")) live = 1;
    else if (!strcmp(a, "--loop") && i + 1 < argc) loop_path = argv[++i];
    else if (!strcmp(a, "--fast")) realtime = 0;
    else if (!strcmp(a, "--preset") && i + 1 < argc) preset_path = argv[++i];
    else if (!strcmp(a, "--assets") && i + 1 < argc) assets = argv[++i];
    else if (!strcmp(a, "--cell") && i + 1 < argc) cell = argv[++i];
    else if (!strcmp(a, "--report") && i + 1 < argc) report = argv[++i];
    else if (!strcmp(a, "--trace") && i + 1 < argc) trace = argv[++i];
    else if (!strcmp(a, "--device") && i + 1 < argc) device = argv[++i];
    else if (!strcmp(a, "--cpu") && i + 1 < argc) cpu = atoi(argv[++i]);
    else if (!strcmp(a, "--no-keep-awake")) keep_awake = 0;
    else if (!strcmp(a, "--miss-limit") && i + 1 < argc) miss_limit = atoi(argv[++i]);
    else if (!strcmp(a, "--fallback") && i + 1 < argc) {
      fb_mode = sc_fb_mode_parse(argv[++i]);
      if (fb_mode < 0) {
        fprintf(stderr, "spine: --fallback is same, dry or mute\n");
        return 2;
      }
    }
    else if (!strcmp(a, "--fault") && i + 1 < argc) {
      if (parse_action(argv[++i]) != 0) {
        fprintf(stderr, "spine: bad fault '%s'\n", argv[i]);
        return 2;
      }
    } else {
      usage();
      return 2;
    }
  }
  if (!live && !in_path && !loop_path) {
    usage();
    return 2;
  }

  static sc_spine s;
  memset(&s, 0, sizeof(s));
  sc_preset preset;
  sc_preset_defaults(&preset);
  char err[256];
  if (preset_path && sc_preset_load(&preset, preset_path, err, sizeof(err)) != 0) {
    fprintf(stderr, "spine: %s\n", err);
    return 2;
  }
  s.shm = sc_shm_create();
  if (!s.shm) {
    perror("spine: shared memory");
    return 1;
  }
  sc_shm_write_preset(s.shm, &preset);
  atomic_store(&s.shm->spine_pid, getpid());
  s.chain = sc_chain_create(&preset, assets, 0, err, sizeof(err));
  if (!s.chain) {
    fprintf(stderr, "spine: %s\n", err);
    return 1;
  }
  if (miss_limit > 0) s.chain->conductor.cfg.max_consecutive_misses = (uint32_t)miss_limit;
  s.chain->conductor.fb_mode = (sc_fb_mode)fb_mode;
  /* Per-stage budgets in microseconds, e.g. SC_BUDGET_US=120,520,260,120,240 */
  const char *bud = getenv("SC_BUDGET_US");
  if (bud) {
    char *end = (char *)bud;
    for (int k = 0; k < SC_N_STAGES && *end; k++) {
      long us = strtol(end, &end, 10);
      if (us > 0) s.chain->conductor.budget_ns[k] = (uint64_t)us * 1000ull;
      if (*end == ',') end++;
    }
  }
  /* Cells live in other processes: every stage starts DOWN and joins with a
   * crossfade when its process says hello. */
  for (int k = 0; k < SC_N_STAGES; k++) {
    s.chain->conductor.fsm[k].health = SC_H_DOWN;
    s.chain->conductor.fsm[k].g_prev = 0.0f;
    s.prev_health[k] = SC_H_DOWN;
  }
  mlockall(MCL_CURRENT | MCL_FUTURE);
  if (sc_rt_init(&s.rt, s.shm, &s.chain->conductor) != 0) {
    perror("spine: channel");
    return 1;
  }
  if (cpu >= 0 && cpu >= _syspage_ptr->num_cpu) cpu = -1; /* single core: nothing to pin */
  sc_admin_cfg ac = {.shm = s.shm, .cell_path = cell, .assets_dir = assets, .restart_delay_ns = 20000000ull, .cpu = cpu};
  for (int k = 0; k < SC_N_STAGES; k++) ac.budget_ns[k] = s.chain->conductor.budget_ns[k];
  if (sc_admin_start(&ac) != 0) {
    perror("spine: admin thread");
    return 1;
  }
  /* Precise timers for this process: block starts and cell deadlines must not
   * be rounded to the system clock tick (needs HIGH_RESOLUTION_TIMER). */
  const uint64_t tolerance_ns = 0;
  if (procmgr_timer_tolerance(0, &tolerance_ns, NULL) == -1) perror("spine: timer tolerance");
  if (keep_awake && cpu >= 0) {
    pthread_t ka;
    g_keep_awake_cpu = cpu;
    pthread_create(&ka, NULL, keep_awake_main, NULL);
  }
  set_fifo(SC_PRIO_SPINE);
  if (cpu >= 0) ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)(1u << cpu));
  sc_denormals_off();
  if (sc_rt_wait_all_ready(&s.rt, 10000000000ull) != 0)
    fprintf(stderr, "spine: not every cell came up; starting with fallbacks\n");

  int rc;
  if (live)
    rc = sc_spine_live(&s, device);
  else if (loop_path)
    rc = run_loop(&s, loop_path);
  else
    rc = run_render(&s, in_path, out_path, realtime, report, trace);

  sc_admin_stop();
  sc_rt_shutdown(&s.rt);
  sc_chain_destroy(s.chain);
  shm_unlink(SC_SHM_NAME);
  return rc;
}
