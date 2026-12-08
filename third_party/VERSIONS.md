# Third-party code

| Directory | Upstream | Revision | Licence |
|---|---|---|---|
| `nam_a2/` (`nam_a2lite.*`, `nam_a2full.*`, `namb_reader.*`) | https://github.com/tone-3000/embedded (engines/cortex-a76, namb) | tag v2.0.0, `b84b60c652cb386ea341be50b8c665ae8a489cff` | MIT (see `nam_a2/LICENSE`, `nam_a2/NOTICE`) |
| `kissfft/` (`kiss_fft.*`, `kiss_fftr.*`, `_kiss_fft_guts.h`, `kiss_fft_log.h`) | https://github.com/mborgerding/kissfft | `de93ec32a1bed6360d6c37a71bea4d984394bb42` | BSD-3-Clause (see `kissfft/COPYING`, `kissfft/LICENSES/`) |
| `freeverb/readme.txt` | https://github.com/sinshu/freeverb (Freeverb by Jezar at Dreampoint) | `cfcea55553fb59ac57ebf2a237f72cad4296f2b0` | Public domain; `dsp/reverb.c` is a mono C rewrite of its comb/allpass structure and tunings |

The NAM engine files are used unmodified. On x86_64 the Cortex-A76 engines build with their portable scalar fallback.
