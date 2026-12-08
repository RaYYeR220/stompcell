/* sc-render: run a WAV file through the Stompcell chain, optionally
 * injecting cell faults, and write the result plus a JSON report.
 *
 *   sc-render --in di.wav --out out.wav [--preset P] [--assets DIR]
 *             [--fault stage:kind@start[-end]]... [--report report.json]
 */
#include <stdio.h>
#include <string.h>

#include "stompcell/render.h"

static void usage(void) {
  fprintf(stderr,
          "usage: sc-render --in IN.wav --out OUT.wav [--preset FILE] [--assets DIR]\n"
          "                 [--fault stage:kind@start[-end]]... [--report FILE] [--trace FILE.csv]\n"
          "                 [--fallback same|dry|mute]\n"
          "  stage: gate amp cab delay reverb   kind: late dead garbage hang   times in seconds\n");
}

int main(int argc, char **argv) {
  sc_render_opts o = {0};
  o.assets_dir = "assets";
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i];
    const char *v = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(a, "--in") && v) o.in_path = argv[++i];
    else if (!strcmp(a, "--out") && v) o.out_path = argv[++i];
    else if (!strcmp(a, "--preset") && v) o.preset_path = argv[++i];
    else if (!strcmp(a, "--assets") && v) o.assets_dir = argv[++i];
    else if (!strcmp(a, "--report") && v) o.report_path = argv[++i];
    else if (!strcmp(a, "--trace") && v) o.trace_path = argv[++i];
    else if (!strcmp(a, "--fault") && v && o.nfaults < SC_MAX_FAULTS) o.faults[o.nfaults++] = argv[++i];
    else if (!strcmp(a, "--fallback") && v && sc_fb_mode_parse(v) >= 0) o.fb_mode = (sc_fb_mode)sc_fb_mode_parse(argv[++i]);
    else {
      usage();
      return 2;
    }
  }
  if (!o.in_path || !o.out_path) {
    usage();
    return 2;
  }
  static sc_render_stats st;
  char err[512] = "";
  int rc = sc_render_file(&o, &st, err, sizeof(err));
  if (rc) {
    fprintf(stderr, "sc-render: %s\n", err);
    return rc;
  }
  printf("%llu blocks, %llu silent, peak %.3f, %llu samples scrubbed\n",
         (unsigned long long)st.periods, (unsigned long long)st.silent_blocks, (double)st.peak,
         (unsigned long long)st.scrubbed);
  for (int i = 0; i < st.nevents; i++)
    printf("  t=%7.3f s  %-6s %s -> %s\n", (double)st.events[i].period * SC_BLOCK / SC_RATE,
           sc_stage_name(st.events[i].stage), sc_health_name(st.events[i].from),
           sc_health_name(st.events[i].to));
  return 0;
}
