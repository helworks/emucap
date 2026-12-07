#!/usr/bin/env bash
# Portable SPU capture/schema and logical scheduler regressions; no Native guest.
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/emucap-spu-causal.XXXXXX")
trap 'rm -rf "$OUT"' EXIT
ulimit -c 0
CXX_BIN=${CXX:-c++}
FLAGS=(-std=c++20 -Wall -Wextra -Werror -pthread -I "$HERE/../host" -I "$HERE/../experimental" -I "$HERE/fixtures")
for name in spu_kernel spu_group kernel_schema scheduler_classes; do
  "$CXX_BIN" "${FLAGS[@]}" "$HERE/${name}_test.cpp" -o "$OUT/$name"
  "$OUT/$name"
done
"$CXX_BIN" "${FLAGS[@]}" -Wno-misleading-indentation -fsanitize=address,undefined -fno-sanitize-recover=all -O1 -g0 "$HERE/scheduler_classes_regression_test.cpp" -o "$OUT/regress"
for mode in fair membership reorder join stop; do
  "$OUT/regress" "$mode"
done
bash "$HERE/test-scheduler.sh"
bash "$HERE/test-kernel.sh"
echo 'PASS: repository-contained portable SPU capture and logical scheduler tests; Native execution not tested'
