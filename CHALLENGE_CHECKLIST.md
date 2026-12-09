# QNX Global Hackathon: criteria and where to find the evidence

Category: **Robotics & Medical** ("real-time applications where timing, safety, or reliability is critical").

| Criterion | Evidence |
|---|---|
| **Stage 1: builds for or runs on QNX 8.0, not only named** | `cmake/qnx-x86_64.cmake` (qcc), `qnx/` sources using QNX APIs, `scripts/make-image.sh` (mkqnximage, mkifs), `results/*/target.txt`, recorded QNX runs in `results/` |
| **Build/run instructions: QNX version, target, toolchain** | README *Run it*: QNX SDP 8.0 with current patches (`results/*/target.txt`), QEMU x86_64 with KVM (`scripts/qemu-run.sh`), qcc `gcc_ntox86_64` |
| **Technological implementation** | five cell processes + spine with send/receive/reply (`qnx/spine/rt.c`, `qnx/cell/cell.c`); disconnect pulses; sporadic scheduling; resource manager (`qnx/ctl/ctl.c`); boot-time tick and slm start-up (`image/`, `scripts/make-image.sh`); a full-duplex io-snd driver for virtio-sound with its own virtio PCI transport (`drivers/virtio-snd/`), so the engine plays live in the VM (`results/qnx-qemu-live/`); 31 tests on host and target (`tests/`) |
| **Design: a complete product, not a proof of concept** | boots into the engine; parameters and fault injection as files (`/dev/stompcell`); HTTP bridge (`qnx/bridge`); browser board with live and replay modes and a landing site (`web/`); presets and 7 neural captures (`assets/`) |
| **Potential impact: a real problem in a QNX market, and why an RTOS** | README intro and *How it works*; the site's *Why a real-time OS* section; QNX has shipped in guitar pedals before (DigiTech JamMan, `CLAIMS.md`) |
| **Innovation & AI creativity** | the neural amp (NAM A2) runs inside a hard per-block deadline, with a smaller network of the same capture as its in-spine fallback ("degrade, don't drop"); `core/conductor.c`, `core/stages.c` |
| **Bonus: QNX-specific technologies** | message passing, pulses, `_NTO_CHF_FIXED_PRIORITY`, `SCHED_SPORADIC`, run masks, resource manager, slm, `procnto -C`, timer tolerance, security policies with a type per process, an io-snd audio driver on libpci started from the IFS at boot (`qnx/`, `image/`, `image/secpol/`, `docs/security.md`, `drivers/virtio-snd/`) |
| **Verify it yourself, without installing anything** | comment on [issue #1](https://github.com/RaYYeR220/stompcell/issues/1): CI builds with qcc, boots QNX 8.0 in QEMU/KVM, runs the tests on the target, renders your faults and replies with the results (`.github/workflows/qnx.yml`, `scripts/ci/`); the site [stompcell.vercel.app](https://stompcell.vercel.app) plays the recorded runs |
| **Bonus: codelab** | [qnx/codelabs#116](https://github.com/qnx/codelabs/pull/116): `codelab/pass-an-audio-block-between-processes.md` with `codelab/blockpass/`, every output from QNX 8.0 |
| **Video under 3 minutes, on YouTube** | [youtu.be/z6c0cLM_hCg](https://youtu.be/z6c0cLM_hCg) (2:57): real ssh session on the QNX target, the board live while cells are killed, the comparison, live audio through the driver, the CI reply on issue 1 |
| **Open-source licence visible** | `LICENSE` (MIT) |
