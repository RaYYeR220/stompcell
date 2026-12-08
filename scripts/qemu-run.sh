#!/bin/bash
# Boot a mkqnximage QEMU image (x86_64, KVM) in the background.
#
#   scripts/qemu-run.sh <image-dir> [--audio none|pa|wav:<file>]
#
# ssh: ssh -p 2222 root@localhost   editor/bridge: http://localhost:8080
# Audio: a virtio-sound card (drivers/virtio-snd drives it in the guest).
#   pa          duplex through the host's PulseAudio (WSLg on Windows): the
#               default source is the guitar input, the default sink the amp
#   wav:<file>  playback only, recorded to <file>
# For the lowest latency set QEMU_PA_LATENCY_US (default 10000) and run
# the engine with SC_LIVE_LATENCY_US=10000 or more (see drivers/virtio-snd).
set -euo pipefail
img=${1:?image dir}
audio=none
[ "${2:-}" = "--audio" ] && audio=${3:-none}
out="$img/output"
[ -f "$out/ifs.bin" ] || { echo "no $out/ifs.bin (build the image first)"; exit 1; }

lat=${QEMU_PA_LATENCY_US:-10000}
snd=()
case "$audio" in
  none) ;;
  pa) snd=(-audiodev "pa,id=snd0,server=${PULSE_SERVER:-unix:/mnt/wslg/PulseServer},timer-period=1000,out.frequency=48000,in.frequency=48000,in.latency=$lat,out.latency=$lat"
           -device virtio-sound-pci,audiodev=snd0,streams=2) ;;
  wav:*) snd=(-audiodev "wav,id=snd0,path=${audio#wav:},timer-period=1000,out.frequency=48000"
              -device virtio-sound-pci,audiodev=snd0,streams=2) ;;
  *) echo "unknown audio mode $audio"; exit 2 ;;
esac

[ -f "$out/qemu.pid" ] && kill "$(cat "$out/qemu.pid")" 2>/dev/null || true
qemu-system-x86_64 \
  -enable-kvm -cpu host -smp 4 -m 2G \
  -kernel "$out/ifs.bin" \
  -drive file="$out/disk-qemu.vmdk",if=ide,id=drv0 \
  -netdev user,id=net0,hostfwd=tcp::2222-:22,hostfwd=tcp::8080-:8080 \
  -device virtio-net-pci,netdev=net0 \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  "${snd[@]}" \
  -display none -monitor none \
  -serial "file:$out/serial.log" \
  -pidfile "$out/qemu.pid" -daemonize
echo "booting; serial log: $out/serial.log"
for _ in $(seq 60); do
  if ssh -p 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=2 -o LogLevel=ERROR \
       root@localhost true 2>/dev/null; then
    echo "ssh up"; exit 0
  fi
  sleep 1
done
echo "ssh did not come up; see $out/serial.log"; exit 1
