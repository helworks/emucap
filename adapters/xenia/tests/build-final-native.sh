#!/bin/bash
set -euo pipefail
ROOT=/home/helena/dev/helworks-emu
AVAILABLE=$(df --output=avail -B1 "$ROOT" | tail -1)
if [ "$AVAILABLE" -lt 1073741824 ]; then echo "Root filesystem reserve below 1GiB" >&2; exit 2; fi
mkdir -p /dev/shm/xenia-final-tmp
export TMPDIR=/dev/shm/xenia-final-tmp
exec bash "$ROOT/emucap/adapters/xenia/tests/build-execution-rollback.sh" "${1:?fresh tag required}"
