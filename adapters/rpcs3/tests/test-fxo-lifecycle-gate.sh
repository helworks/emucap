#!/bin/bash
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-fxo-gate.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
for mode in exceptions no-exceptions; do
  FLAGS=()
  if [ "$mode" = no-exceptions ]; then FLAGS=(-fno-exceptions); fi
  c++ -std=c++17 -Wall -Wextra -Werror -pthread "${FLAGS[@]}" \
    -I"$HERE/../experimental" "$HERE/fxo_lifecycle_gate_test.cpp" \
    "$HERE/../experimental/fxo_lifecycle_gate.cpp" -o "$OUT/gate-$mode"
  "$OUT/gate-$mode"
done
