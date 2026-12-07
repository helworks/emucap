#!/bin/bash
set -euo pipefail
ROOT=/home/helena/dev/helworks-emu
OWN=$ROOT/emucap/adapters/xenia
BUNDLE=$OWN/work/proof-binaries/9b734b048dd60c7849174f62a18add38d385fb60e976ddfb7c61894e47236266
Xvfb :198 -screen 0 1280x720x24 -nolisten tcp > /tmp/xenia-execution-cross-xvfb.log 2>&1 &
XENIA_DISPLAY_PID=$!
trap 'kill "$XENIA_DISPLAY_PID" 2>/dev/null || true; wait "$XENIA_DISPLAY_PID" 2>/dev/null || true; cat /sys/fs/cgroup/memory.events /sys/fs/cgroup/memory.peak' EXIT
export DISPLAY=:198
until [ -S /tmp/.X11-unix/X198 ]; do kill -0 "$XENIA_DISPLAY_PID"; sleep 0.01; done
python3 - <<'READY'
from pathlib import Path
import json
p=Path('/home/helena/dev/helworks-emu/emucap/adapters/xenia/tests/evidence/demodisc-execution-native4/result.json')
j=json.loads(p.read_text())
assert j.get('checkpoint_frame')==445 and 'origin' in j and 'live_end' in j, 'actual baseline not yet complete'
assert j['origin']['full_guest_witness'] and j['live_end']['full_guest_witness']
READY
python3 -B "$OWN/tests/execution-demodisc.py" xenia execution-native4-cross --boot 1 \
 --control-core "$BUNDLE/emucap-mcp" --artifact "$ROOT/games/x360/current-rendering.xex" \
 --native-exe "$BUNDLE/xenia_canary" --host-wrapper "$BUNDLE/emucap-xenia-host" --deadline-seconds 450 \
 --load-origin "$OWN/tests/evidence/demodisc-execution-native4/mutated.mss"
