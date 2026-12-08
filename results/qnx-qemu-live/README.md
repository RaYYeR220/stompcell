# Live through the virtio-sound driver

`stompcell-spine --live` on QNX 8.0 in QEMU/KVM, with the guest's sound card driven by `drivers/virtio-snd`. The host played the clean DI clip into the guest's input; one 4-channel recording on the host caught what went in and what came back on the same clock (setup: `drivers/virtio-snd/README.md`, check 4).

| file | what |
|---|---|
| `input-di.mp3` | the guitar going into the guest |
| `output-live.mp3` | what Stompcell played back, live, crunch preset, 20 ms guest buffers |
| `duplex-20ms.txt`, `duplex-10ms.txt` | `drivers/virtio-snd/test/duplexcheck.py`: round trip, and how closely the live output matches the offline render of the same clip (per 250 ms window), against the dry input for contrast |
| `spine-20ms.log`, `spine-10ms.log` | the spine's own report: negotiated buffer and period, blocks, xruns |
| `driver-checks.log` | the playback and capture checks (1 kHz and 440 Hz sines) |

The round trip includes QEMU's and the host sound server's buffering; it is this virtual machine's, not a board's.
