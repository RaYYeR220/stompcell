# Stompcell

**A neural guitar amp for QNX 8.0 where every effect runs in its own process, and a crash never reaches your ears.**

[Watch the 3-minute demo](https://youtu.be/z6c0cLM_hCg) · [Listen to the crash](https://stompcell.vercel.app) · [the board](https://stompcell.vercel.app/board/) · [review in five minutes](JUDGES.md) · [request a run on QNX](https://github.com/RaYYeR220/stompcell/issues/1) (comment `/stompcell amp:kill@4.2`)

The amp in a modern modeller is a neural network. It is also the most complex code in the signal chain, and the one most likely to stall, run late or die. On stage that is a click, a gap, or silence. Stompcell runs each effect ("stomp") as its own QNX process ("cell"). Every 1.33 ms block, a supervisor (the "spine") hands each cell its 64 samples by message passing. If a cell answers late, hangs, crashes or returns garbage, the spine plays a warm copy of the same tone for that block, sets the cell aside, restarts it if it is stuck, and crossfades it back in eight blocks later. The block is never empty.

In the recorded run below the amp process is killed with `SIGKILL`, the cabinet hangs, and the reverb returns NaNs, all in the same 12 seconds of guitar. Zero blocks come out silent. Played again with the failed stage simply bypassed, or with nothing in its place, the same faults leave audible holes: the comparison is measured below.

![signal chain](docs/chain.svg)

## How it works

```
 DI in ─▶ spine ──block──▶ cell-gate ──▶ cell-amp ──▶ cell-cab ──▶ cell-delay ──▶ cell-reverb ──▶ out
           │  (each hand-over: MsgReply → the cell computes → MsgSend back, before its deadline)
           └─ fallbacks, always warm: gate · amp A2-Lite (same capture) · cab FIR (same IR) · dry · dry
```

- **Isolate.** Each effect is a separate process with its own address space: `stompcell-cell amp`, `stompcell-cell cab`, … A cell sends the spine a message and stays reply-blocked; the spine's reply *is* the next block. A busy or dead cell simply has no pending message, so it cannot hold up the chain.
- **Carry.** The spine runs a cheap copy of every stage on the same input every block (the amp's A2-Lite network of the same capture, the first 192 taps of the same cabinet, dry for delay and reverb). When a cell misses its deadline, the copy plays that block; nobody hears a gap.
- **Hand back.** After five missed blocks in a row a cell is benched for 0.5 s; a cell that holds a block for more than 20 ms without answering is killed (`SIGKILL`), and the spine's admin thread starts a new process. A returning cell is crossfaded back in over 8 blocks.

The per-block decisions are in `core/conductor.c` and `core/fsm.c`; they are plain C, tested on the host and on QNX.

## What QNX does here

| QNX feature | What Stompcell uses it for | Where |
|---|---|---|
| Native message passing (send / receive / reply) | the per-block hand-over; a cell's pending receive id *is* its readiness | `qnx/spine/rt.c`, `qnx/cell/cell.c` |
| `_NTO_CHF_DISCONNECT` pulses | the spine learns the instant a cell process dies | `qnx/spine/rt.c` (`handle`) |
| `_NTO_CHF_FIXED_PRIORITY` | receiving from a cell never drops the spine to the cell's priority | `qnx/spine/rt.c` (`sc_rt_init`) |
| `SCHED_SPORADIC` | each cell gets its stage budget per block; a hung cell drops to a low priority and cannot starve the others | `qnx/cell/cell.c` (`set_sporadic`) |
| Thread run masks | spine and cells share one core, so every hand-over is a direct context switch | `qnx/spine/spine.c`, `qnx/cell/cell.c` |
| Resource manager | parameters, cells and live audio as files under `/dev/stompcell` | `qnx/ctl/ctl.c` |
| io-snd driver (audio driver API, libpci) | a full-duplex sound card for the QEMU guest: virtio-sound PCI, our own virtio 1.x transport; guitar in, amped guitar out through `stompcell-spine --live` | `drivers/virtio-snd/`, `results/qnx-qemu-live/` |
| `slm` + boot customization | the image boots straight into the engine; the system tick is raised to 10 kHz (`procnto -C 10000`) | `image/slm.custom`, `scripts/make-image.sh` |
| Security policy (secpol) | each process runs as its own type; the bridge, the only process on the network, runs as its own user and cannot signal a cell, map the engine's memory, reach the spine's channel or become root | `image/secpol/`, `docs/security.md`, `scripts/make-image.sh --secpol secure` |
| Timer tolerance / high-resolution timers | measuring how precisely a target wakes a real-time thread | `qnx/tools/timerprobe.c` |

```sh
# on the target
cat /dev/stompcell/status                    # JSON snapshot: every cell's health, pid, counters
echo 0.3  > /dev/stompcell/param/reverb.mix   # change a parameter between two blocks
echo kill > /dev/stompcell/cell/amp           # kill the amp process; listen: nothing drops
```

## Results

Recorded on QNX 8.0 (SDP 8.0 with current patches; `uname -a` is in each `target.txt`) in QEMU with KVM, on a Windows 11 desktop under WSL2, so inside two layers of virtualization. These are our own software's timings; the host occasionally stalls the virtual CPUs for several milliseconds, and those stalls show up as late blocks. Every late block was played by the spine's copy of the same stage. Raw data: [`results/`](results/).

<!-- results:begin -->
**What the warm copy is worth** (`results/qnx-qemu-compare`, `scripts/compare-run.sh`): the same clip and the same three faults (`amp:kill@3.0 cab:hang@7.0 reverb:garbage@9.5-10.0`), rendered on QNX three times with a different fallback, against a render with no faults. A dropout is a 1.33 ms block at least 20 dB quieter than the same block without faults; the fault windows run from each fault to 1 s after it.

| fallback | dropouts in the fault windows | dropouts elsewhere (VM stalls) | worst 50 ms dip | match to the fault-free sound |
|---|---|---|---|---|
| **Stompcell** (warm copy of the same stage) | 0 | 0 | -4.0 dB | 13.3 dB |
| dry bypass (the failed stage is skipped) | 121 | 235 | -25.6 dB | 4.4 dB |
| no fallback (the failed stage plays nothing) | 1,042 | 1,127 | silence | 4.2 dB |

**qnx-qemu-fault-run** (faults injected): 9,000 blocks = 12.0 s, **0 silent blocks**, 0 samples scrubbed. Spine time per block p50 512 µs, p99 1592 µs (block period 1,333 µs); block start delay p50 101 µs, p99 546 µs.

| cell | served by the cell | late | dead | garbage | benched | killed | processes | round trip p50 / p99 |
|---|---|---|---|---|---|---|---|---|
| gate | 8,097 | 153 | 0 | 0 | 2 | 0 | 1 | 16 / 98 µs |
| amp | 8,109 | 116 | 1 | 0 | 2 | 0 | 2 | 344 / 701 µs |
| cab | 7,779 | 96 | 0 | 0 | 3 | 1 | 2 | 25 / 143 µs |
| delay | 8,513 | 112 | 0 | 0 | 1 | 0 | 1 | 3 / 175 µs |
| reverb | 7,782 | 88 | 0 | 5 | 3 | 0 | 1 | 6 / 85 µs |

Faults: amp kill at 3.0 s, cab hang at 7.0 s, reverb garbage at 9.5 s.

**qnx-qemu-clean-run** (no faults): 9,000 blocks = 12.0 s, **0 silent blocks**, 0 samples scrubbed. Spine time per block p50 502 µs, p99 22801 µs (block period 1,333 µs); block start delay p50 97 µs, p99 21477 µs.

| cell | served by the cell | late | dead | garbage | benched | killed | processes | round trip p50 / p99 |
|---|---|---|---|---|---|---|---|---|
| gate | 8,565 | 60 | 0 | 0 | 1 | 0 | 1 | 15 / 75 µs |
| amp | 8,578 | 47 | 0 | 0 | 1 | 0 | 1 | 331 / 645 µs |
| cab | 8,576 | 49 | 0 | 0 | 1 | 0 | 1 | 25 / 114 µs |
| delay | 8,581 | 44 | 0 | 0 | 1 | 0 | 1 | 3 / 56 µs |
| reverb | 8,587 | 38 | 0 | 0 | 1 | 0 | 1 | 6 / 67 µs |
<!-- results:end -->

## Run it

You need the free QNX Everywhere licence (QNX SDP 8.0), a Linux host or WSL2 with KVM, QEMU, CMake + Ninja, and Node 18+ for the site.

```sh
source ~/qnx800/qnxsdp-env.sh
cmake -S . -B build/qnx-x86_64 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-x86_64.cmake && cmake --build build/qnx-x86_64
node web/build.mjs                                             # the site and the board the image serves on :8080
scripts/make-image.sh ~/stompcell-image build/qnx-x86_64      # mkqnximage + Stompcell + 10 kHz tick
scripts/qemu-run.sh ~/stompcell-image                          # boots into the engine; ssh -p 2222 root@localhost
```

Then open `http://localhost:8080/board` for the board, or reproduce the fault run (stop the engine slm started first: both would claim the same channel name):

```sh
ssh -p 2222 root@localhost
slmctl "stop stompcell-spine"
cd /data/stompcell && bin/stompcell-spine --render assets/di/riff-clean.wav run.wav \
   --preset assets/presets/crunch.preset --assets assets --cell bin/stompcell-cell \
   --fault amp:kill@3.0 --fault cab:hang@7.0 --fault reverb:garbage@9.5-10.0 --report run.json --trace run.csv
```

Add `--fallback dry` or `--fallback mute` to hear the same faults without the warm copy; `scripts/compare-run.sh` does all three and measures them. On an image built with `--secpol secure`, start it as `on -T sc_spine_t bin/stompcell-spine ...` (see `docs/security.md`).

**Play through it live.** Boot with a sound card, `scripts/qemu-run.sh ~/stompcell-image --audio pa` (the host's default input is the guitar, its default output the amp; on Windows, WSLg's PulseAudio), then on the target:

```sh
slmctl "stop stompcell-spine"
SC_LIVE_LATENCY_US=20000 /data/stompcell/bin/stompcell-spine --live --device hw:0,0 \
   --preset /data/stompcell/assets/presets/crunch.preset --assets /data/stompcell/assets --cell /data/stompcell/bin/stompcell-cell
```

The guest's sound card is driven by `drivers/virtio-snd`, a full-duplex io-snd driver for virtio-sound written for Stompcell; io-snd starts with it at boot.

Host build and tests (no QNX needed): `cmake -S . -B build/host && cmake --build build/host && ctest --test-dir build/host`. The same 31 tests run on the QNX target (`/data/stompcell/tests`).

## Repository

| Path | What |
|---|---|
| `dsp/` | neural amp wrapper (NAM A2), gate, partitioned FFT convolution, delay, reverb, output safety |
| `core/` | stage health state machine, the conductor, presets, chain assembly, offline render |
| `qnx/` | spine (real-time thread, admin thread, live/loop/render modes), cells, `stompcell-ctl` resource manager, HTTP bridge, timer probe |
| `drivers/virtio-snd/` | io-snd driver for virtio-sound PCI (full duplex), its own virtio 1.x PCI transport, a diagnostic tool, test scripts |
| `image/`, `scripts/` | image build (mkqnximage, slm, boot tick, security policy, sound), QEMU runner, deploy, comparison runs |
| `assets/` | neural captures, cabinet IRs, DI clips, presets (sources and licences in `assets/SOURCES.md`) |
| `tests/` | host and target tests |
| `results/` | recorded QNX runs: report, per-block trace, audio |
| `web/` | the site and the browser board |

## Honest limits

- Measured in QEMU, not on hardware. The aarch64 build and a Raspberry Pi 5 image are not tested on a board.
- Capture and cabinet changes are applied when a cell restarts; parameter changes apply between blocks.
- Live audio in QEMU goes through QEMU's and the host's sound servers: the best round trip on our machine was 15.2 ms (10 ms guest buffers), 27.2 ms with 20 ms buffers (`results/qnx-qemu-live`). QEMU delivers audio in bursts, so buffers below 10 ms underrun there; on a board with a real codec the spine's 4 ms default applies.
- The virtio-sound driver's MSI-X path is written but untested (QEMU's `pc` machine reports no MSI-X table to pci-server); it runs on INTx. Its security policy rules for io-snd are not recorded yet.

## Credits

Neural amp engines and captures: TONE3000 / Neural Amp Modeler (MIT). FFT: kissfft (BSD-3-Clause). Reverb structure after Freeverb by Jezar at Dreampoint (public domain). Details in `third_party/VERSIONS.md` and `assets/SOURCES.md`.

MIT licence.
