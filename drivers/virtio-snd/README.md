# virtio-snd: an io-snd driver for virtio-sound PCI on QNX 8.0

`sndrv-ctrl-virtio_snd.so` is a QNX 8.0 `io-snd` driver for the virtio sound
device ([virtio 1.2, section 5.14](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html))
on PCI, as QEMU emulates it with `-device virtio-sound-pci`. It plays and
records at the same time (one playback and one capture subchannel), so a QNX
guest under QEMU gets a full-duplex sound card. Stompcell uses it to run
`stompcell-spine --live` inside a VM: guitar in, amped guitar out.

It talks to the hardware through libpci and its own small virtio 1.x
transport; there is no virtio framework underneath, and no hypervisor-specific
code.

## What it supports

| | |
|---|---|
| Device | virtio-sound, PCI vendor `1af4` device `1059` (modern virtio 1.x only); the first one, or `pci_index=N` |
| PCM | one device, `pcmC0D0p` (the device's first output stream) and `pcmC0D0c` (its first input stream), one subchannel each |
| Formats | S16_LE, S32_LE, FLOAT_LE, as far as the device offers them |
| Rates | every rate the device offers that io-snd has a name for: 8 to 192 kHz with QEMU |
| Channels | the device's range (1 to 2 with QEMU) |
| Periods | 64 B to 64 KiB, 2 to 32 per buffer |
| Interrupts | MSI-X (one vector), INTx, or polling; `auto` picks the first that works |
| Access | interleaved, read/write and mmap (read/write is what the tests used) |

How the data moves:

- One io-snd fragment is one virtio period. `SET_PARAMS` gets the exact
  buffer and period io-snd negotiated with the client.
- **Playback is zero-copy.** Each tx message points the device at a fragment
  of io-snd's own DMA buffer. Up to `tx_ahead` fragments (default: all but
  one) are at the device at a time; when one completes the next is queued,
  like a DMA engine that prefetches.
- **Capture bounces** through the driver's own DMA memory: the device fills
  period-sized buffers (as many as the ring has fragments, by default), and
  each one is copied into io-snd's ring when it completes.
- Each completed period is one `dma_interrupt()`; `position()` reports the
  completed periods.
- The control queue is synchronous and polled (a request takes tens of
  microseconds); only the tx and rx queues use the interrupt.
- The DMA memory (queues, control buffer, capture buffers; 640 KiB) is a named,
  physically contiguous shared memory object, `/dev/shmem/virtio-snd-dma-<bdf>`.
  It is deliberately never freed: if io-snd is killed while the device is still
  writing captured audio, the memory stays reserved instead of being handed to
  another process. The next io-snd resets the device first and reuses it.

## Files

| file | |
|---|---|
| `virtio_pci.c`, `virtio_pci.h` | virtio 1.x PCI transport on libpci: capability discovery, BAR mapping, feature negotiation, split virtqueues, MSI-X/INTx |
| `vsnd.c`, `vsnd.h` | virtio-snd: device bring-up, control requests, I/O message pools; independent of io-snd |
| `vsnd_io_snd.c` | the io-snd driver (`card_dll_init`, the PCM callbacks, interrupt/polling service) |
| `vsnd_info.c` | `vsnd-info`: lists the device's streams and plays/records without io-snd |
| `io_snd_virtio.conf` | io-snd configuration |
| `virtio_snd.build` | IFS buildfile snippet that starts io-snd with the driver at boot |
| `test/wavcheck.py` | checks a recorded tone: frequency, level, purity, clicks, gaps (Python stdlib only) |
| `test/duplexcheck.py` | compares a recorded duplex loop with an offline render: round trip, match, dropped samples (numpy) |
| `Makefile` | builds both with `qcc` |

## Build

Needs the QNX SDP 8.0 with the io-snd and ALSA packages installed
(`com.qnx.qnx800.target.sound.io_snd`, `com.qnx.qnx800.target.sound.alsa`).

```sh
source ~/qnx800/qnxsdp-env.sh
make                      # -> build/x86_64/sndrv-ctrl-virtio_snd.so, build/x86_64/vsnd-info
make OUT=/some/dir        # build elsewhere
```

## Install and run

Copy to the target (or put them in the IFS with `virtio_snd.build`):

| from | to |
|---|---|
| `build/x86_64/sndrv-ctrl-virtio_snd.so` | anywhere on `LD_LIBRARY_PATH`, e.g. `/lib/dll` |
| `$QNX_TARGET/x86_64/sbin/io-snd` | `/sbin` |
| `$QNX_TARGET/x86_64/lib/libasound.so.5` | `/lib` |
| `$QNX_TARGET/x86_64/lib/dll/snd-swmix.so` | next to the driver (io-snd loads it at startup) |
| `$QNX_TARGET/x86_64/usr/bin/wave`, `waverec` | optional, to test |
| `io_snd_virtio.conf` | `/etc/system/config/sound/` |

```sh
io-snd -c /etc/system/config/sound/io_snd_virtio.conf
ls /dev/snd                    # controlC0  pcmC0D0c  pcmC0D0p
wave -Dhw:0,0 tone.wav         # play
waverec -Dhw:0,0 -t 5 rec.wav  # record 5 s
```

The configuration:

```ini
[global]
verbosity=0x1          # driver messages (stream setup, per-stream statistics) in slog2

[ctrl]
name=virtio_snd
disable_sw_mixer=1     # clients get the device directly (io-snd's mixer works in 16 ms fragments)
#sw_mixer_sample_size=16   # with the mixer: the format it runs at (see below)
#pci_index=0           # which virtio-sound function
#irq=auto              # auto | msix | intx | poll
#tx_ahead=0            # playback periods at the device (0 = all but one)
#rx_periods=0          # capture buffers at the device (0 = periods in the ring)
#poll_us=500           # polling interval without an interrupt
```

With `disable_sw_mixer` removed, io-snd puts its software mixer in front of
the playback side and several programs can play at once. The mixer then runs
at the widest format the device offers (32-bit) and refuses 16-bit clients
unless `sw_mixer_sample_size=16` is set; with that, `wave` of a 16-bit file
through the mixer gives the same clean tone as without it (the mixer drives
the device with 2 x 16 ms periods). Setting `sw_mixer_rate` as well made io-snd
reject the card here, so leave it out.

slog2 gets one line per stream on release, e.g.
`virtio_snd playback: 50 periods, 0 bad status, 0 short, 0 stalls`; a stall
is a moment where every queued playback period had completed before the next
one was queued (expected with only 2 periods in the ring, where just one can
be at the device).

`vsnd-info` (run it while io-snd is *not* running; io-snd owns the device
exclusively) shows what the device offers and can play a tone or record
without io-snd, which separates device/transport problems from io-snd ones:

```
# vsnd-info
virtio-sound at PCI 0:4.0  caps via config scan  irq poll (-1)  queues 4
dma arena 640 KiB at 0x7ddd1000  jacks 0  streams 2  chmaps 0
stream 0: output  channels 1..2  features 0x0  formats S8 U8 S16 U16 S32 U32 FLOAT  rates 5512 8000 ... 384000
stream 1: input   channels 1..2  features 0x0  formats S8 U8 S16 U16 S32 U32 FLOAT  rates 5512 8000 ... 384000
# vsnd-info -p 3          # 1 kHz sine for 3 s
played 300/300 periods of 480 frames in 2.964 s (48588.8 frames/s), status errors 0
# vsnd-info -c 5 -o /tmp/rec.wav
```

## QEMU

```sh
qemu-system-x86_64 -enable-kvm -cpu host -smp 2 -m 2G ... \
  -audiodev pa,id=snd0,out.frequency=48000,in.frequency=48000,timer-period=1000 \
  -device virtio-sound-pci,audiodev=snd0,streams=2
```

- `streams=2` gives one output and one input stream (QEMU's default is one
  output only).
- Set `in.frequency`/`out.frequency` to the rate you play at (QEMU's default
  is 44100 and it resamples); lower `timer-period` (default 10000 µs) so
  QEMU's audio core moves data in small steps.
- `-audiodev wav,id=snd0,path=out.wav,out.frequency=48000` records
  everything played, which is the easy way to check playback. It has no
  input.
- With PulseAudio (`pa`; under WSL2 the WSLg server is
  `server=unix:/mnt/wslg/PulseServer`), `in.latency`/`out.latency` (µs)
  set how much QEMU buffers on the host side, and `in.name`/`out.name` pick
  the source and sink.

## How it was tested

QNX 8.0 x86_64 (a plain mkqnximage QEMU image, system tick 10 kHz) under
QEMU 8.2.2 with KVM, 2 vCPUs, on WSL2 on Windows 11. The driver ran with INTx
(IRQ 11); see the limits for MSI-X.

1. **io-snd starts.** `io-snd -c io_snd_virtio.conf` creates
   `/dev/snd/controlC0`, `pcmC0D0p`, `pcmC0D0c`. slog2:
   `virtio_snd: virtio-sound PCI 0:4.0, INTx irq 11 (config scan ...), playback stream 0, capture stream 1`.
2. **Playback.** QEMU with the wav backend; a 5 s 1 kHz sine at -6 dBFS
   (`sox -n -r 48000 -c 2 -b 16 sine1k.wav synth 5 sine 1000 vol 0.5`)
   played with `wave -Dhw:0,0 sine1k.wav` (5 x 100 ms periods). The host
   file, checked with `test/wavcheck.py out.wav --freq 1000`: 999.89 Hz,
   -9.03 dBFS RMS (a -6.02 dBFS sine), all of the signal at 1 kHz, 0 clicks,
   0 gaps. Driver: 50 periods, 0 bad status, 0 stalls.
3. **Capture.** QEMU with the pa backend reading a PulseAudio null sink's
   monitor; the host plays a 440 Hz sine at -12 dBFS into it and the guest
   records with `waverec -Dhw:0,0 -t 5 rec.wav`. `wavcheck.py rec.wav --freq 440`:
   440.0 Hz, -15.05 dBFS RMS (a -12.04 dBFS sine), 0 clicks, 0 gaps, 50 periods.
4. **Duplex through Stompcell.** One 4-channel PulseAudio null sink carries
   both directions, so a single recording of its monitor has what went into
   the guest and what came back on the same clock:

   ```sh
   pactl load-module module-null-sink sink_name=vsnd_quad rate=48000 channels=4 \
     channel_map=front-left,front-right,rear-left,rear-right
   pactl load-module module-remap-source source_name=vsnd_in master=vsnd_quad.monitor channels=2 \
     master_channel_map=front-left,front-right channel_map=front-left,front-right remix=no
   pactl load-module module-remap-sink sink_name=vsnd_out master=vsnd_quad channels=2 \
     master_channel_map=rear-left,rear-right channel_map=front-left,front-right remix=no
   # QEMU: -audiodev pa,id=snd0,in.name=vsnd_in,out.name=vsnd_out,in.latency=5000,out.latency=5000,
   #       in.frequency=48000,out.frequency=48000,timer-period=1000
   sox assets/di/riff-clean.wav -b 16 -c 4 feed4.wav remix 1 1 0 0 pad 1 1
   parec --device=vsnd_quad.monitor --channels=4 --rate=48000 --format=s16le --file-format=wav loop4.wav &
   # guest: SC_LIVE_LATENCY_US=10000 stompcell-spine --live --device hw:0,0 --preset .../crunch.preset
   paplay --device=vsnd_quad --channel-map=front-left,front-right,rear-left,rear-right feed4.wav
   # guest: stompcell-spine --render riff-clean.wav render.wav --preset .../crunch.preset --fast
   test/duplexcheck.py loop4.wav di16.wav render16.wav    # 16-bit copies of the clip and the render
   ```

   The guitar came back amped: in every 250 ms window the output matches the
   offline render of the same clip and preset (median correlation 0.9997 with
   20 ms buffers), while it hardly resembles the dry DI (0.32). Runs of about
   20 s each (15 000 blocks of 64 frames), crunch preset:

   | guest buffer (period) | QEMU pa latency | round trip | spine xruns (capture/playback) | output vs. render, 250 ms windows | timeline steps in the 12 s clip |
   |---|---|---|---|---|---|
   | 20 ms (240 frames) | 10 ms | 27.2 ms | 0 / 1 (at start, before the clip) | median 0.9997, min 0.975 | none |
   | 10 ms (120 frames) | 5 ms | 15.2 ms | 0 / 1 | median 0.998, 4 of 47 below 0.95 | 3 (-1, +33, +240 samples) |
   | 10 ms (120 frames) | 10 ms | 18.8 ms | 2 / 37 | median 0.998, 3 of 47 below 0.95 | 5 |
   | 4 ms (48 frames) | 10 ms | - | continuous | - | - |

   The driver itself reported no bad status and no short periods in any run
   (`hw_release` statistics in slog2).

5. **Boot image.** An IFS built with `virtio_snd.build` appended starts io-snd
   at boot (`io-snd -c /proc/boot/io_snd_virtio.conf`, `/dev/snd/pcmC0D0*`
   present after boot), and `wave` from `/proc/boot` plays the same tone as in
   check 2 with the same result (999.89 Hz, -9.03 dBFS, 0 clicks, 0 gaps).

## Latency

The round trip under QEMU is the guest's buffering plus QEMU's and the host
sound server's. QEMU completes a playback period as soon as it has copied it
into its own buffer and delivers capture in bursts of several milliseconds,
so the guest has to buffer more than QEMU does or it underruns over and over:
with 4 ms buffers and QEMU at 10 ms, playback xruns every few hundred
milliseconds. The best setting found on this machine was 10 ms guest buffers
(2.5 ms periods) with `in.latency=5000,out.latency=5000,timer-period=1000`:
15.2 ms from the host's input to the host's output, one xrun in 20 s. 20 ms
buffers gave 27 ms and a clean clip. The limit is the host side: the driver
itself takes periods down to 64 bytes, and a host audio path that buffers
less lets the guest buffer less.

`stompcell-spine --live` takes its buffer size from `SC_LIVE_LATENCY_US`
(default 4000, what a hardware card can do).

## Limits

- One playback and one capture subchannel, from the device's first output
  and first input stream; further streams are ignored.
- No pause/resume, no volume or mute controls (virtio-snd has none), no
  channel maps, no jack events.
- QEMU 8.2 sends no period-elapsed or xrun events and returns
  `latency_bytes = 0`, so `position()` advances a whole period at a time.
- MSI-X is implemented but was not exercised: on the mkqnximage `pc`-machine
  image, pci-server reports the MSI-X table BAR with size 0 (for virtio-net
  as well), `cap_msix_set_nirq()` fails with `PCI_ERR_IRQ_CFG`, and `auto`
  falls back to INTx. The MSI-X module (`pci_cap-0x11.so`) must also be in
  `PCI_CAP_MODULE_DIR`, or libpci reports `PCI_ERR_NO_MODULE`.
- libpci only lets a driver read config space from 0x40 on, so the
  capability list pointer at 0x34 is out of reach. The driver finds the virtio
  capabilities through the vendor capability module when one is installed
  (`pci_cap-0x09-1af4ffff.so`, a copy of `pci_cap-0x09-ffffffff.so`) and
  otherwise by recognising the capability chain in 0x40-0xff ("config scan",
  what ran in the tests). On x86, libpci does those reads with port I/O from
  the calling thread, which therefore needs I/O privileges (`vp_open()` asks
  for them; io-snd runs as root).
- Only x86_64 was built and tested. The code has no x86 dependencies beyond
  cache-coherent DMA; `make ARCH=aarch64le` builds it but it has not run on
  arm64 (a non-coherent platform would need cache maintenance on the rings).
- A capture overrun reaches the reader as `-EIO` (that is io-snd's reporting,
  not the driver's); `snd_pcm_recover()` does not handle it, so a client has
  to call `snd_pcm_prepare()` itself (Stompcell's live mode does).
- The 640 KiB DMA object stays allocated until reboot (see above).

## Licence

MIT, like the rest of Stompcell. Written from the virtio 1.2 specification
and the io-snd headers in the QNX SDP. QNX's Raspberry Pi 4 sample sound
drivers (`com.qnx.qnx800.target.rpi4_snd.src`, Apache-2.0) were read to learn
the io-snd 8.0 driver API; no code was copied from them or from any other
driver.
