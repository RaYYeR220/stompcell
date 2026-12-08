# Stompcell website and board

`node web/build.mjs` builds the site into `web/dist` (no dependencies): the landing page at `/` and the board at `/board/`. Every number on both pages is computed at build time from the recorded QNX runs in `results/` and the engine's own constants in the C sources.

The landing page also plays the fallback comparison in `results/qnx-qemu-compare` (the hero's "Crash, no copy" view and the "What the copy is worth" section). Its figures come from `compare.json`, its thresholds from `scripts/compare.py`, and the build checks that the three runs share the fault run's faults, clip and preset, that each report's `fallback` matches its folder, that the warm copy has zero dropouts, and that dropouts recounted from the traces agree with `compare.json`. The test count is the number of `SC_TEST(` in `tests/*.c`.

`web/dist` deploys as a static site on Vercel (`vercel deploy web/dist`; the build copies `web/vercel.json` into it), where the board replays the recorded run. The QNX image serves the same `web/dist` through the HTTP bridge on port 8080, where the board finds the running engine and goes live; `/board/?bridge=http://localhost:8080` points a hosted copy at a local engine.
