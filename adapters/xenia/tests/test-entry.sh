#!/bin/sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
python3 "$HERE/entry_order_test.py" "${1:-$HERE/../work/xenia-canary}"
