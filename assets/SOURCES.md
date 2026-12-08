# Assets and their sources

Every file under `assets/` and `tests/data/` is listed here with its origin and licence.

| File | Origin | Licence |
|---|---|---|
| `captures/test_a2lite.namb`, `captures/test_a2full.namb` | NeuralAmpModelerCore A2 test models, converted to `.namb`; taken from https://github.com/tone-3000/embedded `weights/` (v2.0.0) | MIT (Copyright (c) 2023 Steven Atkinson; see `third_party/nam_a2/NOTICE`) |
| `captures/{deluxe,jcm,ac10,dumble,ampeg,5153,jc}.{lite,full}.namb` | NAM A2 captures from https://github.com/tone-3000/neural-amp-modeler-wasm `library/models/` (`deluxe-a2.nam`, `jcm.nam`, `ac10.nam`, `dumble.nam`, `ampeg.nam`, `5153.nam`, `jc.nam`; commit `0136dd1d966e8c696d5a3400d202258e3c3cd99d`), converted with `scripts/convert_captures.sh` (`--slim 0.25` → lite, `--slim 1.0` → full) | MIT (Copyright (c) 2026 TONE3000) |
| `irs/{celestion,mesa,ampeg}.wav` | https://github.com/tone-3000/neural-amp-modeler-wasm `library/irs/` (same commit) | MIT (Copyright (c) 2026 TONE3000) |
| `irs/eminence.wav` | same source, resampled from 44.1 kHz to 48 kHz with sox | MIT (Copyright (c) 2026 TONE3000) |
| `di/riff-clean.wav`, `di/riff-crunch.wav`, `di/riff-heavy.wav` | https://github.com/tone-3000/neural-amp-modeler-wasm `library/inputs/` (`Mayer - Guitar.wav`, `Brit - Guitar.wav`, `Metalcore - Guitar.wav`), first 12 s | MIT (Copyright (c) 2026 TONE3000) |
| `tests/data/golden_input.raw`, `tests/data/golden_a2lite_output.raw`, `tests/data/golden_a2full_output.raw` | https://github.com/tone-3000/embedded `test/` (v2.0.0); outputs computed with NeuralAmpModelerCore | MIT |

Amplifier and speaker brand names identify the gear a capture was made from; they are trademarks of their owners and do not imply endorsement.
