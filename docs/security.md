# Security policy

Stompcell can run under a QNX 8.0 security policy. Each process gets its own
type, and each type may do only what that process needs. The bridge is the
only process on the network, so it also runs as its own user, `stompcell`
(880), instead of root. If the bridge is taken over, it can still do what the
editor does (set parameters, send cell commands through `stompcell-ctl`) and
nothing more: no channel to the spine, no shared memory, no signals to the
cells, no sound card.

Policy source: `image/secpol/stompcell.secpol` (Stompcell's types, written by
hand) and `image/secpol/base.secpol` (the QEMU image's own services:
slogger2, devb, io-sock, sshd, slm, the root login). slm gives each component
its type (`image/slm.custom`).

## Types

| Type | Process | May | May not |
|---|---|---|---|
| `sc_spine_t` | `stompcell-spine` (root) | attach `stompcell/rt`, lock its memory, spawn cells (they become `sc_cell_t`), read and write the disk, connect to the audio driver (`io_snd_t`) in `--live` mode | use the network, attach any other path |
| `sc_cell_t` | `stompcell-cell` ×5 (root) | connect to the spine's channel, read the assets | use the network, attach paths |
| `sc_ctl_t` | `stompcell-ctl` (root) | attach `/dev/stompcell/...` | connect to the spine, use the network |
| `sc_bridge_t` | `python3 stompcell_bridge.py` (user 880) | connect to ctl (`/dev/stompcell/*`), the disk, `/dev/random`, the network | connect to the spine, connect to the audio driver, signal other users, become root, override file permissions |

The spine needs no priority ability: its SCHED_FIFO 60 and the cells'
SCHED_SPORADIC 50 are within the unprivileged range (1 to 63). Runmask and
timer tolerance apply to its own threads, a plain `posix_spawn()` needs no
ability, and the cells it kills are its own children, with its own user ID.
`stompcell-ctl --group 880` gives `/dev/stompcell/*` to the bridge's group,
so the bridge can write parameters without being root.

## Build

```sh
scripts/make-image.sh --secpol secure ~/stompcell-image build/qnx-x86_64   # policy enforced
scripts/make-image.sh --secpol develop ~/stompcell-image build/qnx-x86_64  # policy + secpolgenerate
```

`secure` puts the compiled policy in `/proc/boot/secpol.bin`; anything it does
not allow is refused. `develop` runs `secpolgenerate`: types in the policy are
still enforced, and every refusal is listed in `/dev/secpolgenerate/errors`
with the rule that would allow it. To let a type run freely while its rules
are recorded, add `type sc_spine_t unrestricted` (for example) to
`/data/var/secpol/config` and reboot; the rules it uses collect in
`/dev/secpolgenerate/policy`. That is how Stompcell's rules were found; they
were then cut back by hand. `develop` is for development only.

## Check it

On the target (`ssh -p 2222 root@localhost`), every Stompcell process runs in
its type:

```console
# pidin -f an_ | grep -E "stompcell|python"
  106509 data/stompcell/bin/stompcell-spine     sc_spine_t
  110611 data/stompcell/bin/stompcell-cell      sc_cell_t      (×5)
  110616 data/stompcell/bin/stompcell-ctl       sc_ctl_t
  110617 system/bin/python3                     sc_bridge_t
```

The engine works as before, through ctl and through the bridge:

```console
# cat /dev/stompcell/status
{"mode":"loop","block":46127,"silent_blocks":0,"scrubbed":0,...
# grep -E "^(pid|processes_started)" /dev/stompcell/cell/amp
pid 110612
processes_started 1
# echo kill > /dev/stompcell/cell/amp; sleep 1
# grep -E "^(pid|processes_started)" /dev/stompcell/cell/amp
pid 761876
processes_started 2
```

From the host, `curl -X POST -d kill localhost:8080/api/cell/amp` and the
other cell commands answer `{"ok": true, ...}`, and the cell comes back.

Now act as the bridge: same type, same user.

```console
# B="on -T sc_bridge_t -u 880:880"
# $B python3 -c 'print(open("/dev/stompcell/status").read()[:40]); open("/dev/stompcell/param/reverb.mix","w").write("0.3\n")'
{"mode":"loop","block":14224,"silent_blo
# pid=$(sed -n 's/^pid //p' /dev/stompcell/cell/amp)
# $B python3 -c 'import os,sys; os.kill(int(sys.argv[1]), 9)' $pid
PermissionError: [Errno 1] Operation not permitted
# $B python3 -c 'import os,mmap; mmap.mmap(os.open("/dev/shmem/stompcell", os.O_RDWR), 4096)'
PermissionError: [Errno 13] Permission denied: '/dev/shmem/stompcell'
# $B python3 -c 'import ctypes,os; c=ctypes.CDLL("libc.so.6", use_errno=True); r=c.name_open(b"stompcell/rt", 0); print("connected" if r >= 0 else os.strerror(ctypes.get_errno()))'
Operation not permitted
# $B python3 -c 'import os; os.setuid(0)'
PermissionError: [Errno 1] Operation not permitted
```

The channel refusal comes from the type alone: even as root, a process in the
bridge's type cannot connect to the spine.

```console
# on -T sc_bridge_t python3 -c 'import ctypes,os; c=ctypes.CDLL("libc.so.6", use_errno=True); r=c.name_open(b"stompcell/rt", 0); print("connected" if r >= 0 else os.strerror(ctypes.get_errno()))'
Operation not permitted
```

The policy itself shows who may connect to what. Only the spine may connect
to the audio driver; the bridge reaches ctl, the disk, `/dev/random` and the
network:

```console
# secpol -f connect -t io_snd_t
sc_spine_t
    CHANNEL_CONNECT allow root non-root inherit lock subrange 34-34 (io_snd_t)
# secpol -f connect -t sc_bridge_t
sc_bridge_t
    CHANNEL_CONNECT allow root non-root subrange 2-2 (devb_t)
    CHANNEL_CONNECT allow root non-root subrange 13-13 (io_sock_t)
    CHANNEL_CONNECT allow root non-root subrange 22-22 (random_t)
    CHANNEL_CONNECT allow root non-root inherit lock subrange 32-32 (sc_ctl_t)
```

Render mode runs in the spine's type. Stop the loop engine first (both use
the `/stompcell` shared memory), then start it again:

```console
# slmctl "stop stompcell-spine"
# cd /data/stompcell && on -T sc_spine_t bin/stompcell-spine --render assets/di/riff-clean.wav /tmp/run.wav \
   --preset assets/presets/crunch.preset --assets assets --cell bin/stompcell-cell \
   --fault amp:kill@3.0 --fault cab:hang@7.0 --fault reverb:garbage@9.5-10.0 --report /tmp/run.json --trace /tmp/run.csv
rendered 9000 blocks (12.00 s): 0 silent, 0 scrubbed, spine max 10154.0 us, 233 overruns
# slmctl "start stompcell-bridge"
```

## Limits

- **Sound card.** QEMU's sound card does not come up under io-snd, so the
  QEMU image runs no audio driver and `/dev/snd` does not exist there; the
  bridge's open fails with "No such file or directory", not with a policy
  refusal. The rule that matters is in the policy (only `sc_spine_t` may
  connect to `io_snd_t`, see above). On hardware, start io-snd with
  `on -T io_snd_t` and record its own rules in `develop` mode.
- **Shared memory and signals** are refused because the bridge is not root:
  the shared memory is root's (mode 0660) and the cells are root's processes.
  The policy's part is that the bridge cannot get around that: no ability to
  become root, to signal other users, or to override file permissions. Root
  keeps root's file access in any type (`on -T sc_bridge_t` as root maps the
  shared memory), which is why the bridge runs as its own user.
- **The spine, cells and ctl run as root**, held to their types. Their
  root-only abilities are few and listed (`mem_lock` and `settypeid` for the
  spine, `pathspace` and `public_channel` for ctl, none for the cells), so
  running them as their own users is the next step.
- **`base.secpol` is recorded** from this QEMU image, including the root
  login's type (`user_root_t`): it allows what was done while recording
  (shell, ssh, scp, slmctl, `on -T`). Anything else needs a rule first; for
  example the root login cannot run `python3` itself (no `/dev/random`).
  `develop` mode shows what is missing.
- The root login cannot use `on -u stompcell` (that needs supplementary
  groups); use the numeric `-u 880:880`.
