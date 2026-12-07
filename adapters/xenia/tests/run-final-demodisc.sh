#!/bin/bash
set -euo pipefail
ROOT=/home/helena/dev/helworks-emu
OWN=$ROOT/emucap/adapters/xenia
MODE=${1:?main or cross}
TAG=${2:?fresh tag}
BIN_SHA=${3:?approved immutable binary sha}
ORIGIN_TAG=${4:-}
[[ "$MODE" = main || "$MODE" = cross ]]
[[ "$TAG" =~ ^[a-z0-9-]+$ ]]
[[ "$BIN_SHA" =~ ^[a-f0-9]{64}$ ]]
BUNDLE=$OWN/work/proof-binaries/$BIN_SHA
AVAILABLE=$(df --output=avail -B1 "$ROOT" | tail -1)
[ "$AVAILABLE" -ge 1073741824 ]
python3 - "$BUNDLE" "$ROOT/games/x360/current-rendering.xex" <<'CHECK'
import sys,hashlib
from pathlib import Path
bundle=Path(sys.argv[1]);game=Path(sys.argv[2])
assert hashlib.sha256((bundle/'xenia_canary').read_bytes()).hexdigest()==bundle.name
assert hashlib.sha256((bundle/'emucap-mcp').read_bytes()).hexdigest()=='ec5413a7e05c6af42526722175ed3d7bca8755deaf88f5c25e670410c52a20ae'
assert hashlib.sha256(game.read_bytes()).hexdigest()=='e63b390111bd44cbecf702938ffb3cedcfd9611fdb0fc5b824114d7695e302a4'
CHECK
Xvfb :199 -screen 0 1280x720x24 -nolisten tcp >/tmp/xenia-final-xvfb.log 2>&1 &
XENIA_DISPLAY_PID=$!
trap 'kill "$XENIA_DISPLAY_PID" 2>/dev/null || true; wait "$XENIA_DISPLAY_PID" 2>/dev/null || true; cat /sys/fs/cgroup/memory.events /sys/fs/cgroup/memory.peak' EXIT
export DISPLAY=:199
# Digest still hashes all guest bytes; suppress optional raw RAM dump output.
export EMUCAP_DET_TRACE=0
export EMUCAP_XENIA_SCHED_TRACE=0
until [ -S /tmp/.X11-unix/X199 ]; do kill -0 "$XENIA_DISPLAY_PID"; sleep 0.01; done
ARGS=(xenia "$TAG" --boot 1 --control-core "$BUNDLE/emucap-mcp"
 --artifact "$ROOT/games/x360/current-rendering.xex"
 --native-exe "$BUNDLE/xenia_canary" --host-wrapper "$BUNDLE/emucap-xenia-host")
if [ "$MODE" = main ]; then
 ARGS+=(--held --vm-write --negative-checks --public-probe-check --deadline-seconds 1200)
else
 [[ "$ORIGIN_TAG" =~ ^[a-z0-9-]+$ ]]
 ORIGIN="$OWN/tests/evidence/demodisc-$ORIGIN_TAG"
 python3 - "$ORIGIN/result.json" "$BIN_SHA" <<'CHECK'
import sys,json
from pathlib import Path
p=Path(sys.argv[1]);j=json.loads(p.read_text())
assert j['binary_sha256']==sys.argv[2]
assert j.get('negative_checks_passed') is True and j['checkpoint_frame']==445
assert j['load1']==j['origin'] and j['load1_end']==j['live_end']
assert not j.get('operational_inconclusive') and not j.get('error')
assert (p.parent/'mutated.mss').is_file()
CHECK
 ARGS+=(--deadline-seconds 450 --load-origin "$ORIGIN/mutated.mss")
fi
python3 -B "$OWN/tests/execution-demodisc.py" "${ARGS[@]}"
