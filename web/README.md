# Stompcell website and board

`node web/build.mjs` builds the site into `web/dist` (no dependencies): the landing page at `/` and the board at `/board/`. Every number on both pages is computed at build time from the recorded QNX runs in `results/` and the engine's own constants in the C sources.

`web/dist` deploys as a static site on Vercel (`web/vercel.json`), where the board replays the recorded run. The QNX image serves the same `web/dist` through the HTTP bridge on port 8080, where the board finds the running engine and goes live; `/board/?bridge=http://localhost:8080` points a hosted copy at a local engine.
