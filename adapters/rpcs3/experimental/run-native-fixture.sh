#!/bin/bash
set -euo pipefail
ROOT=/home/helena/dev/helworks-emu
Xvfb :149 -screen 0 1280x720x24 -nolisten tcp > /tmp/rpcs3-scheduler-xvfb.log 2>&1 &
XVFB_PID=$!
trap 'kill "$XVFB_PID" 2>/dev/null || true; wait "$XVFB_PID" 2>/dev/null || true; cat /sys/fs/cgroup/memory.events /sys/fs/cgroup/memory.peak' EXIT
export DISPLAY=:149
until [ -S /tmp/.X11-unix/X149 ]; do
  kill -0 "$XVFB_PID"
  sleep 0.01
done
python3 "$ROOT/emucap/adapters/rpcs3/experimental/${EMUCAP_RPCS3_FIXTURE_DRIVER:-native_fixture.py}" "${1:-rpcs3-native-scheduler-1}"
