# Claims and their evidence

Tiers: **REPRODUCIBLE** = a command in this repository reproduces it · **RECORDED** = measured on our QNX target, raw data in `results/` · **CITED** = from a public source, linked · **NOT CLAIMED** = we do not say this.

| Claim | Tier | Evidence |
|---|---|---|
| Stompcell builds with qcc and runs on QNX 8.0 | REPRODUCIBLE | `cmake/qnx-x86_64.cmake`, README *Run it*; `results/*/target.txt` (`QNX stompcell 8.0.0`) |
| Each effect runs in its own QNX process | REPRODUCIBLE | `qnx/cell/cell.c`; `pidin` on the target shows one `stompcell-cell` per stage |
| In the fault run, 0 of 9,000 blocks were silent while the amp was killed, the cabinet hung and the reverb returned garbage | RECORDED | `results/qnx-qemu-fault-run/report.json` (`silent_blocks`), `trace.csv`, `output.mp3` |
| With the same faults, the warm copy gives 0 dropouts where a dry bypass or no fallback give many (table in the README) | RECORDED + REPRODUCIBLE | `results/qnx-qemu-compare/compare.json`, per-run reports, traces and audio; `scripts/compare-run.sh` re-runs it on a target; `scripts/compare.py` defines the metrics |
| A killed cell is detected by a disconnect pulse and restarted | RECORDED | `report.json` (amp `"dead": 1`, `"processes": 2`); `qnx/spine/rt.c` (`handle`), `qnx/spine/admin.c` |
| A hung cell is killed only when it holds a block for more than 20 ms | RECORDED | `report.json` (cab `"kills": 1`); `qnx/spine/rt.c` (`rt_kill`) |
| A cell that returns NaN or out-of-range samples never reaches the output | REPRODUCIBLE | `tests/test_conductor.c` (`garbage_never_reaches_output`), `core/conductor.c`; reverb `"garbage"` in `report.json` |
| The conductor never outputs a silent block under random faults | REPRODUCIBLE | `tests/test_conductor.c` (`random_faults_property`, 20,000 blocks) |
| The neural amp output matches NeuralAmpModelerCore | REPRODUCIBLE | `tests/test_amp.c` (ESR below −100 dB against the reference outputs) |
| The same 31 tests pass on the host and on the QNX target | REPRODUCIBLE | `ctest`; `/data/stompcell/tests/test_*` on the target |
| Timings in `results/` (spine time, round trips, late blocks) | RECORDED | `trace.csv`; QNX 8.0 in QEMU with KVM, Windows 11 + WSL2 host; our software only |
| The default 1 ms tick rounds timers to 1 ms on this target; 10 kHz gives 100 µs | REPRODUCIBLE | `qnx/tools/timerprobe.c` (`sc-timerprobe`) |
| Under the security policy the bridge cannot signal a cell, map the engine's shared memory, connect to the spine's channel or become root, while Stompcell runs normally | REPRODUCIBLE | `scripts/make-image.sh --secpol secure`; commands and their outputs in `docs/security.md` |
| DigiTech's JamMan pedals ran QNX Neutrino | CITED | QNX press release, 12 Aug 2010: http://www.qnx.com/news/pr_4305_4.html |
| Stompcell has been run on real hardware (Raspberry Pi 5 or other) | NOT CLAIMED | aarch64 toolchain file only |
| Any comparison of QNX's performance with another operating system | NOT CLAIMED | — |
| Our io-snd driver gives the QEMU guest a full-duplex virtio-sound card; a 1 kHz sine plays back and a 440 Hz sine records at the exact level with no clicks or gaps | RECORDED + REPRODUCIBLE | `drivers/virtio-snd/README.md` (checks 1–3, 5), `results/qnx-qemu-live/driver-checks.log`, `drivers/virtio-snd/test/wavcheck.py` |
| Guitar played live into the guest comes back amped by Stompcell: 27.2 ms round trip with 20 ms buffers (15.2 ms with 10 ms), output matching the offline render (median correlation 0.9997 per 250 ms) | RECORDED | `results/qnx-qemu-live/` (audio in and out, `duplex-*.txt`, spine logs); `drivers/virtio-snd/test/duplexcheck.py` |
| The driver's MSI-X path works | NOT CLAIMED | written, untested: QEMU's `pc` machine reports no MSI-X table to pci-server; all tests ran on INTx |
