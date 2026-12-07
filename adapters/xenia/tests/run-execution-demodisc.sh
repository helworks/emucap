#!/bin/bash
set -euo pipefail
ROOT=/home/helena/dev/helworks-emu
OWN=$ROOT/emucap/adapters/xenia
BUNDLE=$OWN/work/proof-binaries/9b734b048dd60c7849174f62a18add38d385fb60e976ddfb7c61894e47236266
TAG=${1:?fresh tag required}
MAIN_BUDGET=${2:-1200}
CROSS_BUDGET=${3:-450}
RUN_MODE=${4:-full}
Xvfb :199 -screen 0 1280x720x24 -nolisten tcp > /tmp/xenia-execution-xvfb.log 2>&1 &
XENIA_DISPLAY_PID=$!
trap 'kill "$XENIA_DISPLAY_PID" 2>/dev/null || true; wait "$XENIA_DISPLAY_PID" 2>/dev/null || true; cat /sys/fs/cgroup/memory.events /sys/fs/cgroup/memory.peak' EXIT
export DISPLAY=:199
until [ -S /tmp/.X11-unix/X199 ]; do kill -0 "$XENIA_DISPLAY_PID"; sleep 0.01; done
python3 -B "$OWN/tests/execution-demodisc.py" xenia "$TAG" --boot 1 --held --vm-write \
 --control-core "$BUNDLE/emucap-mcp" --artifact "$ROOT/games/x360/current-rendering.xex" --native-exe "$BUNDLE/xenia_canary" \
 --host-wrapper "$BUNDLE/emucap-xenia-host" --deadline-seconds "$MAIN_BUDGET"
if [ "$RUN_MODE" = "main-only" ]; then exit 0; fi
python3 -B "$OWN/tests/execution-demodisc.py" xenia "$TAG-cross" --boot 1 \
 --control-core "$BUNDLE/emucap-mcp" --artifact "$ROOT/games/x360/current-rendering.xex" --native-exe "$BUNDLE/xenia_canary" \
 --host-wrapper "$BUNDLE/emucap-xenia-host" --deadline-seconds "$CROSS_BUDGET" \
 --load-origin "$OWN/tests/evidence/demodisc-$TAG/mutated.mss"
