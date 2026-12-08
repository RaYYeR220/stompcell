#include "sc_test.h"
#include "sim_cells.h"
#include "stompcell/conductor.h"

#define NST 5
static sc_conductor C;
static sim_cells S;

static void setup(void) {
  sc_conductor_init(&C);
  static const char *names[NST] = {"gate", "amp", "cab", "delay", "reverb"};
  for (int i = 0; i < NST; i++) sc_conductor_add(&C, names[i], sim_fallback, NULL, 200000);
  sim_init(&S);
}

static void input_block(uint64_t p, float *x) {
  for (int i = 0; i < SC_BLOCK; i++) {
    double t = (double)(p * SC_BLOCK + (uint64_t)i) / SC_RATE;
    x[i] = 0.5f * (float)sin(2.0 * M_PI * 220.0 * t);
  }
}

/* Expected output when each stage uses the cell (1) or the fallback (0). */
static void expected_block(uint64_t p, const int use_cell[NST], float *y) {
  float x[SC_BLOCK];
  input_block(p, x);
  for (int s = 0; s < NST; s++)
    for (int i = 0; i < SC_BLOCK; i++) x[i] = use_cell[s] ? sim_cell_sample(x[i], p, i) : 0.9f * x[i];
  memcpy(y, x, sizeof(x));
}

static sc_period_report run(uint64_t p, float *y) {
  float x[SC_BLOCK];
  input_block(p, x);
  sc_period_report rep;
  sc_conductor_run(&C, x, y, SC_BLOCK, p, p * SC_PERIOD_NS, &sim_ops, &S, &rep);
  return rep;
}

static float max_abs_diff(const float *a, const float *b) {
  float m = 0.0f;
  for (int i = 0; i < SC_BLOCK; i++) {
    float d = fabsf(a[i] - b[i]);
    if (d > m) m = d;
  }
  return m;
}

static const int ALL_CELLS[NST] = {1, 1, 1, 1, 1};

SC_TEST(all_ok_uses_cells) {
  setup();
  float y[SC_BLOCK], e[SC_BLOCK];
  for (uint64_t p = 0; p < 100; p++) {
    sc_period_report rep = run(p, y);
    for (int s = 0; s < NST; s++) SC_ASSERT(rep.res[s] == SC_RES_OK);
    expected_block(p, ALL_CELLS, e);
    SC_ASSERT(max_abs_diff(y, e) < 1e-6f);
  }
}

SC_TEST(single_late_uses_fallback_then_rejoins) {
  setup();
  sim_schedule(&S, 1, 10, 10, SC_RES_LATE);
  float y[SC_BLOCK], e_fb[SC_BLOCK], e_cell[SC_BLOCK];
  const int AMP_FB[NST] = {1, 0, 1, 1, 1};
  for (uint64_t p = 0; p <= 12; p++) {
    sc_period_report rep = run(p, y);
    expected_block(p, AMP_FB, e_fb);
    expected_block(p, ALL_CELLS, e_cell);
    if (p == 10) {
      SC_ASSERT(rep.res[1] == SC_RES_LATE);
      SC_ASSERT(rep.health[1] == SC_H_LIVE);
      SC_ASSERT(max_abs_diff(y, e_fb) < 1e-6f);
    } else if (p == 11) {
      SC_ASSERT_NEAR(y[0], e_fb[0], 1e-6);
      SC_ASSERT_NEAR(y[SC_BLOCK - 1], e_cell[SC_BLOCK - 1], 1e-6);
    } else if (p == 12) {
      SC_ASSERT(max_abs_diff(y, e_cell) < 1e-6f);
    }
  }
}

SC_TEST(three_misses_bench_then_recover) {
  setup();
  sim_schedule(&S, 2, 10, 12, SC_RES_LATE);
  float y[SC_BLOCK];
  uint64_t starts_before_bench = 0;
  for (uint64_t p = 0; p <= 400; p++) {
    if (p == 13) starts_before_bench = S.starts[2];
    sc_period_report rep = run(p, y);
    if (p == 12) SC_ASSERT(rep.health[2] == SC_H_BENCHED);
    if (p == 387) SC_ASSERT(S.starts[2] == starts_before_bench);
    if (p == 394) SC_ASSERT(rep.health[2] == SC_H_RECOVERING);
    if (p == 395) SC_ASSERT(rep.health[2] == SC_H_LIVE);
  }
  SC_ASSERT(C.fsm[2].n_recoveries == 1);
}

SC_TEST(dead_then_reconnect_recovers) {
  setup();
  sim_schedule(&S, 3, 5, 49, SC_RES_DEAD);
  float x[SC_BLOCK], y[SC_BLOCK];
  for (uint64_t p = 0; p <= 70; p++) {
    if (p == 50) sc_conductor_cell_connected(&C, 3);
    sc_period_report rep = run(p, y);
    input_block(p, x);
    double rms = 0;
    for (int i = 0; i < SC_BLOCK; i++) rms += (double)y[i] * y[i];
    SC_ASSERT(rms > 0.0);
    if (p >= 5 && p < 50) SC_ASSERT(rep.health[3] == SC_H_DOWN);
    if (p >= 50 && p < 57) SC_ASSERT(rep.health[3] == SC_H_RECOVERING);
    if (p == 57) SC_ASSERT(rep.health[3] == SC_H_LIVE);
  }
}

SC_TEST(garbage_never_reaches_output) {
  setup();
  sim_schedule(&S, 1, 20, 30, SC_RES_GARBAGE);
  float y[SC_BLOCK];
  for (uint64_t p = 0; p <= 40; p++) {
    sc_period_report rep = run(p, y);
    if (p == 20) SC_ASSERT(rep.res[1] == SC_RES_GARBAGE);
    for (int i = 0; i < SC_BLOCK; i++) {
      SC_ASSERT(isfinite(y[i]));
      SC_ASSERT(fabsf(y[i]) <= 1.0f);
    }
  }
  SC_ASSERT(C.fsm[1].n_garbage >= 3);
}

SC_TEST(hang_triggers_kill) {
  setup();
  sim_schedule(&S, 4, 10, 1000000, SC_RES_LATE);
  float y[SC_BLOCK];
  for (uint64_t p = 0; p <= 1000; p++) run(p, y);
  SC_ASSERT(S.kills[4] == 1);
  SC_ASSERT(S.last_kill_period[4] == 388);
  SC_ASSERT(C.fsm[4].health == SC_H_DOWN);
}

SC_TEST(all_cells_dead_from_start_plays_fallback_chain) {
  setup();
  for (int s = 0; s < NST; s++) sim_schedule(&S, s, 0, 1000000, SC_RES_DEAD);
  const int ALL_FB[NST] = {0, 0, 0, 0, 0};
  float y[SC_BLOCK], e[SC_BLOCK];
  for (uint64_t p = 0; p < 50; p++) {
    run(p, y);
    expected_block(p, ALL_FB, e);
    SC_ASSERT(max_abs_diff(y, e) < 1e-6f);
    double rms = 0;
    for (int i = 0; i < SC_BLOCK; i++) rms += (double)y[i] * y[i];
    SC_ASSERT(rms > 0.0);
  }
}

SC_TEST(random_faults_property) {
  setup();
  unsigned rng = 7;
#define RND() (rng = rng * 1103515245u + 12345u, (rng >> 16) & 0x7fff)
  const uint64_t P = 20000;
  /* Random fault runs per stage; dead runs are followed by a reconnect. */
  uint64_t reconnect_at[NST][SIM_MAX_RUNS];
  int nrec[NST] = {0};
  for (int s = 0; s < NST; s++) {
    uint64_t p = 50 + RND() % 500;
    while (p < P && S.nruns[s] < SIM_MAX_RUNS) {
      uint64_t len = 1 + RND() % 200;
      sc_result r = (sc_result)(1 + RND() % 3); /* LATE, DEAD or GARBAGE */
      sim_schedule(&S, s, p, p + len - 1, r);
      if (r == SC_RES_DEAD && nrec[s] < SIM_MAX_RUNS) reconnect_at[s][nrec[s]++] = p + len;
      p += len + 100 + RND() % 1500;
    }
  }
  float x[SC_BLOCK], y[SC_BLOCK], prev = 0.0f, max_jump = 0.0f;
  int ok = 1;
  for (uint64_t p = 0; p < P && ok; p++) {
    for (int s = 0; s < NST; s++) {
      for (int k = 0; k < nrec[s]; k++)
        if (reconnect_at[s][k] == p) { sim_revive(&S, s); sc_conductor_cell_connected(&C, s); }
      if (S.killed[s] && C.fsm[s].health == SC_H_DOWN) { sim_revive(&S, s); sc_conductor_cell_connected(&C, s); }
    }
    run(p, y);
    input_block(p, x);
    double rin = 0, rout = 0;
    for (int i = 0; i < SC_BLOCK; i++) {
      if (!isfinite(y[i]) || fabsf(y[i]) > 1.0f) ok = 0;
      float d = fabsf(y[i] - prev);
      if (p > 0 && d > max_jump) max_jump = d;
      prev = y[i];
      rin += (double)x[i] * x[i];
      rout += (double)y[i] * y[i];
    }
    if (rin / SC_BLOCK > 1e-8 && rout == 0.0) ok = 0;
  }
  SC_ASSERT(ok);
  SC_ASSERT(max_jump < 0.25f);
  uint64_t faults = 0;
  for (int s = 0; s < NST; s++) faults += C.fsm[s].n_late + C.fsm[s].n_dead + C.fsm[s].n_garbage;
  SC_ASSERT(faults > 100);
}

/* ---- comparison modes ----------------------------------------------------
 * For measuring what the warm copy is worth, the conductor can instead pass a
 * failed stage's input straight through (dry) or play nothing for it (mute).
 * Per stage: 'c' cell, 'f' warm copy, 'd' dry, 'm' mute. */
static void expected_modes(uint64_t p, const char mode[NST], float *y) {
  float x[SC_BLOCK];
  input_block(p, x);
  for (int s = 0; s < NST; s++)
    for (int i = 0; i < SC_BLOCK; i++) {
      if (mode[s] == 'c') x[i] = sim_cell_sample(x[i], p, i);
      else if (mode[s] == 'f') x[i] = 0.9f * x[i];
      else if (mode[s] == 'm') x[i] = 0.0f;
    }
  memcpy(y, x, sizeof(x));
}

SC_TEST(warm_copy_is_the_default_mode) {
  setup();
  SC_ASSERT(C.fb_mode == SC_FB_SAME);
}

SC_TEST(dry_mode_bypasses_a_failed_stage_and_crossfades_back) {
  setup();
  C.fb_mode = SC_FB_DRY;
  sim_schedule(&S, 1, 10, 10, SC_RES_LATE);
  float y[SC_BLOCK], e[SC_BLOCK], e_cell[SC_BLOCK];
  for (uint64_t p = 0; p <= 12; p++) {
    run(p, y);
    expected_modes(p, "cdccc", e);
    expected_modes(p, "ccccc", e_cell);
    if (p == 10) SC_ASSERT(max_abs_diff(y, e) < 1e-6f);
    if (p == 11) {
      SC_ASSERT_NEAR(y[0], e[0], 1e-6);
      SC_ASSERT_NEAR(y[SC_BLOCK - 1], e_cell[SC_BLOCK - 1], 1e-6);
    }
    if (p == 12) SC_ASSERT(max_abs_diff(y, e_cell) < 1e-6f);
  }
}

SC_TEST(mute_mode_plays_nothing_for_a_failed_stage) {
  setup();
  C.fb_mode = SC_FB_MUTE;
  sim_schedule(&S, 1, 10, 10, SC_RES_DEAD);
  float y[SC_BLOCK], e[SC_BLOCK];
  for (uint64_t p = 0; p <= 10; p++) {
    run(p, y);
    if (p == 10) {
      expected_modes(p, "cmccc", e);
      SC_ASSERT(max_abs_diff(y, e) < 1e-6f);
    }
  }
}

SC_TEST(fallback_mode_names_round_trip) {
  for (int m = SC_FB_SAME; m <= SC_FB_MUTE; m++) SC_ASSERT(sc_fb_mode_parse(sc_fb_mode_name((sc_fb_mode)m)) == m);
  SC_ASSERT(sc_fb_mode_parse("bogus") == -1);
}

SC_TEST_MAIN()
