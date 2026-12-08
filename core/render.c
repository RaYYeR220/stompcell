#include "stompcell/render.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stompcell/wav.h"

/* ---- in-process cells with injected faults ------------------------------- */

void sc_inproc_init(sc_inproc *ip, sc_chain *chain) {
  memset(ip, 0, sizeof(*ip));
  ip->chain = chain;
}

static uint64_t sec_to_period(double s) { return (uint64_t)(s * SC_RATE / SC_BLOCK + 0.5); }

int sc_inproc_add_fault(sc_inproc *ip, const char *spec) {
  if (ip->nfaults >= SC_MAX_FAULTS) return -1;
  char stage[32], kind[32];
  double a = 0, b = -1;
  int n = sscanf(spec, "%31[a-z]:%31[a-z]@%lf-%lf", stage, kind, &a, &b);
  if (n < 3) return -1;
  sc_fault f = {0};
  f.stage = sc_stage_kind_from_name(stage);
  if (f.stage < 0) return -1;
  if (!strcmp(kind, "late")) f.kind = SC_FAULT_LATE;
  else if (!strcmp(kind, "dead")) f.kind = SC_FAULT_DEAD;
  else if (!strcmp(kind, "garbage")) f.kind = SC_FAULT_GARBAGE;
  else if (!strcmp(kind, "hang")) f.kind = SC_FAULT_HANG;
  else return -1;
  if (a < 0 || (n == 4 && b < a)) return -1;
  f.from = sec_to_period(a);
  f.to = (n == 4) ? sec_to_period(b) : UINT64_MAX;
  if (f.kind != SC_FAULT_HANG && n != 4) f.to = f.from; /* one block */
  ip->faults[ip->nfaults++] = f;
  return 0;
}

static const sc_fault *active(sc_inproc *ip, int stage, uint64_t p) {
  for (int i = 0; i < ip->nfaults; i++) {
    sc_fault *f = &ip->faults[i];
    if (f->stage == stage && !f->consumed && p >= f->from && p <= f->to) return f;
  }
  return NULL;
}

static void restart_cell(sc_inproc *ip, int stage) {
  sc_stage_reset(ip->chain->cell[stage]); /* a new process starts from a clean, prewarmed state */
  ip->down[stage] = 0;
  sc_conductor_cell_connected(&ip->chain->conductor, stage);
}

void sc_inproc_begin_period(sc_inproc *ip, uint64_t p) {
  ip->period = p;
  for (int s = 0; s < SC_N_STAGES; s++) {
    if (ip->down[s] && ip->restart_at[s] && p >= ip->restart_at[s]) {
      ip->restart_at[s] = 0;
      restart_cell(ip, s);
    }
    /* a scheduled "dead" window: the process is gone, then comes back */
    for (int i = 0; i < ip->nfaults; i++) {
      sc_fault *f = &ip->faults[i];
      if (f->stage != s || f->kind != SC_FAULT_DEAD || f->consumed) continue;
      if (p == f->from) ip->down[s] = 1;
      if (p == f->to + 1) {
        f->consumed = 1;
        restart_cell(ip, s);
      }
    }
  }
}

static void ip_start(void *ctx, int stage, const float *in, int n, uint64_t period) {
  sc_inproc *ip = ctx;
  (void)period;
  memcpy(ip->in[stage], in, (size_t)n * sizeof(float));
}

static sc_result ip_wait(void *ctx, int stage, float *out, int n, uint64_t deadline_ns) {
  (void)deadline_ns;
  sc_inproc *ip = ctx;
  if (ip->down[stage]) return SC_RES_DEAD;
  const sc_fault *f = active(ip, stage, ip->period);
  if (f && f->kind == SC_FAULT_HANG) return SC_RES_LATE; /* spinning, never answers */
  sc_stage_process(ip->chain->cell[stage], ip->in[stage], out, n);
  if (f && f->kind == SC_FAULT_LATE) return SC_RES_LATE; /* computed, but too late */
  if (f && f->kind == SC_FAULT_GARBAGE) {
    out[n / 3] = NAN;
    out[n / 2] = 1e30f;
  }
  return SC_RES_OK;
}

static void ip_kill(void *ctx, int stage) {
  sc_inproc *ip = ctx;
  ip->down[stage] = 1;
  ip->restart_at[stage] = ip->period + SC_RESTART_PERIODS;
  ip->kills[stage]++;
  for (int i = 0; i < ip->nfaults; i++) /* killing a hung process ends the hang */
    if (ip->faults[i].stage == stage && ip->faults[i].kind == SC_FAULT_HANG &&
        ip->period >= ip->faults[i].from)
      ip->faults[i].consumed = 1;
}

const sc_cell_ops sc_inproc_ops = {ip_start, ip_wait, ip_kill};

/* ---- file render --------------------------------------------------------- */

static void write_report(const char *path, const sc_render_stats *st, const sc_chain *c) {
  FILE *f = fopen(path, "w");
  if (!f) return;
  fprintf(f, "{\n  \"periods\": %llu,\n  \"seconds\": %.3f,\n  \"silent_blocks\": %llu,\n",
          (unsigned long long)st->periods, (double)st->periods * SC_BLOCK / SC_RATE,
          (unsigned long long)st->silent_blocks);
  fprintf(f, "  \"scrubbed\": %llu,\n  \"peak\": %.4f,\n  \"stages\": {\n", (unsigned long long)st->scrubbed,
          (double)st->peak);
  for (int s = 0; s < SC_N_STAGES; s++) {
    const sc_fsm *m = &st->fsm[s];
    fprintf(f,
            "    \"%s\": {\"ok\": %llu, \"late\": %llu, \"dead\": %llu, \"garbage\": %llu, "
            "\"skipped\": %llu, \"benched\": %llu, \"recovered\": %llu, \"kills\": %llu}%s\n",
            sc_stage_name(s), (unsigned long long)m->n_ok, (unsigned long long)m->n_late,
            (unsigned long long)m->n_dead, (unsigned long long)m->n_garbage,
            (unsigned long long)m->n_skipped, (unsigned long long)m->n_benches,
            (unsigned long long)m->n_recoveries, (unsigned long long)st->kills[s],
            s + 1 < SC_N_STAGES ? "," : "");
  }
  fprintf(f, "  },\n  \"events\": [\n");
  for (int i = 0; i < st->nevents; i++) {
    const sc_render_event *e = &st->events[i];
    fprintf(f, "    {\"t\": %.4f, \"period\": %llu, \"stage\": \"%s\", \"from\": \"%s\", \"to\": \"%s\"}%s\n",
            (double)e->period * SC_BLOCK / SC_RATE, (unsigned long long)e->period,
            sc_stage_name(e->stage), sc_health_name(e->from), sc_health_name(e->to),
            i + 1 < st->nevents ? "," : "");
  }
  fprintf(f, "  ],\n  \"fallback\": \"%s\",\n  \"preset\": \"%s\"\n}\n", sc_fb_mode_name(c->conductor.fb_mode),
          c->preset.name);
  fclose(f);
}

int sc_render_file(const sc_render_opts *o, sc_render_stats *st, char *err, size_t errlen) {
  memset(st, 0, sizeof(*st));
  sc_preset p;
  sc_preset_defaults(&p);
  if (o->preset_path && sc_preset_load(&p, o->preset_path, err, errlen) != 0) return 2;

  sc_wav w;
  if (sc_wav_read(o->in_path, &w, err, errlen) != 0) return 2;

  sc_chain *c = sc_chain_create(&p, o->assets_dir, 1, err, errlen);
  if (!c) {
    sc_wav_free(&w);
    return 1;
  }
  c->conductor.fb_mode = o->fb_mode;
  static sc_inproc ip;
  sc_inproc_init(&ip, c);
  for (int i = 0; i < o->nfaults; i++) {
    if (sc_inproc_add_fault(&ip, o->faults[i]) != 0) {
      snprintf(err, errlen, "bad fault spec '%s' (stage:late|dead|garbage|hang@start[-end])", o->faults[i]);
      sc_chain_destroy(c);
      sc_wav_free(&w);
      return 2;
    }
  }

  sc_denormals_off();
  const size_t frames = w.frames;
  float *out = calloc(frames ? frames : 1, sizeof(float));
  float blk_in[SC_BLOCK], blk_mid[SC_BLOCK];
  sc_health prev[SC_N_STAGES];
  for (int s = 0; s < SC_N_STAGES; s++) prev[s] = SC_H_LIVE;

  FILE *trace = o->trace_path ? fopen(o->trace_path, "w") : NULL;
  if (trace)
    fprintf(trace, "block,t,rms_in,rms_out,peak_out,res_gate,res_amp,res_cab,res_delay,res_reverb,"
                   "h_gate,h_amp,h_cab,h_delay,h_reverb,g_gate,g_amp,g_cab,g_delay,g_reverb\n");

  uint64_t period = 0;
  for (size_t pos = 0; pos < frames; pos += SC_BLOCK, period++) {
    int n = (int)((frames - pos) < SC_BLOCK ? (frames - pos) : SC_BLOCK);
    memset(blk_in, 0, sizeof(blk_in));
    memcpy(blk_in, w.samples + pos, (size_t)n * sizeof(float));
    sc_inproc_begin_period(&ip, period);
    sc_period_report rep;
    sc_conductor_run(&c->conductor, blk_in, blk_mid, SC_BLOCK, period, period * SC_PERIOD_NS,
                     &sc_inproc_ops, &ip, &rep);
    float blk_out[SC_BLOCK];
    st->scrubbed += (uint64_t)sc_chain_post(c, blk_mid, blk_out, SC_BLOCK);
    memcpy(out + pos, blk_out, (size_t)n * sizeof(float));

    double ein = 0.0;
    int all_zero = 1;
    for (int i = 0; i < n; i++) {
      ein += (double)blk_in[i] * blk_in[i];
      if (blk_out[i] != 0.0f) all_zero = 0;
      if (fabsf(blk_out[i]) > st->peak) st->peak = fabsf(blk_out[i]);
    }
    if (all_zero && ein / n > 1e-8) st->silent_blocks++;
    if (trace) {
      double eout = 0.0;
      float pk = 0.0f;
      for (int i = 0; i < n; i++) {
        eout += (double)blk_out[i] * blk_out[i];
        pk = fmaxf(pk, fabsf(blk_out[i]));
      }
      fprintf(trace, "%llu,%.5f,%.5f,%.5f,%.4f", (unsigned long long)period,
              (double)period * SC_BLOCK / SC_RATE, sqrt(ein / n), sqrt(eout / n), (double)pk);
      for (int s = 0; s < SC_N_STAGES; s++) fprintf(trace, ",%s", sc_result_name(rep.res[s]));
      for (int s = 0; s < SC_N_STAGES; s++) fprintf(trace, ",%s", sc_health_name(rep.health[s]));
      for (int s = 0; s < SC_N_STAGES; s++) fprintf(trace, ",%.3f", (double)rep.g1[s]);
      fputc('\n', trace);
    }
    for (int s = 0; s < SC_N_STAGES; s++) {
      if (rep.health[s] != prev[s] && st->nevents < SC_MAX_EVENTS) {
        sc_render_event *e = &st->events[st->nevents++];
        e->period = period;
        e->stage = s;
        e->from = prev[s];
        e->to = rep.health[s];
      }
      prev[s] = rep.health[s];
    }
  }
  st->periods = period;
  for (int s = 0; s < SC_N_STAGES; s++) {
    st->fsm[s] = c->conductor.fsm[s];
    st->kills[s] = ip.kills[s];
  }

  if (trace) fclose(trace);
  int rc = 0;
  if (o->out_path && sc_wav_write24(o->out_path, out, frames, SC_RATE, 2) != 0) {
    snprintf(err, errlen, "%s: cannot write", o->out_path);
    rc = 1;
  }
  if (o->report_path) write_report(o->report_path, st, c);
  free(out);
  sc_chain_destroy(c);
  sc_wav_free(&w);
  return rc;
}
