#!/bin/sh
# Started by slm at boot: the engine plays the demo riff in a loop, the
# control resource manager publishes /dev/stompcell, the bridge serves the
# editor on port 8080. slm restarts any of them if it dies.
R=/data/stompcell
export LD_LIBRARY_PATH=$R/lib:$LD_LIBRARY_PATH
case "$1" in
  spine)
    exec $R/bin/stompcell-spine --loop $R/assets/di/riff-clean.wav --preset $R/assets/presets/crunch.preset \
      --assets $R/assets --cell $R/bin/stompcell-cell ;;
  ctl)
    exec $R/bin/stompcell-ctl ;;
  bridge)
    exec python3 $R/bin/stompcell_bridge.py --port 8080 --web $R/web ;;
esac
echo "usage: run-stompcell.sh spine|ctl|bridge" >&2
exit 2
