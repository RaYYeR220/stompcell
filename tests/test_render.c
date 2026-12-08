#include "sc_test.h"
#include "stompcell/render.h"
#include "stompcell/wav.h"

#include <sys/stat.h>

#define TMP "/tmp/sc-test-render"

static void tone(float *x, size_t n, double hz) {
  for (size_t i = 0; i < n; i++) x[i] = 0.2f * (float)sin(2.0 * M_PI * hz * (double)i / 48000.0);
}

SC_TEST(render_rejects_44k_and_downmixes_stereo) {
  mkdir(TMP, 0755);
  enum { N = 48000 };
  static float x[N];
  tone(x, N, 196.0);
  SC_ASSERT(sc_wav_write24(TMP "/t44.wav", x, N, 44100, 1) == 0);
  sc_render_opts o = {0};
  o.assets_dir = SC_ASSETS;
  o.in_path = TMP "/t44.wav";
  o.out_path = TMP "/o44.wav";
  static sc_render_stats st;
  char err[256] = "";
  SC_ASSERT(sc_render_file(&o, &st, err, sizeof(err)) == 2);
  SC_ASSERT(strstr(err, "48000") != NULL);

  SC_ASSERT(sc_wav_write24(TMP "/mono.wav", x, N, 48000, 1) == 0);
  SC_ASSERT(sc_wav_write24(TMP "/stereo.wav", x, N, 48000, 2) == 0);
  o.in_path = TMP "/mono.wav";
  o.out_path = TMP "/o_mono.wav";
  SC_ASSERT(sc_render_file(&o, &st, err, sizeof(err)) == 0);
  o.in_path = TMP "/stereo.wav";
  o.out_path = TMP "/o_stereo.wav";
  SC_ASSERT(sc_render_file(&o, &st, err, sizeof(err)) == 0);
  sc_wav a, b;
  SC_ASSERT(sc_wav_read(TMP "/o_mono.wav", &a, err, sizeof(err)) == 0);
  SC_ASSERT(sc_wav_read(TMP "/o_stereo.wav", &b, err, sizeof(err)) == 0);
  SC_ASSERT(a.frames == b.frames && a.frames == N);
  float maxd = 0.0f;
  for (size_t i = 0; i < a.frames; i++) maxd = fmaxf(maxd, fabsf(a.samples[i] - b.samples[i]));
  SC_ASSERT(maxd < 1e-6f);
  sc_wav_free(&a);
  sc_wav_free(&b);
}

SC_TEST(render_kill_amp_never_silent) {
  sc_render_opts o = {0};
  o.assets_dir = SC_ASSETS;
  o.preset_path = SC_ASSETS "/presets/crunch.preset";
  o.in_path = SC_ASSETS "/di/riff-clean.wav";
  o.out_path = TMP "/kill.wav";
  o.faults[o.nfaults++] = "amp:dead@1.0-2.0";
  o.faults[o.nfaults++] = "cab:hang@4.0";
  o.faults[o.nfaults++] = "reverb:garbage@6.0-6.5";
  static sc_render_stats st;
  char err[256] = "";
  SC_ASSERT(sc_render_file(&o, &st, err, sizeof(err)) == 0);
  SC_ASSERT(st.silent_blocks == 0);
  SC_ASSERT(st.peak <= 1.0f);
  int amp_down = 0, amp_live_after = 0;
  for (int i = 0; i < st.nevents; i++) {
    if (st.events[i].stage != SC_ST_AMP) continue;
    if (st.events[i].to == SC_H_DOWN) amp_down = 1;
    if (amp_down && st.events[i].to == SC_H_LIVE) amp_live_after = 1;
  }
  SC_ASSERT(amp_down && amp_live_after);
  SC_ASSERT(st.kills[SC_ST_CAB] == 1);
  SC_ASSERT(st.fsm[SC_ST_CAB].health == SC_H_LIVE);
  SC_ASSERT(st.fsm[SC_ST_REVERB].n_garbage >= 3);
}

SC_TEST(preset_unknown_key_fails) {
  sc_preset p;
  sc_preset_defaults(&p);
  char err[128] = "";
  SC_ASSERT(sc_preset_parse(&p, "capture = jcm\nampp.gain = 1\n", err, sizeof(err)) == -1);
  SC_ASSERT(strstr(err, "line 2") != NULL);
  SC_ASSERT(sc_preset_parse(&p, "delay.mix = 7\n", err, sizeof(err)) == -1);
  SC_ASSERT(sc_preset_parse(&p, "capture = ../../etc\n", err, sizeof(err)) == -1);
  SC_ASSERT(sc_preset_parse(&p, "capture = jcm  # comment\ndelay.mix=0.5\n", err, sizeof(err)) == 0);
  SC_ASSERT(!strcmp(p.capture, "jcm"));
  SC_ASSERT_NEAR(p.delay_mix, 0.5, 1e-6);
}

SC_TEST(preset_roundtrip) {
  sc_preset a, b;
  sc_preset_defaults(&a);
  sc_preset_set(&a, "capture", "5153");
  sc_preset_set(&a, "reverb.mix", "0.33");
  char buf[2048], err[128];
  SC_ASSERT(sc_preset_format(&a, buf, sizeof(buf)) > 0);
  sc_preset_defaults(&b);
  SC_ASSERT(sc_preset_parse(&b, buf, err, sizeof(err)) == 0);
  SC_ASSERT(!strcmp(b.capture, "5153"));
  SC_ASSERT_NEAR(b.reverb_mix, 0.33, 1e-6);
}

SC_TEST_MAIN()
